#ifdef _WIN32

#include "hal/http.h"

#include <windows.h>
#include <winhttp.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* WinHTTP-backed SmHalHttp.
 *
 * One request() call owns one WinHTTP session/connection/request and blocks
 * until the whole response has been buffered.  The core copies the response
 * into the Java heap and then calls response_free(); no WinHTTP handle escapes
 * this file. */

#define SM_WINHTTP_MAX_BODY (16u * 1024u * 1024u)



static SmHttpResult map_winhttp_error(DWORD error)
{
    switch (error) {
    case ERROR_WINHTTP_TIMEOUT:
        return SM_HTTP_TIMEOUT;
    case ERROR_WINHTTP_SECURE_FAILURE:
    case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:
    case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
    case ERROR_WINHTTP_SECURE_CERT_REV_FAILED:
    case ERROR_WINHTTP_SECURE_CERT_REVOKED:
    case ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE:
    case ERROR_WINHTTP_SECURE_INVALID_CA:
    case ERROR_WINHTTP_SECURE_INVALID_CERT:
        return SM_HTTP_TLS_ERROR;
    case ERROR_WINHTTP_INVALID_URL:
    case ERROR_WINHTTP_UNRECOGNIZED_SCHEME:
    case ERROR_WINHTTP_INVALID_OPTION:
        return SM_HTTP_UNSUPPORTED;
    default:
        return SM_HTTP_IO_ERROR;
    }
}

static void set_error(char *errbuf, size_t errcap, const char *what,
                      DWORD error)
{
    if (errbuf != NULL && errcap > 0) {
        (void)snprintf(errbuf, errcap, "%s (WinHTTP %lu)", what,
                       (unsigned long)error);
    }
}

static bool is_loopback_host(const wchar_t *host)
{
    if (host == NULL) {
        return false;
    }
    return _wcsicmp(host, L"localhost") == 0 || wcscmp(host, L"::1") == 0 ||
           wcscmp(host, L"[::1]") == 0 || wcsncmp(host, L"127.", 4) == 0;
}

static wchar_t *wide_from_utf8(const char *text)
{
    if (text == NULL) {
        return NULL;
    }
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1,
                                     NULL, 0);
    if (length <= 0) {
        return NULL;
    }
    wchar_t *wide = (wchar_t *)malloc((size_t)length * sizeof(*wide));
    if (wide == NULL) {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide,
                            length) <= 0) {
        free(wide);
        return NULL;
    }
    return wide;
}

static char *utf8_from_wide(const wchar_t *text)
{
    if (text == NULL) {
        return NULL;
    }
    int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL,
                                     NULL);
    if (length <= 0) {
        return NULL;
    }
    char *utf8 = (char *)malloc((size_t)length);
    if (utf8 == NULL) {
        return NULL;
    }
    if (WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, length, NULL,
                            NULL) <= 0) {
        free(utf8);
        return NULL;
    }
    return utf8;
}

