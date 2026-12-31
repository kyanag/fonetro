#include "common/png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct PngBuffer {
    uint8_t *data;
    size_t size;
    size_t capacity;
} PngBuffer;

static void png_write_error(char *errbuf, size_t errcap, const char *text)
{
    if (errbuf != NULL && errcap > 0) {
        (void)snprintf(errbuf, errcap, "%s", text);
    }
}

static bool buffer_reserve(PngBuffer *buffer, size_t extra)
{
    if (buffer == NULL || extra > SIZE_MAX - buffer->size) {
        return false;
    }
    size_t needed = buffer->size + extra;
    if (needed <= buffer->capacity) {
        return true;
    }
    size_t capacity = buffer->capacity == 0 ? 65536u : buffer->capacity;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2u) {
            capacity = needed;
            break;
        }
        capacity *= 2u;
    }
    uint8_t *data = (uint8_t *)realloc(buffer->data, capacity);
    if (data == NULL) {
        return false;
    }
    buffer->data = data;
    buffer->capacity = capacity;
    return true;
}

static bool buffer_append(PngBuffer *buffer, const void *data, size_t size)
{
    if (size == 0) {
        return true;
    }
    if (!buffer_reserve(buffer, size)) {
        return false;
    }
    memcpy(buffer->data + buffer->size, data, size);
    buffer->size += size;
    return true;
}

static bool buffer_be32(PngBuffer *buffer, uint32_t value)
{
    uint8_t bytes[4] = {
        (uint8_t)(value >> 24), (uint8_t)(value >> 16),
        (uint8_t)(value >> 8), (uint8_t)value,
    };
    return buffer_append(buffer, bytes, sizeof(bytes));
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return crc;
}

static uint32_t adler32_bytes(const uint8_t *data, size_t size)
{
    uint32_t a = 1;
    uint32_t b = 0;
    for (size_t i = 0; i < size; i++) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

static bool append_chunk(PngBuffer *out, const char type[4],
                         const uint8_t *data, size_t size)
{
    if (size > UINT32_MAX) {
        return false;
    }
    if (!buffer_be32(out, (uint32_t)size) ||
        !buffer_append(out, type, 4) ||
        !buffer_append(out, data, size)) {
        return false;
    }
    uint32_t crc = 0xFFFFFFFFu;
    crc = crc32_update(crc, (const uint8_t *)type, 4);
    crc = crc32_update(crc, data, size);
    return buffer_be32(out, crc ^ 0xFFFFFFFFu);
}

static bool build_zlib(const uint8_t *raw, size_t raw_size, PngBuffer *out)
{
    static const uint8_t zlib_header[2] = {0x78, 0x01};
    if (!buffer_append(out, zlib_header, sizeof(zlib_header))) {
        return false;
    }
    size_t offset = 0;
    do {
        size_t chunk = raw_size - offset;
        if (chunk > 65535u) {
            chunk = 65535u;
        }
        bool final = offset + chunk == raw_size;
        uint16_t length = (uint16_t)chunk;
        uint16_t inverse = (uint16_t)~length;
        uint8_t header[5] = {
            (uint8_t)(final ? 1 : 0), (uint8_t)length, (uint8_t)(length >> 8),
            (uint8_t)inverse, (uint8_t)(inverse >> 8),
        };
        if (!buffer_append(out, header, sizeof(header)) ||
            !buffer_append(out, raw + offset, chunk)) {
            return false;
        }
        offset += chunk;
    } while (offset < raw_size);
    return buffer_be32(out, adler32_bytes(raw, raw_size));
}

uint8_t *sm_png_encode_argb(const uint32_t *pixels, uint32_t width,
                            uint32_t height, size_t *out_size,
                            char *errbuf, size_t errcap)
{
    if (out_size != NULL) {
        *out_size = 0;
    }
    if (pixels == NULL || width == 0 || height == 0 || out_size == NULL) {
        png_write_error(errbuf, errcap, "invalid PNG encode arguments");
        return NULL;
    }
    uint64_t row64 = 1u + (uint64_t)width * 4u;
    if (row64 > SIZE_MAX) {
        png_write_error(errbuf, errcap, "PNG width overflow");
        return NULL;
    }
    size_t row_size = (size_t)row64;
    if (height > SIZE_MAX / row_size) {
        png_write_error(errbuf, errcap, "PNG height overflow");
        return NULL;
    }
    size_t raw_size = row_size * (size_t)height;
    uint8_t *raw = (uint8_t *)malloc(raw_size);
    if (raw == NULL) {
        png_write_error(errbuf, errcap, "PNG encode allocation");
        return NULL;
    }
    for (uint32_t y = 0; y < height; y++) {
        uint8_t *row = raw + (size_t)y * row_size;
        row[0] = 0; /* filter: none */
        for (uint32_t x = 0; x < width; x++) {
            uint32_t value = pixels[(size_t)y * width + x];
            uint8_t *pixel = row + 1u + (size_t)x * 4u;
            pixel[0] = (uint8_t)(value >> 16);
            pixel[1] = (uint8_t)(value >> 8);
            pixel[2] = (uint8_t)value;
            pixel[3] = (uint8_t)(value >> 24);
        }
    }

    PngBuffer zlib;
    memset(&zlib, 0, sizeof(zlib));
    if (!build_zlib(raw, raw_size, &zlib)) {
        free(raw);
        free(zlib.data);
        png_write_error(errbuf, errcap, "PNG zlib allocation");
        return NULL;
    }
    free(raw);

    PngBuffer out;
    memset(&out, 0, sizeof(out));
    static const uint8_t signature[8] = {0x89, 'P', 'N', 'G',
                                         0x0D, 0x0A, 0x1A, 0x0A};
    uint8_t ihdr[13];
    ihdr[0] = (uint8_t)(width >> 24);
    ihdr[1] = (uint8_t)(width >> 16);
    ihdr[2] = (uint8_t)(width >> 8);
    ihdr[3] = (uint8_t)width;
    ihdr[4] = (uint8_t)(height >> 24);
    ihdr[5] = (uint8_t)(height >> 16);
    ihdr[6] = (uint8_t)(height >> 8);
    ihdr[7] = (uint8_t)height;
    ihdr[8] = 8;  /* bit depth */
    ihdr[9] = 6;  /* RGBA */
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    bool ok = buffer_append(&out, signature, sizeof(signature)) &&
              append_chunk(&out, "IHDR", ihdr, sizeof(ihdr)) &&
              append_chunk(&out, "IDAT", zlib.data, zlib.size) &&
              append_chunk(&out, "IEND", NULL, 0);
    free(zlib.data);
    if (!ok) {
        free(out.data);
        png_write_error(errbuf, errcap, "PNG encode allocation");
        return NULL;
    }
    *out_size = out.size;
    return out.data;
}
