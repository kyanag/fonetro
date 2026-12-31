/*
 * network.c - Mythroad network API on top of the platform PAL.
 *
 * The engine is single-threaded.  Sockets are non-blocking; async results
 * (initNetwork / getHostByName) are queued and delivered from
 * mrp_engine_tick() on the engine thread, so the guest callback can safely run
 * through bridge_dsm_network_cb().
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "header/network.h"
#include "header/bridge.h"
#include "pal.h"

enum {
    MR_SOCK_STREAM = 0,
    MR_SOCK_DGRAM = 1
};

enum {
    MR_IPPROTO_TCP = 0,
    MR_IPPROTO_UDP = 1
};

enum {
    MR_SOCKET_BLOCK = 0,
    MR_SOCKET_NONBLOCK = 1
};

#define NET_MAX_SOCKETS 32
#define NET_EVENT_QUEUE 8
#define NET_NAME_MAX 256

typedef struct {
    int used;
    int fd;
    int state;      /* guest-visible state: 0 connected, 1 connecting, -1 failed */
    int real_state; /* real TCP state under the CMWAP proxy pseudo-state */
    int send_counter;
    uint64_t recv_deadline;
} net_socket;

static net_socket g_sockets[NET_MAX_SOCKETS];
static int g_net_inited;
static int g_cmwap;

static int net_debug(void) {
    static int v = -1;
    if (v < 0) v = getenv("MRP_NET_DEBUG") != NULL;
    return v;
}

static int cmwap_real(void) {
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("MRP_NET_CMWAP_REAL");
        v = e && e[0] != '\0' && e[0] != '0';
    }
    return v;
}

#define NET_LOG(...) do { if (net_debug()) pal_log(__VA_ARGS__); } while (0)

typedef enum {
    NET_EV_INIT = 0,
    NET_EV_DNS = 1
} net_event_type;

typedef struct {
    net_event_type type;
    uc_engine *uc;
    uint32_t cb;
    uint32_t user_data;
    int32_t result;
    char name[NET_NAME_MAX];
} net_event;

static net_event g_events[NET_EVENT_QUEUE];
static unsigned g_event_head;
static unsigned g_event_tail;

#define NET_DNS_JOBS 8
typedef struct {
    int used;
    int token;
    uc_engine *uc;
    uint32_t cb;
    uint32_t user_data;
} net_dns_job;

static net_dns_job g_dns_jobs[NET_DNS_JOBS];

static int net_ensure_init(void) {
    if (g_net_inited) return MR_SUCCESS;
    if (pal_net_init() != 0) return MR_FAILED;
    g_net_inited = 1;
    return MR_SUCCESS;
}

static int mode_is_cmwap(const char *mode) {
    if (!mode) return 0;
    static const char p[] = "cmwap";
    for (int i = 0; p[i]; i++) {
        if (tolower((unsigned char)mode[i]) != p[i]) return 0;
    }
    return 1;
}

static net_socket *find_socket(int32 s) {
    if (s <= 0 || s > NET_MAX_SOCKETS) return NULL;
    net_socket *sock = &g_sockets[s - 1];
    return sock->used ? sock : NULL;
}

static void copy_first_line(const char *src, int len, char *dst, size_t dstlen) {
    size_t n = 0;
    for (int i = 0; i < len && src[i] != '\r' && src[i] != '\n'; i++) {
        if (n + 1 >= dstlen) break;
        dst[n++] = src[i];
    }
    dst[n] = '\0';
}

static int starts_ci(const char *s, const char *prefix) {
    while (*prefix) {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix))
            return 0;
        s++;
        prefix++;
    }
    return 1;
}

