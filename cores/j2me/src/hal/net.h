#ifndef J2ME_HAL_NET_H
#define J2ME_HAL_NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Raw TCP client seam for javax.microedition.io.SocketConnection.
 *
 * The core owns the MIDP URL/connection/stream objects; the backend owns DNS,
 * the OS socket and the blocking connect/read/write calls.  Callbacks must not
 * touch platform headers outside the backend.  A backend that does not provide
 * tcp_connect leaves socket: URLs at ConnectionNotFoundException, matching the
 * pre-socket v1 behaviour.
 *
 * `handle` is an opaque backend allocation.  tcp_close() must release it and
 * be safe on NULL.  tcp_read() returns 0 for EOF and -1 for an I/O error;
 * tcp_write() returns the byte count (all of `length`) or -1.  Calls block the
 * calling guest thread; the core runs them after releasing the scheduler
 * token, like the HTTP seam.
 *
 * The first release intentionally covers TCP clients only.  `datagram:` and
 * `comm:` stay unsupported; no target game currently exercises them.
 */
typedef struct SmHalNet {
    void *ctx;
    bool (*tcp_connect)(void *ctx, const char *host, uint16_t port,
                        uint32_t timeout_ms, void **handle, char *errbuf,
                        size_t errcap);
    int32_t (*tcp_read)(void *handle, void *dst, int32_t length, char *errbuf,
                        size_t errcap);
    int32_t (*tcp_write)(void *handle, const void *src, int32_t length,
                         char *errbuf, size_t errcap);
    int32_t (*tcp_available)(void *handle);
    bool (*tcp_local_address)(void *handle, char *address, size_t cap,
                              uint16_t *port, char *errbuf, size_t errcap);
    bool (*tcp_remote_address)(void *handle, char *address, size_t cap,
                               uint16_t *port, char *errbuf, size_t errcap);
    void (*tcp_close)(void *handle);
} SmHalNet;

#endif
