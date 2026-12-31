#ifndef J2ME_HAL_HTTP_H
#define J2ME_HAL_HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* High-level HTTP(S) client seam.
 *
 * The core implements javax.microedition.io.HttpConnection semantics on top of
 * one blocking request.  Backends use the platform HTTP stack:
 *
 *   Windows   WinHTTP / WinINet
 *   ESP32     esp_http_client + mbedTLS
 *   Android   HttpURLConnection / OkHttp (through the SDL/JNI glue; last)
 *
 * v1 scope: http:// and https://, GET/POST/HEAD, request headers/body,
 * response status/reason/headers/body, bounded timeout.  Raw sockets/UDP
 * (SocketConnection/DatagramConnection) stay ConnectionNotFoundException.
 * request() is the whole-buffer path.  open_writer() is the optional streaming
 * path used by HttpOutputStream.flush(): a backend may require Content-Length
 * to frame the request, and may return SM_HTTP_UNSUPPORTED so the core falls
 * back to request().
 *
 * Redirects are followed by the backend, matching the C# oracle's HttpClient.
 * TLS certificates are validated by default.  A response is buffered whole
 * (the oracle buffers too); a backend may cap the body and return
 * SM_HTTP_IO_ERROR for oversized responses.
 *
 * request()/writer writes block the calling OS thread.  The core calls them
 * from a guest thread after releasing the scheduler token, so other guest
 * threads keep running (the C# oracle does the same with Scheduler.RunBlocking).
 */

typedef struct SmHttpHeader {
    const char *name;
    const char *value;
} SmHttpHeader;

typedef struct SmHttpRequest {
    const char *method;        /* "GET" / "POST" / "HEAD" */
    const char *url;           /* absolute http:// or https:// URL */
    const SmHttpHeader *headers; /* NULL when header_count == 0 */
    size_t header_count;
    const uint8_t *body;       /* NULL when no request body */
    size_t body_length;
    /* Total request budget in milliseconds.  The core always supplies a value:
     * 60000 when j2me.http.timeout is absent or malformed, and 0 when the
     * property explicitly disables the limit (F32). */
    uint32_t timeout_ms;
    /* Connection-establishment budget (DNS + TCP + TLS where the backend can
     * distinguish it).  The core supplies 15000, matching the C# oracle. */
    uint32_t connect_timeout_ms;
} SmHttpRequest;

typedef struct SmHttpResponse {
    int status;                /* HTTP status code, e.g. 200 */
    const char *reason;        /* may be NULL; owned by the backend */
    const SmHttpHeader *headers; /* owned by the backend until free */
    size_t header_count;
    const uint8_t *body;       /* owned by the backend until free */
    size_t body_length;
    void *ctx;                 /* backend-private response handle */
} SmHttpResponse;

typedef enum SmHttpResult {
    SM_HTTP_OK = 0,
    SM_HTTP_TIMEOUT,
    SM_HTTP_IO_ERROR,
    SM_HTTP_TLS_ERROR,
    SM_HTTP_UNSUPPORTED
} SmHttpResult;

/* Streaming request body sink.  open_writer() starts the request and returns
 * one writer; each write() may block and must consume/copy `data` before it
 * returns.  finish() completes the request, fills `out`, and releases the
 * writer; abort() releases it without producing a response.  A backend that
 * cannot stream leaves SmHalHttp.open_writer NULL; the core then keeps the
 * historical whole-buffer path.  The backend must copy the request URL,
 * method and headers during open_writer(); they are not kept alive afterwards. */
typedef struct SmHttpWriter {
    void *ctx;
    SmHttpResult (*write)(void *ctx, const uint8_t *data, size_t length,
                          char *errbuf, size_t errcap);
    SmHttpResult (*finish)(void *ctx, SmHttpResponse *out, char *errbuf,
                           size_t errcap);
    void (*abort)(void *ctx);
} SmHttpWriter;

typedef struct SmHalHttp {
    void *ctx;
    /* Performs one request.  On SM_HTTP_OK, `out` is filled and must be
     * released with response_free(); on failure `out` is zeroed and `errbuf`
     * gets an ASCII diagnostic. */
    SmHttpResult (*request)(void *ctx, const SmHttpRequest *request,
                            SmHttpResponse *out, char *errbuf, size_t errcap);
    /* Optional streaming request path.  NULL means "buffer the body through
     * request()" (the pre-A23 behaviour). */
    SmHttpResult (*open_writer)(void *ctx, const SmHttpRequest *request,
                                SmHttpWriter *out, char *errbuf,
                                size_t errcap);
    /* Releases the backend-owned response fields.  Safe on a zeroed response. */
    void (*response_free)(void *ctx, SmHttpResponse *response);
} SmHalHttp;

#endif
