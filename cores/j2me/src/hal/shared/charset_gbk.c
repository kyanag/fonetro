#include "hal/shared/charset_gbk.h"

#include "hal/shared/charset_gbk_tables.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GBK2_COUNT (126u * 190u)
#define GBK_REV_COUNT (sizeof(kGbkRev) / sizeof(kGbkRev[0]))
#define GB18030_EXTRA_COUNT \
    (sizeof(kGb18030Extra) / sizeof(kGb18030Extra[0]))
#define GB18030_EXTRA_REV_COUNT \
    (sizeof(kGb18030ExtraRev) / sizeof(kGb18030ExtraRev[0]))
#define GB_DECODE4_COUNT (sizeof(kGbDecode4) / sizeof(kGbDecode4[0]))
#define GB_ENCODE4_COUNT (sizeof(kGbEncode4) / sizeof(kGbEncode4[0]))

static bool ascii_equal(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        char ca = *a++;
        char cb = *b++;
        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return false;
        }
    }
    return *a == '\0' && *b == '\0';
}

static bool encoding_gbk(const char *encoding)
{
    return ascii_equal(encoding, "GBK") || ascii_equal(encoding, "GB2312") ||
           ascii_equal(encoding, "CP936");
}

static bool encoding_gb18030(const char *encoding)
{
    return ascii_equal(encoding, "GB18030");
}

bool sm_gbk_supported_encoding(const char *encoding)
{
    return encoding_gbk(encoding) || encoding_gb18030(encoding);
}

