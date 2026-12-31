#ifndef MRP_PAL_H
#define MRP_PAL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Platform Abstraction Layer.
 *
 * The engine is single-threaded. Every function below is called from the
 * engine thread. Platforms that receive input on another thread must queue it
 * and call mrp_engine_key() from the engine thread.
 */

/* Monotonic milliseconds. */
uint64_t pal_now_ms(void);

/* Optional deterministic wall clock for headless/virtual runs. Return 1 and
 * fill the fields to override guest getDatetime(); return 0 to use the real
 * local clock. */
int pal_virtual_datetime(int *year, int *month, int *day,
                         int *hour, int *minute, int *second);

/* Sleep/block for ms milliseconds. */
void pal_sleep_ms(uint32_t ms);

/* Allocate the contiguous emulated RAM block. Must be aligned to `align`. */
void *pal_alloc(size_t size, size_t align);
void pal_free(void *p);

/* Change the working directory to the MRP runtime root. Returns 0 on success.
 * Platforms without a process cwd (ESP32 VFS) can just remember the root and
 * implement pal_path_resolve() below. */
int pal_set_cwd(const char *path);

#define PAL_PATH_MAX 512

/* Translate a runtime-relative guest file path to a host path. Platforms with
 * a real cwd copy `path` unchanged; ESP-IDF prepends the runtime root saved by
 * pal_set_cwd(). Absolute paths (leading '/') are passed through unchanged.
 * Returns 0 on success, -1 if the result does not fit in out_size. */
int pal_path_resolve(const char *path, char *out, size_t out_size);

/* The engine's only display output: a 240x320 RGB565 LE screen buffer.
 * `screen_base` points at the top-left of the full 240x320 buffer; the
 * platform must use a stride of 240 pixels and copy the (x,y,w,h) rectangle. */
void pal_present(const uint16_t *screen_base, int x, int y, int w, int h);

/* Logging (printf-style, no trailing newline required). */
void pal_log(const char *fmt, ...);

/* ------------------------------------------------------------------ network
 *
 * Optional platform network backend.  The engine is single-threaded: sockets
 * must be non-blocking and these calls must not invoke guest code or block.
 *
 * Return conventions:
 *   socket/connect/socket_state: -1 error, 0 success, 1 in progress/connecting
 *   send/recv/sendto/recvfrom:  >=0 bytes, 0 would-block, -1 error
 *   resolve:                    0 success (IPv4 in host byte order), -1 error
 * IP addresses use Mythroad's host-order uint32 (218.18.95.203 = 0xDA125FCB).
 */
typedef enum {
    PAL_NET_STREAM = 0,
    PAL_NET_DGRAM = 1
} pal_net_socktype;

typedef enum {
    PAL_NET_TCP = 0,
    PAL_NET_UDP = 1
} pal_net_proto;

int pal_net_init(void);
void pal_net_shutdown(void);
int pal_net_socket(int type, int proto);
int pal_net_close(int s);
int pal_net_connect(int s, uint32_t ip, uint16_t port);
int pal_net_socket_state(int s);
int pal_net_send(int s, const void *buf, int len);
int pal_net_recv(int s, void *buf, int len);
int pal_net_sendto(int s, const void *buf, int len, uint32_t ip, uint16_t port);
int pal_net_recvfrom(int s, void *buf, int len, uint32_t *ip, uint16_t *port);
int pal_net_resolve(const char *name, uint32_t *ip);

/* Async DNS: start a worker, poll from the engine thread.
 * poll: 1 = done (ip valid), 0 = pending, -1 = failed/unknown token. */
int pal_net_resolve_start(const char *name, int *token);
int pal_net_resolve_poll(int token, uint32_t *ip);
void pal_net_resolve_cancel(int token);

#ifdef __cplusplus
}
#endif

#endif /* MRP_PAL_H */
