#ifndef J2ME_COMMON_INFLATE_H
#define J2ME_COMMON_INFLATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Raw DEFLATE (no zlib/gzip wrapper).  expected_size is the uncompressed
 * size from the ZIP central directory, or 0 when unknown. */
bool sm_inflate(const uint8_t *input, size_t input_size, size_t expected_size,
                uint8_t **out, size_t *out_size, char *errbuf, size_t errcap);

#endif
