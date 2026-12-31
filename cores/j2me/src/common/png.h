#ifndef J2ME_COMMON_PNG_H
#define J2ME_COMMON_PNG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Decoded image in non-premultiplied 0xAARRGGBB form. */
typedef struct SmPngImage {
    uint32_t width;
    uint32_t height;
    uint32_t *pixels;
} SmPngImage;

/* Decode one non-interlaced PNG.  Returns false with an ASCII error on
 * malformed input or unsupported PNG features. */
bool sm_png_decode(const uint8_t *data, size_t size, SmPngImage *out,
                   char *errbuf, size_t errcap);

void sm_png_free(SmPngImage *image);

/* Encode 0xAARRGGBB pixels as an 8-bit RGBA PNG.  The returned buffer is
 * malloc'ed and owned by the caller; free() it when done. */
uint8_t *sm_png_encode_argb(const uint32_t *pixels, uint32_t width,
                            uint32_t height, size_t *out_size,
                            char *errbuf, size_t errcap);

#endif
