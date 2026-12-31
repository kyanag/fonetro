#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>

#include "hal/platform/win32/net_win32.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Win32Tcp {
    SOCKET socket;
} Win32Tcp;

static bool win32_tcp_connect(void *ctx, const char *host, uint16_t port,
                              uint32_t timeout_ms, void **handle,
                              char *errbuf, size_t errcap)
{
    (void)ctx;
    if (handle == NULL) {
        return false;
    }
    *handle = NULL;
    if (host == NULL || host[0] == '\0' || port == 0) {
        (void)snprintf(errbuf, errcap, "socket: host/port");
        return false;
    }
    char service[16];
    (void)snprintf(service, sizeof(service), "%u", (unsigned)port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    struct addrinfo *addresses = NULL;
    int gai = getaddrinfo(host, service, &hints, &addresses);
    if (gai != 0 || addresses == NULL) {
        (void)snprintf(errbuf, errcap, "socket: resolve %s failed (%d)", host,
                       gai);
        if (addresses != NULL) {
            freeaddrinfo(addresses);
        }
        return false;
    }

    uint32_t budget = timeout_ms != 0 ? timeout_ms : 15000u;
    SOCKET selected = INVALID_SOCKET;
    int last_error = 0;
    for (struct addrinfo *address = addresses; address != NULL;
         address = address->ai_next) {
        SOCKET socket_handle =
            socket(address->ai_family, address->ai_socktype,
                   address->ai_protocol);
        if (socket_handle == INVALID_SOCKET) {
            last_error = WSAGetLastError();
            continue;
        }
        u_long nonblocking = 1;
        if (ioctlsocket(socket_handle, FIONBIO, &nonblocking) != 0) {
            last_error = WSAGetLastError();
            closesocket(socket_handle);
            continue;
        }
        int rc = connect(socket_handle, address->ai_addr,
                         (int)address->ai_addrlen);
        if (rc == SOCKET_ERROR) {
            int error = WSAGetLastError();
            if (error != WSAEWOULDBLOCK && error != WSAEINPROGRESS) {
                last_error = error;
                closesocket(socket_handle);
                continue;
            }
            fd_set writable;
            FD_ZERO(&writable);
            FD_SET(socket_handle, &writable);
            struct timeval timeout;
            timeout.tv_sec = (long)(budget / 1000u);
            timeout.tv_usec = (long)((budget % 1000u) * 1000u);
            int ready = select(0, NULL, &writable, NULL, &timeout);
            if (ready <= 0) {
                last_error = ready == 0 ? WSAETIMEDOUT : WSAGetLastError();
                closesocket(socket_handle);
                continue;
            }
            int connect_error = 0;
            int option_length = (int)sizeof(connect_error);
            if (getsockopt(socket_handle, SOL_SOCKET, SO_ERROR,
                           (char *)&connect_error, &option_length) != 0 ||
                connect_error != 0) {
                last_error = connect_error != 0 ? connect_error
                                                : WSAGetLastError();
                closesocket(socket_handle);
                continue;
            }
        }
        u_long blocking = 0;
        (void)ioctlsocket(socket_handle, FIONBIO, &blocking);
        DWORD io_timeout = 60000;
        (void)setsockopt(socket_handle, SOL_SOCKET, SO_RCVTIMEO,
                         (const char *)&io_timeout, sizeof(io_timeout));
        (void)setsockopt(socket_handle, SOL_SOCKET, SO_SNDTIMEO,
                         (const char *)&io_timeout, sizeof(io_timeout));
        selected = socket_handle;
        break;
    }
    freeaddrinfo(addresses);
    if (selected == INVALID_SOCKET) {
        (void)snprintf(errbuf, errcap, "socket: connect %s:%u failed (%d)",
                       host, (unsigned)port, last_error);
        return false;
    }
    Win32Tcp *tcp = (Win32Tcp *)calloc(1, sizeof(*tcp));
    if (tcp == NULL) {
        closesocket(selected);
        (void)snprintf(errbuf, errcap, "socket: allocation");
        return false;
    }
    tcp->socket = selected;
    *handle = tcp;
    return true;
}

static int32_t win32_tcp_read(void *handle, void *dst, int32_t length,
                              char *errbuf, size_t errcap)
{
    if (handle == NULL || dst == NULL || length < 0) {
        (void)snprintf(errbuf, errcap, "socket: read arguments");
        return -1;
    }
    if (length == 0) {
        return 0;
    }
    int got = recv(((Win32Tcp *)handle)->socket, (char *)dst, length, 0);
    if (got == SOCKET_ERROR) {
        (void)snprintf(errbuf, errcap, "socket: read failed (%d)",
                       WSAGetLastError());
        return -1;
    }
    return (int32_t)got;
}

static int32_t win32_tcp_write(void *handle, const void *src, int32_t length,
                               char *errbuf, size_t errcap)
{
    if (handle == NULL || src == NULL || length < 0) {
        (void)snprintf(errbuf, errcap, "socket: write arguments");
        return -1;
    }
    const char *bytes = (const char *)src;
    int32_t sent = 0;
    while (sent < length) {
        int chunk = send(((Win32Tcp *)handle)->socket, bytes + sent,
                         length - sent, 0);
        if (chunk == SOCKET_ERROR) {
            (void)snprintf(errbuf, errcap, "socket: write failed (%d)",
                           WSAGetLastError());
            return -1;
        }
        if (chunk == 0) {
            (void)snprintf(errbuf, errcap, "socket: write closed");
            return -1;
        }
        sent += (int32_t)chunk;
    }
    return sent;
}

static int32_t win32_tcp_available(void *handle)
{
    if (handle == NULL) {
        return 0;
    }
    u_long available = 0;
    if (ioctlsocket(((Win32Tcp *)handle)->socket, FIONREAD, &available) != 0) {
        return 0;
    }
    return available > INT32_MAX ? INT32_MAX : (int32_t)available;
}

static bool win32_tcp_local_address(void *handle, char *address, size_t cap,
                                    uint16_t *port, char *errbuf,
                                    size_t errcap)
{
    if (handle == NULL || address == NULL || cap == 0 || port == NULL) {
        return false;
    }
    struct sockaddr_storage local;
    int length = (int)sizeof(local);
    if (getsockname(((Win32Tcp *)handle)->socket,
                    (struct sockaddr *)&local, &length) != 0) {
        (void)snprintf(errbuf, errcap, "socket: local address failed");
        return false;
    }
    if (local.ss_family == AF_INET) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)&local;
        if (inet_ntop(AF_INET, &in->sin_addr, address, (socklen_t)cap) ==
            NULL) {
            return false;
        }
        *port = ntohs(in->sin_port);
        return true;
    }
    if (local.ss_family == AF_INET6) {
        const struct sockaddr_in6 *in6 =
            (const struct sockaddr_in6 *)&local;
        if (inet_ntop(AF_INET6, &in6->sin6_addr, address, (socklen_t)cap) ==
            NULL) {
            return false;
        }
        *port = ntohs(in6->sin6_port);
        return true;
    }
    (void)snprintf(errbuf, errcap, "socket: unsupported family");
    return false;
}

