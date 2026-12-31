#ifndef J2ME_COMMON_GIF_H
#define J2ME_COMMON_GIF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Decoded first GIF frame in non-premultiplied 0xAARRGGBB form. */
typedef struct SmGifImage {
    uint32_t width;
    uint32_t height;
    uint32_t *pixels;
} SmGifImage;

/* Decode the first frame of a GIF87a/GIF89a image.  Transparent pixels are
 * returned with alpha 0.  Returns false with an ASCII error on malformed or
 * unsupported input. */
bool sm_gif_decode(const uint8_t *data, size_t size, SmGifImage *out,
                   char *errbuf, size_t errcap);

void sm_gif_free(SmGifImage *image);

#endif