static char *copy_range(const char *text, size_t length)
{
    char *copy = (char *)malloc(length + 1u);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

static void free_headers(SmHttpResponse *response)
{
    if (response == NULL) {
        return;
    }
    if (response->headers != NULL) {
        for (size_t i = 0; i < response->header_count; i++) {
            free((void *)response->headers[i].name);
            free((void *)response->headers[i].value);
        }
        free((void *)response->headers);
    }
    free((void *)response->reason);
    free((void *)response->body);
    response->headers = NULL;
    response->header_count = 0;
    response->reason = NULL;
    response->body = NULL;
    response->body_length = 0;
    response->ctx = NULL;
}

static bool add_header(SmHttpResponse *response, const char *name,
                       const char *value, size_t name_length,
                       size_t value_length)
{
    SmHttpHeader *grown = (SmHttpHeader *)realloc(
        (void *)response->headers,
        (response->header_count + 1u) * sizeof(*response->headers));
    if (grown == NULL) {
        return false;
    }
    response->headers = grown;
    SmHttpHeader *header = &grown[response->header_count];
    header->name = copy_range(name, name_length);
    header->value = copy_range(value, value_length);
    if (header->name == NULL || header->value == NULL) {
        free((void *)header->name);
        free((void *)header->value);
        header->name = NULL;
        header->value = NULL;
        return false;
    }
    response->header_count++;
    return true;
}

static bool parse_raw_headers(char *raw, SmHttpResponse *response)
{
    char *line = raw;
    bool first = true;
    while (line != NULL && *line != '\0') {
        char *eol = strstr(line, "\r\n");
        if (eol == NULL) {
            eol = line + strlen(line);
        }
        if (first) {
            first = false;
        } else if (eol > line) {
            char *colon = (char *)memchr(line, ':', (size_t)(eol - line));
            if (colon != NULL) {
                char *name = line;
                char *value = colon + 1;
                while (name < colon && (*name == ' ' || *name == '\t')) {
                    name++;
                }
                char *name_end = colon;
                while (name_end > name &&
                       (name_end[-1] == ' ' || name_end[-1] == '\t')) {
                    name_end--;
                }
                while (value < eol && (*value == ' ' || *value == '\t')) {
                    value++;
                }
                char *value_end = eol;
                while (value_end > value &&
                       (value_end[-1] == ' ' || value_end[-1] == '\t' ||
                        value_end[-1] == '\r')) {
                    value_end--;
                }
                if (name_end > name &&
                    !add_header(response, name, value,
                                (size_t)(name_end - name),
                                (size_t)(value_end - value))) {
                    return false;
                }
            }
        }
        if (*eol == '\0') {
            break;
        }
        line = eol + 2;
    }
    return true;
}

static bool query_raw_headers(HINTERNET request, SmHttpResponse *response)
{
    DWORD bytes = 0;
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF,
                             WINHTTP_HEADER_NAME_BY_INDEX, NULL, &bytes,
                             WINHTTP_NO_HEADER_INDEX) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        return false;
    }
    if (bytes == 0) {
        return true;
    }
    wchar_t *wide = (wchar_t *)calloc(1, bytes + sizeof(wchar_t));
    if (wide == NULL) {
        return false;
    }
    DWORD query_bytes = bytes;
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF,
                             WINHTTP_HEADER_NAME_BY_INDEX, wide, &query_bytes,
                             WINHTTP_NO_HEADER_INDEX)) {
        free(wide);
        return false;
    }
    char *utf8 = utf8_from_wide(wide);
    free(wide);
    if (utf8 == NULL) {
        return false;
    }
    bool ok = parse_raw_headers(utf8, response);
    free(utf8);
    return ok;
}

static char *query_reason(HINTERNET request)
{
    DWORD bytes = 0;
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_TEXT,
                             WINHTTP_HEADER_NAME_BY_INDEX, NULL, &bytes,
                             WINHTTP_NO_HEADER_INDEX) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        return copy_range("", 0);
    }
    if (bytes == 0) {
        return copy_range("", 0);
    }
    wchar_t *wide = (wchar_t *)calloc(1, bytes + sizeof(wchar_t));
    if (wide == NULL) {
        return NULL;
    }
    DWORD query_bytes = bytes;
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_TEXT,
                             WINHTTP_HEADER_NAME_BY_INDEX, wide, &query_bytes,
                             WINHTTP_NO_HEADER_INDEX)) {
        free(wide);
        return copy_range("", 0);
    }
    char *utf8 = utf8_from_wide(wide);
    free(wide);
    return utf8;
}

static bool add_request_header(HINTERNET request, const char *name,
                               const char *value)
{
    if (name == NULL || value == NULL) {
        return true;
    }
    size_t length = strlen(name) + strlen(value) + 3u;
    char *line = (char *)malloc(length);
    if (line == NULL) {
        return false;
    }
    (void)snprintf(line, length, "%s: %s", name, value);
    wchar_t *wide = wide_from_utf8(line);
    free(line);
    if (wide == NULL) {
        return false;
    }
    BOOL ok = WinHttpAddRequestHeaders(request, wide, (DWORD)-1,
                                       WINHTTP_ADDREQ_FLAG_ADD);
    free(wide);
    return ok != FALSE;
}

