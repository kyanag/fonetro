#ifndef J2ME_HAL_CHARSET_H
#define J2ME_HAL_CHARSET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Optional platform charset service.
 *
 * The core implements the CLDC encodings that do not need a platform table
 * (UTF-8, ISO-8859-1, US-ASCII, UTF-16).  CJK code pages (GBK/GB2312/CP936
 * and GB18030) are delegated to the host because a complete mapping table is
 * platform data, not runtime policy.
 *
 * Both callbacks convert between the requested encoding and UTF-8.  On
 * success they allocate the output with malloc(); the caller frees it with
 * free().  Return SM_CHARSET_UNSUPPORTED for an unknown encoding name and
 * SM_CHARSET_ERROR for an allocation/conversion failure. */

typedef enum SmCharsetStatus {
    SM_CHARSET_OK = 0,
    SM_CHARSET_UNSUPPORTED = 1,
    SM_CHARSET_ERROR = 2
} SmCharsetStatus;

typedef SmCharsetStatus (*SmCharsetDecodeFn)(
    void *ctx, const char *encoding, const uint8_t *bytes, size_t byte_count,
    uint8_t **utf8, size_t *utf8_length, char *errbuf, size_t errcap);

typedef SmCharsetStatus (*SmCharsetEncodeFn)(
    void *ctx, const char *encoding, const uint8_t *utf8, size_t utf8_length,
    uint8_t **bytes, size_t *byte_count, char *errbuf, size_t errcap);

typedef struct SmHalCharset {
    void *ctx;
    SmCharsetDecodeFn decode;
    SmCharsetEncodeFn encode;
} SmHalCharset;

#endif