/* Extract host/port from a "Host:" header in an origin-form HTTP request. */
static int parse_host_header(const char *buf, int len, char *host,
                             size_t hostlen, uint16_t *port) {
    int i = 0;
    while (i + 5 <= len) {
        if ((i == 0 || buf[i - 1] == '\n') && starts_ci(buf + i, "Host:")) {
            int p = i + 5;
            while (p < len && (buf[p] == ' ' || buf[p] == '\t')) p++;
            size_t n = 0;
            while (p < len && buf[p] != ':' && buf[p] != '\r' &&
                   buf[p] != '\n' && buf[p] != ' ') {
                if (n + 1 >= hostlen) return -1;
                host[n++] = buf[p++];
            }
            if (n == 0) return -1;
            host[n] = '\0';
            *port = 80;
            if (p < len && buf[p] == ':') {
                p++;
                unsigned v = 0;
                while (p < len && buf[p] >= '0' && buf[p] <= '9') {
                    v = v * 10 + (unsigned)(buf[p] - '0');
                    p++;
                }
                if (v == 0 || v > 65535) return -1;
                *port = (uint16_t)v;
            }
            return 0;
        }
        while (i < len && buf[i] != '\n') i++;
        i++;
    }
    return -1;
}

/* Extract host/port from "CONNECT host:port ..." or "GET http://host[:port]/...". */
static int parse_host_port(const char *line, char *host, size_t hostlen,
                           uint16_t *port) {
    const char *p;
    if (starts_ci(line, "CONNECT ")) {
        p = line + 8;
    } else {
        p = strstr(line, "://");
        if (!p) return -1;
        p += 3;
    }

    size_t n = 0;
    while (*p && *p != ':' && *p != '/' && *p != ' ' && *p != '\r' && *p != '\n') {
        if (n + 1 >= hostlen) return -1;
        host[n++] = *p++;
    }
    if (n == 0) return -1;
    host[n] = '\0';

    *port = 80;
    if (*p == ':') {
        p++;
        unsigned v = 0;
        while (*p >= '0' && *p <= '9') {
            v = v * 10 + (unsigned)(*p - '0');
            p++;
        }
        if (v == 0 || v > 65535) return -1;
        *port = (uint16_t)v;
    }
    return 0;
}

static int queue_event(net_event_type type, uc_engine *uc, uint32_t cb,
                       uint32_t user_data, int32_t result, const char *name) {
    unsigned next = (g_event_head + 1) % NET_EVENT_QUEUE;
    if (next == g_event_tail) return -1;
    net_event *ev = &g_events[g_event_head];
    memset(ev, 0, sizeof(*ev));
    ev->type = type;
    ev->uc = uc;
    ev->cb = cb;
    ev->user_data = user_data;
    ev->result = result;
    if (name) {
        strncpy(ev->name, name, sizeof(ev->name) - 1);
        ev->name[sizeof(ev->name) - 1] = '\0';
    }
    g_event_head = next;
    return 0;
}

int32 my_closeNetwork(void) {
    for (int i = 0; i < NET_MAX_SOCKETS; i++) {
        if (g_sockets[i].used) {
            pal_net_close(g_sockets[i].fd);
            memset(&g_sockets[i], 0, sizeof(g_sockets[i]));
        }
    }
    if (g_net_inited) {
        pal_net_shutdown();
        g_net_inited = 0;
    }
    g_cmwap = 0;
    return MR_SUCCESS;
}

int32 my_initNetwork(uc_engine *uc, MR_INIT_NETWORK_CB cb, const char *mode,
                     void *userData) {
    int32_t r = net_ensure_init();
    if (r != MR_SUCCESS) return MR_FAILED;
    if (mode_is_cmwap(mode)) g_cmwap = 1;
    NET_LOG("[net] init mode=%s cb=%p r=%d", mode ? mode : "(null)",
            (void *)cb, (int)r);

    if (cb != NULL) {
        if (queue_event(NET_EV_INIT, uc, (uint32_t)(uintptr_t)cb,
                        (uint32_t)(uintptr_t)userData, r, NULL) != 0)
            return MR_FAILED;
        return MR_WAITING;
    }
    return r;
}

