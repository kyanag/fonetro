#ifndef J2ME_COMMON_JPEG_H
#define J2ME_COMMON_JPEG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Decoded JPEG in non-premultiplied 0xAARRGGBB form. */
typedef struct SmJpegImage {
    uint32_t width;
    uint32_t height;
    uint32_t *pixels;
} SmJpegImage;

/* Decode one baseline (sequential Huffman) JPEG.  Returns false with an ASCII
 * error on malformed input or unsupported JPEG features. */
bool sm_jpeg_decode(const uint8_t *data, size_t size, SmJpegImage *out,
                    char *errbuf, size_t errcap);

void sm_jpeg_free(SmJpegImage *image);

#endif
