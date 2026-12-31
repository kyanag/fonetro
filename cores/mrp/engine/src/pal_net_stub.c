/*
 * pal_net_stub.c - no-network PAL backend.
 *
 * Used by -NoNet builds and by platforms that have not implemented a network
 * stack yet.  Every call fails cleanly; the Mythroad app sees the same
 * behaviour as the old net_stub.c / "dial failed" path.
 */
#include <stdint.h>

#include "pal.h"

int pal_net_init(void) { return -1; }

void pal_net_shutdown(void) {}

int pal_net_socket(int type, int proto) {
    (void)type;
    (void)proto;
    return -1;
}

int pal_net_close(int s) {
    (void)s;
    return -1;
}

int pal_net_connect(int s, uint32_t ip, uint16_t port) {
    (void)s;
    (void)ip;
    (void)port;
    return -1;
}

int pal_net_socket_state(int s) {
    (void)s;
    return -1;
}

int pal_net_send(int s, const void *buf, int len) {
    (void)s;
    (void)buf;
    (void)len;
    return -1;
}

int pal_net_recv(int s, void *buf, int len) {
    (void)s;
    (void)buf;
    (void)len;
    return -1;
}

int pal_net_sendto(int s, const void *buf, int len, uint32_t ip, uint16_t port) {
    (void)s;
    (void)buf;
    (void)len;
    (void)ip;
    (void)port;
    return -1;
}

int pal_net_recvfrom(int s, void *buf, int len, uint32_t *ip, uint16_t *port) {
    (void)s;
    (void)buf;
    (void)len;
    (void)ip;
    (void)port;
    return -1;
}

int pal_net_resolve(const char *name, uint32_t *ip) {
    (void)name;
    (void)ip;
    return -1;
}

int pal_net_resolve_start(const char *name, int *token) {
    (void)name;
    (void)token;
    return -1;
}

int pal_net_resolve_poll(int token, uint32_t *ip) {
    (void)token;
    (void)ip;
    return -1;
}

void pal_net_resolve_cancel(int token) {
    (void)token;
}
