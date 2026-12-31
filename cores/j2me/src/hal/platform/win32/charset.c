#include "hal/platform/win32/charset.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static bool ascii_equal(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static UINT code_page(const char *encoding)
{
    if (encoding == NULL) {
        return 0;
    }
    if (ascii_equal(encoding, "GBK") || ascii_equal(encoding, "GB2312") ||
        ascii_equal(encoding, "GB2312-80") ||
        ascii_equal(encoding, "GB2312-1980") ||
        ascii_equal(encoding, "CP936")) {
        return 936;
    }
    if (ascii_equal(encoding, "GB18030")) {
        return 54936;
    }
    return 0;
}

static SmCharsetStatus decode_utf8(void *ctx, const char *encoding,
                                   const uint8_t *bytes, size_t byte_count,
                                   uint8_t **utf8, size_t *utf8_length,
                                   char *errbuf, size_t errcap)
{
    (void)ctx;
    if (utf8 == NULL || utf8_length == NULL) {
        return SM_CHARSET_ERROR;
    }
    *utf8 = NULL;
    *utf8_length = 0;
    UINT cp = code_page(encoding);
    if (cp == 0) {
        return SM_CHARSET_UNSUPPORTED;
    }
    if (byte_count > (size_t)INT_MAX) {
        (void)snprintf(errbuf, errcap, "charset: input too large");
        return SM_CHARSET_ERROR;
    }
    if (byte_count == 0) {
        uint8_t *empty = (uint8_t *)malloc(1);
        if (empty == NULL) {
            return SM_CHARSET_ERROR;
        }
        empty[0] = '\0';
        *utf8 = empty;
        return SM_CHARSET_OK;
    }
    int wide_length = MultiByteToWideChar(
        cp, 0, (LPCCH)bytes, (int)byte_count, NULL, 0);
    if (wide_length <= 0) {
        (void)snprintf(errbuf, errcap, "charset: cannot decode %s",
                       encoding);
        return SM_CHARSET_ERROR;
    }
    wchar_t *wide =
        (wchar_t *)malloc(((size_t)wide_length + 1u) * sizeof(wchar_t));
    if (wide == NULL) {
        (void)snprintf(errbuf, errcap, "charset: out of memory");
        return SM_CHARSET_ERROR;
    }
    if (MultiByteToWideChar(cp, 0, (LPCCH)bytes, (int)byte_count, wide,
                            wide_length) != wide_length) {
        free(wide);
        (void)snprintf(errbuf, errcap, "charset: decode failed %s",
                       encoding);
        return SM_CHARSET_ERROR;
    }
    int utf8_size = WideCharToMultiByte(CP_UTF8, 0, wide, wide_length, NULL,
                                        0, NULL, NULL);
    if (utf8_size <= 0) {
        free(wide);
        (void)snprintf(errbuf, errcap, "charset: UTF-8 conversion failed");
        return SM_CHARSET_ERROR;
    }
    uint8_t *out = (uint8_t *)malloc((size_t)utf8_size + 1u);
    if (out == NULL) {
        free(wide);
        (void)snprintf(errbuf, errcap, "charset: out of memory");
        return SM_CHARSET_ERROR;
    }
    if (WideCharToMultiByte(CP_UTF8, 0, wide, wide_length, (LPSTR)out,
                            utf8_size, NULL, NULL) != utf8_size) {
        free(wide);
        free(out);
        (void)snprintf(errbuf, errcap, "charset: UTF-8 conversion failed");
        return SM_CHARSET_ERROR;
    }
    free(wide);
    out[utf8_size] = '\0';
    *utf8 = out;
    *utf8_length = (size_t)utf8_size;
    return SM_CHARSET_OK;
}

static SmCharsetStatus encode_utf8(void *ctx, const char *encoding,
                                   const uint8_t *utf8, size_t utf8_length,
                                   uint8_t **bytes, size_t *byte_count,
                                   char *errbuf, size_t errcap)
{
    (void)ctx;
    if (bytes == NULL || byte_count == NULL) {
        return SM_CHARSET_ERROR;
    }
    *bytes = NULL;
    *byte_count = 0;
    UINT cp = code_page(encoding);
    if (cp == 0) {
        return SM_CHARSET_UNSUPPORTED;
    }
    if (utf8_length > (size_t)INT_MAX) {
        (void)snprintf(errbuf, errcap, "charset: input too large");
        return SM_CHARSET_ERROR;
    }
    if (utf8_length == 0) {
        uint8_t *empty = (uint8_t *)malloc(1);
        if (empty == NULL) {
            return SM_CHARSET_ERROR;
        }
        empty[0] = '\0';
        *bytes = empty;
        return SM_CHARSET_OK;
    }
    int wide_length =
        MultiByteToWideChar(CP_UTF8, 0, (LPCCH)utf8, (int)utf8_length, NULL, 0);
    if (wide_length <= 0) {
        (void)snprintf(errbuf, errcap, "charset: invalid UTF-8");
        return SM_CHARSET_ERROR;
    }
    wchar_t *wide =
        (wchar_t *)malloc(((size_t)wide_length + 1u) * sizeof(wchar_t));
    if (wide == NULL) {
        (void)snprintf(errbuf, errcap, "charset: out of memory");
        return SM_CHARSET_ERROR;
    }
    if (MultiByteToWideChar(CP_UTF8, 0, (LPCCH)utf8, (int)utf8_length, wide,
                            wide_length) != wide_length) {
        free(wide);
        (void)snprintf(errbuf, errcap, "charset: invalid UTF-8");
        return SM_CHARSET_ERROR;
    }
    BOOL used_default = FALSE;
    int out_size = WideCharToMultiByte(cp, WC_NO_BEST_FIT_CHARS, wide,
                                       wide_length, NULL, 0, "?",
                                       &used_default);
    if (out_size <= 0) {
        free(wide);
        (void)snprintf(errbuf, errcap, "charset: cannot encode %s",
                       encoding);
        return SM_CHARSET_ERROR;
    }
    uint8_t *out = (uint8_t *)malloc((size_t)out_size + 1u);
    if (out == NULL) {
        free(wide);
        (void)snprintf(errbuf, errcap, "charset: out of memory");
        return SM_CHARSET_ERROR;
    }
    if (WideCharToMultiByte(cp, WC_NO_BEST_FIT_CHARS, wide, wide_length,
                            (LPSTR)out, out_size, "?", &used_default) !=
        out_size) {
        free(wide);
        free(out);
        (void)snprintf(errbuf, errcap, "charset: encode failed %s",
                       encoding);
        return SM_CHARSET_ERROR;
    }
    free(wide);
    out[out_size] = '\0';
    *bytes = out;
    *byte_count = (size_t)out_size;
    return SM_CHARSET_OK;
}

bool sm_win32_charset_init(SmHalCharset *charset)
{
    if (charset == NULL) {
        return false;
    }
    charset->ctx = NULL;
    charset->decode = decode_utf8;
    charset->encode = encode_utf8;
    return true;
}