static bool read_body(HINTERNET request, SmHttpResponse *response,
                      SmHttpResult *result, char *errbuf, size_t errcap)
{
    size_t length = 0;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available)) {
            DWORD error = GetLastError();
            *result = map_winhttp_error(error);
            set_error(errbuf, errcap, "WinHttpQueryDataAvailable", error);
            return false;
        }
        if (available == 0) {
            return true;
        }
        if (available > SM_WINHTTP_MAX_BODY - length) {
            *result = SM_HTTP_IO_ERROR;
            (void)snprintf(errbuf, errcap, "response body too large");
            return false;
        }
        uint8_t *grown = (uint8_t *)realloc((void *)response->body,
                                            length + available);
        if (grown == NULL) {
            *result = SM_HTTP_IO_ERROR;
            (void)snprintf(errbuf, errcap, "response body allocation");
            return false;
        }
        response->body = grown;
        DWORD read = 0;
        if (!WinHttpReadData(request, grown + length, available, &read)) {
            DWORD error = GetLastError();
            *result = map_winhttp_error(error);
            set_error(errbuf, errcap, "WinHttpReadData", error);
            return false;
        }
        length += read;
        response->body_length = length;
        if (read == 0) {
            return true;
        }
    }
}

typedef struct WinHttpHandles {
    HINTERNET session;
    HINTERNET connection;
    HINTERNET handle;
} WinHttpHandles;

static void win_http_close(WinHttpHandles *handles)
{
    if (handles == NULL) {
        return;
    }
    if (handles->handle != NULL) {
        WinHttpCloseHandle(handles->handle);
    }
    if (handles->connection != NULL) {
        WinHttpCloseHandle(handles->connection);
    }
    if (handles->session != NULL) {
        WinHttpCloseHandle(handles->session);
    }
    memset(handles, 0, sizeof(*handles));
}

/* Opens session/connection/request and installs headers.  The caller owns the
 * handles and either sends a buffered body (request()) or streams it
 * (open_writer()). */