int32 my_getHostByName(uc_engine *uc, const char *name, MR_GET_HOST_CB cb,
                       void *userData) {
    if (!name) return MR_FAILED;
    if (net_ensure_init() != MR_SUCCESS) return MR_FAILED;
    NET_LOG("[net] dns %s cb=%p", name, (void *)cb);

    if (cb == NULL) {
        uint32_t ip;
        if (pal_net_resolve(name, &ip) != 0) return MR_FAILED;
        return (int32)ip;
    }

    net_dns_job *job = NULL;
    for (int i = 0; i < NET_DNS_JOBS; i++) {
        if (!g_dns_jobs[i].used) {
            job = &g_dns_jobs[i];
            break;
        }
    }
    if (!job) return MR_FAILED;

    int token;
    if (pal_net_resolve_start(name, &token) != 0) return MR_FAILED;
    job->used = 1;
    job->token = token;
    job->uc = uc;
    job->cb = (uint32_t)(uintptr_t)cb;
    job->user_data = (uint32_t)(uintptr_t)userData;
    return MR_WAITING;
}

static int32 my_connect_sync(net_socket *sock, int32 ip, uint16 port) {
    int r = pal_net_connect(sock->fd, (uint32_t)ip, port);
    if (r == 0) {
        sock->state = sock->real_state = 0;
        return MR_SUCCESS;
    }
    if (r < 0) {
        sock->state = sock->real_state = -1;
        return MR_FAILED;
    }

    /* Blocking callers wait for the non-blocking connect to finish. */
    uint64_t deadline = pal_now_ms() + 5000;
    while (pal_now_ms() < deadline) {
        r = pal_net_socket_state(sock->fd);
        if (r == 0) {
            sock->state = sock->real_state = 0;
            return MR_SUCCESS;
        }
        if (r < 0) {
            sock->state = sock->real_state = -1;
            return MR_FAILED;
        }
        pal_sleep_ms(10);
    }
    sock->state = sock->real_state = -1;
    return MR_FAILED;
}

static int connect_wait(int fd, uint32_t ip, uint16_t port, int timeout_ms) {
    int r = pal_net_connect(fd, ip, port);
    if (r == 0) return 0;
    if (r < 0) return -1;
    uint64_t deadline = pal_now_ms() + (uint64_t)timeout_ms;
    while (pal_now_ms() < deadline) {
        r = pal_net_socket_state(fd);
        if (r == 0) return 0;
        if (r < 0) return -1;
        pal_sleep_ms(10);
    }
    return -1;
}

int32 my_connect(int32 s, int32 ip, uint16 port, int32 type) {
    net_socket *sock = find_socket(s);
    if (!sock) return MR_FAILED;

    /* CMWAP proxy address: the phone-side proxy is always "reachable". */
    if (g_cmwap && (uint32_t)ip == 0x0A0000ACu) {
        sock->state = 0;
        sock->real_state = 1;
        sock->send_counter = 0;
        NET_LOG("[net] cmwap proxy connect");
        return MR_SUCCESS;
    }

    if (type == MR_SOCKET_NONBLOCK) {
        int r = pal_net_connect(sock->fd, (uint32_t)ip, port);
        if (r == 0) {
            sock->state = sock->real_state = 0;
            return MR_SUCCESS;
        }
        if (r < 0) {
            sock->state = sock->real_state = -1;
            return MR_FAILED;
        }
        sock->state = sock->real_state = 1;
        return MR_WAITING;
    }
    NET_LOG("[net] connect %08x:%u", (uint32_t)ip, port);
    return my_connect_sync(sock, ip, port);
}

int32 my_getSocketState(int32 s) {
    net_socket *sock = find_socket(s);
    if (!sock) return MR_FAILED;
    if (sock->state == 1) {
        int r = pal_net_socket_state(sock->fd);
        if (r <= 0) sock->state = sock->real_state = r;
    }
    if (sock->state == 0) return MR_SUCCESS;
    if (sock->state == 1) return MR_WAITING;
    return MR_FAILED;
}