static bool append_utf8(uint8_t **buf, size_t *length, size_t *capacity,
                        uint32_t cp)
{
    uint8_t encoded[4];
    size_t n;
    if (cp <= 0x7Fu) {
        encoded[0] = (uint8_t)cp;
        n = 1;
    } else if (cp <= 0x7FFu) {
        encoded[0] = (uint8_t)(0xC0u | (cp >> 6));
        encoded[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n = 2;
    } else if (cp <= 0xFFFFu) {
        if (cp >= 0xD800u && cp <= 0xDFFFu) {
            return false;
        }
        encoded[0] = (uint8_t)(0xE0u | (cp >> 12));
        encoded[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
        encoded[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n = 3;
    } else if (cp <= 0x10FFFFu) {
        encoded[0] = (uint8_t)(0xF0u | (cp >> 18));
        encoded[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
        encoded[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
        encoded[3] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n = 4;
    } else {
        return false;
    }
    if (*length > SIZE_MAX - n) {
        return false;
    }
    if (*length + n > *capacity) {
        size_t cap = *capacity == 0 ? 64 : *capacity;
        while (cap < *length + n) {
            if (cap > SIZE_MAX / 2) {
                return false;
            }
            cap *= 2;
        }
        uint8_t *grown = (uint8_t *)realloc(*buf, cap);
        if (grown == NULL) {
            return false;
        }
        *buf = grown;
        *capacity = cap;
    }
    memcpy(*buf + *length, encoded, n);
    *length += n;
    return true;
}

static bool next_utf8(const uint8_t *data, size_t size, size_t *offset,
                      uint32_t *cp)
{
    if (*offset >= size) {
        return false;
    }
    uint8_t b0 = data[(*offset)++];
    if (b0 < 0x80u) {
        *cp = b0;
        return true;
    }
    unsigned need;
    uint32_t value;
    if (b0 < 0xC2u) {
        return false;
    } else if (b0 < 0xE0u) {
        need = 1;
        value = b0 & 0x1Fu;
    } else if (b0 < 0xF0u) {
        need = 2;
        value = b0 & 0x0Fu;
    } else if (b0 < 0xF5u) {
        need = 3;
        value = b0 & 0x07u;
    } else {
        return false;
    }
    if (*offset + need > size) {
        return false;
    }
    for (unsigned i = 0; i < need; i++) {
        uint8_t b = data[(*offset)++];
        if ((b & 0xC0u) != 0x80u) {
            return false;
        }
        value = (value << 6) | (b & 0x3Fu);
    }
    if ((need == 1 && value < 0x80u) || (need == 2 && value < 0x800u) ||
        (need == 3 && value < 0x10000u)) {
        return false;
    }
    if (value > 0x10FFFFu || (value >= 0xD800u && value <= 0xDFFFu)) {
        return false;
    }
    *cp = value;
    return true;
}

static bool gbk_rev_lookup(uint32_t cp, uint16_t *code)
{
    size_t lo = 0;
    size_t hi = GBK_REV_COUNT;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t cp_mid = kGbkRev[mid] >> 16;
        if (cp_mid < cp) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo < GBK_REV_COUNT && (kGbkRev[lo] >> 16) == cp) {
        *code = (uint16_t)(kGbkRev[lo] & 0xFFFFu);
        return true;
    }
    return false;
}

static bool extra_decode_lookup(uint32_t index, uint32_t *cp)
{
    size_t lo = 0;
    size_t hi = GB18030_EXTRA_COUNT;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (kGb18030Extra[mid].key < index) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo < GB18030_EXTRA_COUNT && kGb18030Extra[lo].key == index) {
        *cp = kGb18030Extra[lo].value;
        return true;
    }
    return false;
}

static bool extra_encode_lookup(uint32_t cp, uint16_t *code)
{
    size_t lo = 0;
    size_t hi = GB18030_EXTRA_REV_COUNT;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (kGb18030ExtraRev[mid].key < cp) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo < GB18030_EXTRA_REV_COUNT &&
        kGb18030ExtraRev[lo].key == cp) {
        *code = (uint16_t)(kGb18030ExtraRev[lo].value & 0xFFFFu);
        return true;
    }
    return false;
}

static bool range_lookup(const SmGbRange *ranges, size_t count, uint32_t key,
                         uint32_t *base)
{
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (ranges[mid].a <= key) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo == 0) {
        return false;
    }
    const SmGbRange *range = &ranges[lo - 1];
    if (key - range->a >= range->n) {
        return false;
    }
    *base = range->b + (key - range->a);
    return true;
}

static bool decode_2byte(uint32_t index, bool gb18030, uint32_t *cp)
{
    if (gb18030 && extra_decode_lookup(index, cp)) {
        return *cp != 0;
    }
    if (index >= GBK2_COUNT) {
        return false;
    }
    *cp = kGbk2[index];
    return *cp != 0;
}

bool sm_gbk_decode_utf8(const char *encoding, const uint8_t *bytes,
                        size_t byte_count, uint8_t **utf8,
                        size_t *utf8_length, char *errbuf, size_t errcap)
{
    if (utf8 == NULL || utf8_length == NULL) {
        return false;
    }
    *utf8 = NULL;
    *utf8_length = 0;
    if (!sm_gbk_supported_encoding(encoding)) {
        (void)snprintf(errbuf, errcap, "charset: unsupported %s",
                       encoding != NULL ? encoding : "(null)");
        return false;
    }
    bool gb18030 = encoding_gb18030(encoding);
    uint8_t *out = NULL;
    size_t length = 0;
    size_t capacity = 0;
    size_t i = 0;
    while (i < byte_count) {
        uint8_t b = bytes[i];
        uint32_t cp = 0;
        if (b < 0x80u) {
            cp = b;
            i++;
        } else if (b >= 0x81u && b <= 0xFEu) {
            if (i + 1u >= byte_count) {
                goto bad;
            }
            uint8_t t = bytes[i + 1u];
            if (gb18030 && t >= 0x30u && t <= 0x39u) {
                if (i + 3u >= byte_count) {
                    goto bad;
                }
                uint8_t t2 = bytes[i + 2u];
                uint8_t t3 = bytes[i + 3u];
                if (t2 < 0x81u || t2 > 0xFEu || t3 < 0x30u ||
                    t3 > 0x39u) {
                    goto bad;
                }
                uint32_t index =
                    ((((uint32_t)(b - 0x81u) * 10u + (uint32_t)(t - 0x30u)) *
                           126u +
                       (uint32_t)(t2 - 0x81u)) *
                          10u +
                      (uint32_t)(t3 - 0x30u));
                if (!range_lookup(kGbDecode4, GB_DECODE4_COUNT, index,
                                  &cp)) {
                    goto bad;
                }
                i += 4u;
            } else if (t >= 0x40u && t <= 0xFEu && t != 0x7Fu) {
                uint32_t index =
                    (uint32_t)(b - 0x81u) * 190u +
                    (uint32_t)(t - 0x40u - (t > 0x7Fu ? 1u : 0u));
                if (!decode_2byte(index, gb18030, &cp)) {
                    goto bad;
                }
                i += 2u;
            } else {
                goto bad;
            }
        } else {
            goto bad;
        }
        if (!append_utf8(&out, &length, &capacity, cp)) {
            goto oom;
        }
    }
    *utf8 = out;
    *utf8_length = length;
    return true;

bad:
    free(out);
    (void)snprintf(errbuf, errcap,
                   "charset: invalid GBK/GB18030 sequence");
    return false;
oom:
    free(out);
    (void)snprintf(errbuf, errcap, "charset: out of memory");
    return false;
}

bool sm_gbk_encode_utf8(const char *encoding, const uint8_t *utf8,
                        size_t utf8_length, uint8_t **bytes,
                        size_t *byte_count, char *errbuf, size_t errcap)
{
    if (bytes == NULL || byte_count == NULL) {
        return false;
    }
    *bytes = NULL;
    *byte_count = 0;
    if (!sm_gbk_supported_encoding(encoding)) {
        (void)snprintf(errbuf, errcap, "charset: unsupported %s",
                       encoding != NULL ? encoding : "(null)");
        return false;
    }
    bool gb18030 = encoding_gb18030(encoding);
    uint8_t *out = NULL;
    size_t length = 0;
    size_t offset = 0;
    uint32_t unmappable_cp = 0;
    while (offset < utf8_length) {
        uint32_t cp;
        if (!next_utf8(utf8, utf8_length, &offset, &cp)) {
            goto bad;
        }
        uint8_t encoded[4];
        size_t n;
        uint16_t code = 0;
        if (cp <= 0x7Fu) {
            encoded[0] = (uint8_t)cp;
            n = 1;
        } else if (gb18030 && extra_encode_lookup(cp, &code)) {
            encoded[0] = (uint8_t)(code >> 8);
            encoded[1] = (uint8_t)(code & 0xFFu);
            n = 2;
        } else if (gbk_rev_lookup(cp, &code)) {
            encoded[0] = (uint8_t)(code >> 8);
            encoded[1] = (uint8_t)(code & 0xFFu);
            n = 2;
        } else if (gb18030) {
            uint32_t index = 0;
            if (!range_lookup(kGbEncode4, GB_ENCODE4_COUNT, cp, &index)) {
                unmappable_cp = cp;
                goto unmappable;
            }
            encoded[3] = (uint8_t)(0x30u + (index % 10u));
            index /= 10u;
            encoded[2] = (uint8_t)(0x81u + (index % 126u));
            index /= 126u;
            encoded[1] = (uint8_t)(0x30u + (index % 10u));
            index /= 10u;
            encoded[0] = (uint8_t)(0x81u + (index % 126u));
            n = 4;
        } else {
            unmappable_cp = cp;
            goto unmappable;
        }
        if (length > SIZE_MAX - n) {
            goto oom;
        }
        uint8_t *grown = (uint8_t *)realloc(out, length + n);
        if (grown == NULL) {
            goto oom;
        }
        out = grown;
        memcpy(out + length, encoded, n);
        length += n;
    }
    *bytes = out;
    *byte_count = length;
    return true;

bad:
    free(out);
    (void)snprintf(errbuf, errcap, "charset: invalid UTF-8");
    return false;
unmappable:
    free(out);
    (void)snprintf(errbuf, errcap, "charset: cannot encode U+%04X",
                   (unsigned)unmappable_cp);
    return false;
oom:
    free(out);
    (void)snprintf(errbuf, errcap, "charset: out of memory");
    return false;
}