static SmHttpResult win_http_open_request(const SmHttpRequest *request,
                                          WinHttpHandles *out, char *errbuf,
                                          size_t errcap)
{
    memset(out, 0, sizeof(*out));
    if (request == NULL || request->url == NULL) {
        (void)snprintf(errbuf, errcap, "invalid HTTP request");
        return SM_HTTP_UNSUPPORTED;
    }
    SmHttpResult result = SM_HTTP_IO_ERROR;
    wchar_t *url = NULL;
    wchar_t *host = NULL;
    wchar_t *path = NULL;
    wchar_t *method = NULL;
    URL_COMPONENTS components;
    memset(&components, 0, sizeof(components));
    components.dwStructSize = sizeof(components);
    components.dwHostNameLength = (DWORD)-1;
    components.dwUrlPathLength = (DWORD)-1;
    components.dwExtraInfoLength = (DWORD)-1;

    url = wide_from_utf8(request->url);
    if (url == NULL) {
        (void)snprintf(errbuf, errcap, "invalid HTTP URL encoding");
        result = SM_HTTP_UNSUPPORTED;
        goto cleanup;
    }
    if (!WinHttpCrackUrl(url, 0, 0, &components) ||
        (components.nScheme != INTERNET_SCHEME_HTTP &&
         components.nScheme != INTERNET_SCHEME_HTTPS) ||
        components.lpszHostName == NULL || components.dwHostNameLength == 0) {
        DWORD error = GetLastError();
        (void)snprintf(errbuf, errcap, "invalid HTTP URL (WinHTTP %lu)",
                       (unsigned long)error);
        result = SM_HTTP_UNSUPPORTED;
        goto cleanup;
    }
    host = (wchar_t *)calloc(components.dwHostNameLength + 1u,
                             sizeof(*host));
    if (host == NULL) {
        (void)snprintf(errbuf, errcap, "HTTP host allocation");
        goto cleanup;
    }
    memcpy(host, components.lpszHostName,
           (size_t)components.dwHostNameLength * sizeof(*host));

    size_t path_offset = components.dwUrlPathLength == 0 ? 1u : 0u;
    size_t path_length = path_offset + (size_t)components.dwUrlPathLength + 1u;
    if (components.lpszExtraInfo != NULL) {
        path_length += (size_t)components.dwExtraInfoLength;
    }
    path = (wchar_t *)calloc(path_length, sizeof(*path));
    if (path == NULL) {
        (void)snprintf(errbuf, errcap, "HTTP path allocation");
        goto cleanup;
    }
    if (components.dwUrlPathLength == 0) {
        path[0] = L'/';
    } else {
        memcpy(path, components.lpszUrlPath,
               (size_t)components.dwUrlPathLength * sizeof(*path));
    }
    if (components.lpszExtraInfo != NULL && components.dwExtraInfoLength > 0) {
        memcpy(path + path_offset + components.dwUrlPathLength,
               components.lpszExtraInfo,
               (size_t)components.dwExtraInfoLength * sizeof(*path));
    }

    method = wide_from_utf8(request->method != NULL ? request->method : "GET");
    if (method == NULL) {
        (void)snprintf(errbuf, errcap, "HTTP method allocation");
        goto cleanup;
    }

    /* The C# oracle bypasses proxies for loopback.  WinHTTP's default proxy
     * path can spend seconds on WPAD before a localhost request, which also
     * makes the timeout test look wrong.  SHARME_HTTP_PROXY lets a desktop
     * match the C# HttpClient proxy path explicitly during triage. */
    wchar_t proxy[512];
    DWORD proxy_length = GetEnvironmentVariableW(
        L"SHARME_HTTP_PROXY", proxy, (DWORD)(sizeof(proxy) / sizeof(proxy[0])));
    DWORD access_type = is_loopback_host(host)
                            ? WINHTTP_ACCESS_TYPE_NO_PROXY
                            : WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
    LPCWSTR proxy_name = WINHTTP_NO_PROXY_NAME;
    if (proxy_length > 0 && proxy_length < sizeof(proxy) / sizeof(proxy[0])) {
        access_type = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
        proxy_name = proxy;
    }
    out->session = WinHttpOpen(L"J2ME/0.1", access_type, proxy_name,
                               WINHTTP_NO_PROXY_BYPASS, 0);
    if (out->session == NULL) {
        DWORD error = GetLastError();
        result = map_winhttp_error(error);
        set_error(errbuf, errcap, "WinHttpOpen", error);
        goto cleanup;
    }
    /* WinHTTP treats 0 as "no timeout"; the core supplies 60000 when the
     * Java-side property is absent and 0 only when it is explicitly disabled.
     * Resolve/connect use the separate 15 s budget; send/receive use the
     * request budget. */
    DWORD timeout = (DWORD)request->timeout_ms;
    DWORD connect_timeout = (DWORD)request->connect_timeout_ms;
    (void)WinHttpSetTimeouts(out->session, connect_timeout, connect_timeout,
                             timeout, timeout);

    INTERNET_PORT port = (INTERNET_PORT)components.nPort;
    if (port == 0) {
        port = components.nScheme == INTERNET_SCHEME_HTTPS ? 443 : 80;
    }
    out->connection = WinHttpConnect(out->session, host, port, 0);
    if (out->connection == NULL) {
        DWORD error = GetLastError();
        result = map_winhttp_error(error);
        set_error(errbuf, errcap, "WinHttpConnect", error);
        goto cleanup;
    }
    DWORD flags = components.nScheme == INTERNET_SCHEME_HTTPS
                      ? WINHTTP_FLAG_SECURE
                      : 0;
    out->handle = WinHttpOpenRequest(out->connection, method, path, NULL,
                                     WINHTTP_NO_REFERER,
                                     WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (out->handle == NULL) {
        DWORD error = GetLastError();
        result = map_winhttp_error(error);
        set_error(errbuf, errcap, "WinHttpOpenRequest", error);
        goto cleanup;
    }
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    (void)WinHttpSetOption(out->handle, WINHTTP_OPTION_REDIRECT_POLICY,
                           &redirect, sizeof(redirect));

    for (size_t i = 0; i < request->header_count; i++) {
        if (!add_request_header(out->handle, request->headers[i].name,
                                request->headers[i].value)) {
            DWORD error = GetLastError();
            result = SM_HTTP_IO_ERROR;
            set_error(errbuf, errcap, "WinHttpAddRequestHeaders", error);
            goto cleanup;
        }
    }
    result = SM_HTTP_OK;

cleanup:
    free(url);
    free(host);
    free(path);
    free(method);
    if (result != SM_HTTP_OK) {
        win_http_close(out);
    }
    return result;
}

static SmHttpResult win_http_fill_response(HINTERNET handle,
                                           SmHttpResponse *out, char *errbuf,
                                           size_t errcap)
{
    SmHttpResult result = SM_HTTP_IO_ERROR;
    DWORD status = 0;
    DWORD status_bytes = sizeof(status);
    if (!WinHttpQueryHeaders(handle,
                             WINHTTP_QUERY_STATUS_CODE |
                                 WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status,
                             &status_bytes, WINHTTP_NO_HEADER_INDEX)) {
        DWORD error = GetLastError();
        result = map_winhttp_error(error);
        set_error(errbuf, errcap, "WinHttpQueryHeaders(status)", error);
        return result;
    }
    out->status = (int)status;
    out->reason = query_reason(handle);
    if (out->reason == NULL) {
        (void)snprintf(errbuf, errcap, "HTTP reason allocation");
        return result;
    }
    if (!query_raw_headers(handle, out)) {
        DWORD error = GetLastError();
        result = SM_HTTP_IO_ERROR;
        set_error(errbuf, errcap, "WinHttpQueryHeaders(headers)", error);
        return result;
    }
    if (!read_body(handle, out, &result, errbuf, errcap)) {
        return result;
    }
    return SM_HTTP_OK;
}

static SmHttpResult win_http_request(void *ctx, const SmHttpRequest *request,
                                     SmHttpResponse *out, char *errbuf,
                                     size_t errcap)
{
    (void)ctx;
    if (out == NULL) {
        (void)snprintf(errbuf, errcap, "invalid HTTP response");
        return SM_HTTP_UNSUPPORTED;
    }
    memset(out, 0, sizeof(*out));
    if (errbuf != NULL && errcap > 0) {
        errbuf[0] = '\0';
    }
    WinHttpHandles handles;
    SmHttpResult result =
        win_http_open_request(request, &handles, errbuf, errcap);
    if (result != SM_HTTP_OK) {
        return result;
    }
    if (request->body_length > 0xFFFFFFFFu) {
        (void)snprintf(errbuf, errcap, "HTTP request body too large");
        result = SM_HTTP_UNSUPPORTED;
        goto cleanup;
    }
    if (!WinHttpSendRequest(handles.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            (LPVOID)request->body,
                            (DWORD)request->body_length,
                            (DWORD)request->body_length, 0)) {
        DWORD error = GetLastError();
        result = map_winhttp_error(error);
        set_error(errbuf, errcap, "WinHttpSendRequest", error);
        goto cleanup;
    }
    if (!WinHttpReceiveResponse(handles.handle, NULL)) {
        DWORD error = GetLastError();
        result = map_winhttp_error(error);
        set_error(errbuf, errcap, "WinHttpReceiveResponse", error);
        goto cleanup;
    }
    result = win_http_fill_response(handles.handle, out, errbuf, errcap);

cleanup:
    win_http_close(&handles);
    if (result != SM_HTTP_OK) {
        free_headers(out);
    }
    return result;
}

typedef struct WinHttpWriter {
    WinHttpHandles handles;
} WinHttpWriter;

static SmHttpResult win_http_writer_write(void *ctx, const uint8_t *data,
                                          size_t length, char *errbuf,
                                          size_t errcap)
{
    WinHttpWriter *writer = (WinHttpWriter *)ctx;
    if (writer == NULL || writer->handles.handle == NULL) {
        (void)snprintf(errbuf, errcap, "HTTP writer is not open");
        return SM_HTTP_IO_ERROR;
    }
    size_t offset = 0;
    while (offset < length) {
        size_t remaining = length - offset;
        DWORD chunk = remaining > 0xFFFFFFFFu ? 0xFFFFFFFFu
                                               : (DWORD)remaining;
        DWORD written = 0;
        if (!WinHttpWriteData(writer->handles.handle, data + offset, chunk,
                              &written)) {
            DWORD error = GetLastError();
            set_error(errbuf, errcap, "WinHttpWriteData", error);
            return map_winhttp_error(error);
        }
        if (written == 0) {
            (void)snprintf(errbuf, errcap, "WinHttpWriteData wrote 0 bytes");
            return SM_HTTP_IO_ERROR;
        }
        offset += written;
    }
    return SM_HTTP_OK;
}

static SmHttpResult win_http_writer_finish(void *ctx, SmHttpResponse *out,
                                           char *errbuf, size_t errcap)
{
    WinHttpWriter *writer = (WinHttpWriter *)ctx;
    if (writer == NULL || out == NULL) {
        (void)snprintf(errbuf, errcap, "HTTP writer is not open");
        return SM_HTTP_IO_ERROR;
    }
    memset(out, 0, sizeof(*out));
    SmHttpResult result = SM_HTTP_IO_ERROR;
    if (!WinHttpReceiveResponse(writer->handles.handle, NULL)) {
        DWORD error = GetLastError();
        result = map_winhttp_error(error);
        set_error(errbuf, errcap, "WinHttpReceiveResponse", error);
        goto cleanup;
    }
    result = win_http_fill_response(writer->handles.handle, out, errbuf,
                                    errcap);
cleanup:
    win_http_close(&writer->handles);
    free(writer);
    if (result != SM_HTTP_OK) {
        free_headers(out);
    }
    return result;
}

static void win_http_writer_abort(void *ctx)
{
    WinHttpWriter *writer = (WinHttpWriter *)ctx;
    if (writer == NULL) {
        return;
    }
    win_http_close(&writer->handles);
    free(writer);
}

static const char *request_header_value(const SmHttpRequest *request,
                                        const char *name)
{
    if (request == NULL || name == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < request->header_count; i++) {
        if (request->headers[i].name != NULL &&
            _stricmp(request->headers[i].name, name) == 0) {
            return request->headers[i].value;
        }
    }
    return NULL;
}

static SmHttpResult win_http_open_writer(void *ctx, const SmHttpRequest *request,
                                         SmHttpWriter *out, char *errbuf,
                                         size_t errcap)
{
    (void)ctx;
    if (out == NULL) {
        (void)snprintf(errbuf, errcap, "invalid HTTP writer");
        return SM_HTTP_UNSUPPORTED;
    }
    memset(out, 0, sizeof(*out));
    WinHttpWriter *writer = (WinHttpWriter *)calloc(1, sizeof(*writer));
    if (writer == NULL) {
        (void)snprintf(errbuf, errcap, "HTTP writer allocation");
        return SM_HTTP_IO_ERROR;
    }
    SmHttpResult result =
        win_http_open_request(request, &writer->handles, errbuf, errcap);
    if (result != SM_HTTP_OK) {
        free(writer);
        return result;
    }
    /* WinHTTP's chunked path needs an explicit zero-length chunk to finish,
     * which WinHttpWriteData rejects on current Windows versions.  Stream only
     * framed uploads; the core falls back to its whole-buffer path when the
     * caller did not supply Content-Length. */
    const char *content_length =
        request_header_value(request, "Content-Length");
    if (content_length == NULL || content_length[0] == '\0') {
        (void)snprintf(errbuf, errcap,
                       "streaming request needs Content-Length");
        result = SM_HTTP_UNSUPPORTED;
        win_http_close(&writer->handles);
        free(writer);
        return result;
    }
    char *end = NULL;
    unsigned long long parsed = strtoull(content_length, &end, 10);
    while (*end == ' ' || *end == '\t') {
        end++;
    }
    if (end == content_length || *end != '\0' || parsed > 0xFFFFFFFFull) {
        (void)snprintf(errbuf, errcap, "invalid Content-Length");
        result = SM_HTTP_UNSUPPORTED;
        win_http_close(&writer->handles);
        free(writer);
        return result;
    }
    if (!WinHttpSendRequest(writer->handles.handle,
                            WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0,
                            (DWORD)parsed, 0)) {
        DWORD error = GetLastError();
        result = map_winhttp_error(error);
        set_error(errbuf, errcap, "WinHttpSendRequest(stream)", error);
        win_http_close(&writer->handles);
        free(writer);
        return result;
    }
    out->ctx = writer;
    out->write = win_http_writer_write;
    out->finish = win_http_writer_finish;
    out->abort = win_http_writer_abort;
    return SM_HTTP_OK;
}

static void win_http_response_free(void *ctx, SmHttpResponse *response)
{
    (void)ctx;
    free_headers(response);
    if (response != NULL) {
        response->status = 0;
    }
}

void sm_win32_http_init(SmHalHttp *http)
{
    if (http == NULL) {
        return;
    }
    memset(http, 0, sizeof(*http));
    http->ctx = NULL;
    http->request = win_http_request;
    http->open_writer = win_http_open_writer;
    http->response_free = win_http_response_free;
}

#endif
