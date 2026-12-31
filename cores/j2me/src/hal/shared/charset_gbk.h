#ifndef J2ME_HAL_SHARED_CHARSET_GBK_H
#define J2ME_HAL_SHARED_CHARSET_GBK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* GBK/GB2312/CP936 and GB18030 conversion to/from UTF-8.
 *
 * The mapping data lives in charset_gbk_tables.h (generated from the Python
 * codecs).  This module is platform-neutral so the ESP32 HAL and host tests can
 * share exactly the same table and validation rules.  The caller owns the
 * returned buffer and releases it with free().
 */
bool sm_gbk_supported_encoding(const char *encoding);

bool sm_gbk_decode_utf8(const char *encoding, const uint8_t *bytes,
                        size_t byte_count, uint8_t **utf8,
                        size_t *utf8_length, char *errbuf, size_t errcap);

bool sm_gbk_encode_utf8(const char *encoding, const uint8_t *utf8,
                        size_t utf8_length, uint8_t **bytes,
                        size_t *byte_count, char *errbuf, size_t errcap);

#endif