int32 my_socket(int32 type, int32 protocol) {
    if (net_ensure_init() != MR_SUCCESS) return MR_FAILED;

    int slot = -1;
    for (int i = 0; i < NET_MAX_SOCKETS; i++) {
        if (!g_sockets[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return MR_FAILED;

    int fd = pal_net_socket(type == MR_SOCK_STREAM ? PAL_NET_STREAM : PAL_NET_DGRAM,
                            protocol == MR_IPPROTO_TCP ? PAL_NET_TCP : PAL_NET_UDP);
    if (fd < 0) return MR_FAILED;

    g_sockets[slot].used = 1;
    g_sockets[slot].fd = fd;
    g_sockets[slot].state = (type == MR_SOCK_DGRAM) ? 0 : 1;
    g_sockets[slot].real_state = g_sockets[slot].state;
    g_sockets[slot].send_counter = 0;
    g_sockets[slot].recv_deadline = 0;
    NET_LOG("[net] socket type=%d proto=%d -> %d", type, protocol, slot + 1);
    return slot + 1;
}

int32 my_closeSocket(int32 s) {
    net_socket *sock = find_socket(s);
    if (!sock) return MR_FAILED;
    NET_LOG("[net] close socket %d", s);
    pal_net_close(sock->fd);
    memset(sock, 0, sizeof(*sock));
    return MR_SUCCESS;
}

int32 my_send(int32 s, const char *buf, int len) {
    net_socket *sock = find_socket(s);
    if (!sock) return MR_FAILED;

    /* CMWAP: the first request line contains the real host.  Resolve it and
     * connect the socket, then behave like a direct socket. */
    if (g_cmwap && sock->state == 0 && sock->real_state == 1) {
        if (net_debug()) {
            char dbg_line[256] = "", dbg_host[256] = "(none)";
            uint16_t dbg_port = 0;
            copy_first_line(buf, len, dbg_line, sizeof(dbg_line));
            if (parse_host_port(dbg_line, dbg_host, sizeof(dbg_host), &dbg_port) != 0 &&
                parse_host_header(buf, len, dbg_host, sizeof(dbg_host), &dbg_port) != 0) {
                strcpy(dbg_host, "(none)");
            }
            NET_LOG("[net] cmwap request '%s' host=%s:%u", dbg_line,
                    dbg_host, dbg_port);
        }
        if (!cmwap_real()) {
            /* Legacy CMWAP proxy is a plugin-level feature; without the
             * netpay/proxy plugin, fail the request instead of spinning. */
            if (net_debug()) {
                char dump[513];
                int n = len < 512 ? len : 512;
                for (int i = 0; i < n; i++) {
                    unsigned char c = (unsigned char)buf[i];
                    dump[i] = (c >= 32 && c < 127) ? (char)c : '.';
                }
                dump[n] = '\0';
                NET_LOG("[net] cmwap stub request dump: %s", dump);
            }
            NET_LOG("[net] cmwap stub: request dropped");
            sock->real_state = -1;
            return MR_FAILED;
        }
        if (sock->send_counter == 0) {
            char line[256], host[256];
            uint16_t port;
            copy_first_line(buf, len, line, sizeof(line));
            if (parse_host_port(line, host, sizeof(host), &port) != 0 &&
                parse_host_header(buf, len, host, sizeof(host), &port) != 0) {
                NET_LOG("[net] cmwap parse failed: %.40s", line);
                sock->real_state = -1;
                return MR_FAILED;
            }
            uint32_t ip;
            if (pal_net_resolve(host, &ip) != 0) {
                NET_LOG("[net] cmwap resolve failed: %s", host);
                sock->real_state = -1;
                return MR_FAILED;
            }
            int r = connect_wait(sock->fd, ip, port, 3000);
            NET_LOG("[net] cmwap %s:%u -> %08x r=%d", host, port, ip, r);
            if (r < 0) {
                sock->real_state = -1;
                return MR_FAILED;
            }
            sock->real_state = 0;
            sock->send_counter = 1;
            int sent = pal_net_send(sock->fd, buf, len);
            if (sent < 0) {
                sock->real_state = -1;
                return MR_FAILED;
            }
            NET_LOG("[net] cmwap sent %d", sent);
            return sent;
        }
        int r = pal_net_socket_state(sock->fd);
        if (r < 0) {
            sock->real_state = -1;
            return MR_FAILED;
        }
        if (r > 0) return 0;
        sock->real_state = 0;
    }

    if (sock->real_state == 1) return 0;
    if (sock->real_state < 0) return MR_FAILED;
    int r = pal_net_send(sock->fd, buf, len);
    if (r < 0) NET_LOG("[net] send failed");
    return r;
}

int32 my_recv(int32 s, char *buf, int len) {
    net_socket *sock = find_socket(s);
    if (!sock) return MR_FAILED;
    if (sock->real_state == 1) return 0;
    if (sock->real_state < 0) return MR_FAILED;
    int r = pal_net_recv(sock->fd, buf, len);
    if (r > 0) {
        sock->recv_deadline = 0;
        return r;
    }
    if (r == 0) {
        uint64_t now = pal_now_ms();
        if (sock->recv_deadline == 0) {
            sock->recv_deadline = now + 3000;
        } else if (now >= sock->recv_deadline) {
            NET_LOG("[net] recv timeout, closing state");
            sock->real_state = -1;
            return MR_FAILED;
        }
    }
    return r;
}

int32 my_sendto(int32 s, const char *buf, int len, int32 ip, uint16 port) {
    net_socket *sock = find_socket(s);
    if (!sock) return MR_FAILED;
    return pal_net_sendto(sock->fd, buf, len, (uint32_t)ip, port);
}

int32 my_recvfrom(int32 s, char *buf, int len, int32 *ip, uint16 *port) {
    net_socket *sock = find_socket(s);
    if (!sock) return MR_FAILED;
    uint32_t out_ip = 0;
    uint16_t out_port = 0;
    int r = pal_net_recvfrom(sock->fd, buf, len, &out_ip, &out_port);
    if (r >= 0) {
        if (ip) *ip = (int32)out_ip;
        if (port) *port = out_port;
    }
    return r;
}

/* ------------------------------------------------------------------ engine hooks */

int net_poll(void) {
    /* Completed async DNS jobs first. */
    for (int i = 0; i < NET_DNS_JOBS; i++) {
        net_dns_job *job = &g_dns_jobs[i];
        if (!job->used) continue;

        uint32_t ip = 0;
        int r = pal_net_resolve_poll(job->token, &ip);
        if (r == 0) continue;

        int32_t result = (r == 1) ? (int32_t)ip : MR_FAILED;
        NET_LOG("[net] dns callback -> %08x", (uint32_t)result);
        uint32_t cb = job->cb;
        uint32_t user = job->user_data;
        uc_engine *uc = job->uc;
        job->used = 0;
        if (cb) bridge_dsm_network_cb(uc, cb, result, user);
        return 1;
    }

    if (g_event_head == g_event_tail) return 0;

    net_event ev = g_events[g_event_tail];
    g_event_tail = (g_event_tail + 1) % NET_EVENT_QUEUE;

    NET_LOG("[net] init callback -> %d", (int)ev.result);
    if (ev.cb) {
        bridge_dsm_network_cb(ev.uc, ev.cb, ev.result, ev.user_data);
    }
    return 1;
}

int net_has_pending(void) {
    if (g_event_head != g_event_tail) return 1;
    for (int i = 0; i < NET_DNS_JOBS; i++) {
        if (g_dns_jobs[i].used) return 1;
    }
    return 0;
}

uint32_t net_next_timeout_ms(void) {
    if (g_event_head != g_event_tail) return 0;
    for (int i = 0; i < NET_DNS_JOBS; i++) {
        if (g_dns_jobs[i].used) return 10;
    }
    return 0xFFFFFFFFu;
}

void net_shutdown(void) {
    my_closeNetwork();
    g_event_head = g_event_tail = 0;
    memset(g_dns_jobs, 0, sizeof(g_dns_jobs));
}
