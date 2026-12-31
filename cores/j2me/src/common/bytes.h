#ifndef J2ME_COMMON_BYTES_H
#define J2ME_COMMON_BYTES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Bounds-checked big-endian reader.  Every read function returns false on
 * truncation and leaves the reader in an error state; callers can check once
 * at the end instead of after every field. */
typedef struct SmReader {
    const uint8_t *data;
    size_t size;
    size_t pos;
    bool error;
} SmReader;

void sm_reader_init(SmReader *r, const void *data, size_t size);
bool sm_reader_has(const SmReader *r, size_t n);
bool sm_reader_skip(SmReader *r, size_t n);
bool sm_reader_u1(SmReader *r, uint8_t *out);
bool sm_reader_u2(SmReader *r, uint16_t *out);
bool sm_reader_u4(SmReader *r, uint32_t *out);
const uint8_t *sm_reader_take(SmReader *r, size_t n);

#endif