static bool win32_tcp_remote_address(void *handle, char *address, size_t cap,
                                     uint16_t *port, char *errbuf,
                                     size_t errcap)
{
    if (handle == NULL || address == NULL || cap == 0 || port == NULL) {
        return false;
    }
    struct sockaddr_storage remote;
    int length = (int)sizeof(remote);
    if (getpeername(((Win32Tcp *)handle)->socket,
                    (struct sockaddr *)&remote, &length) != 0) {
        (void)snprintf(errbuf, errcap, "socket: remote address failed");
        return false;
    }
    if (remote.ss_family == AF_INET) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)&remote;
        if (inet_ntop(AF_INET, &in->sin_addr, address, (socklen_t)cap) ==
            NULL) {
            return false;
        }
        *port = ntohs(in->sin_port);
        return true;
    }
    if (remote.ss_family == AF_INET6) {
        const struct sockaddr_in6 *in6 =
            (const struct sockaddr_in6 *)&remote;
        if (inet_ntop(AF_INET6, &in6->sin6_addr, address, (socklen_t)cap) ==
            NULL) {
            return false;
        }
        *port = ntohs(in6->sin6_port);
        return true;
    }
    (void)snprintf(errbuf, errcap, "socket: unsupported family");
    return false;
}

static void win32_tcp_close(void *handle)
{
    if (handle == NULL) {
        return;
    }
    Win32Tcp *tcp = (Win32Tcp *)handle;
    closesocket(tcp->socket);
    free(tcp);
}

bool sm_win32_net_init(SmHalNet *net)
{
    if (net == NULL) {
        return false;
    }
    memset(net, 0, sizeof(*net));
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        return false;
    }
    net->tcp_connect = win32_tcp_connect;
    net->tcp_read = win32_tcp_read;
    net->tcp_write = win32_tcp_write;
    net->tcp_available = win32_tcp_available;
    net->tcp_local_address = win32_tcp_local_address;
    net->tcp_remote_address = win32_tcp_remote_address;
    net->tcp_close = win32_tcp_close;
    return true;
}

void sm_win32_net_shutdown(SmHalNet *net)
{
    if (net != NULL) {
        memset(net, 0, sizeof(*net));
    }
    WSACleanup();
}
