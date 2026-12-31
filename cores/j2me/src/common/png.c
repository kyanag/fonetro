#include "common/png.h"

#include "common/inflate.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SM_PNG_MAX_PIXELS (16u * 1024u * 1024u)
#define SM_PNG_MAX_FILTERED (64u * 1024u * 1024u)

static void png_error(char *errbuf, size_t errcap, const char *text)
{
    if (errbuf != NULL && errcap > 0) {
        (void)snprintf(errbuf, errcap, "%s", text);
    }
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint32_t read_be16(const uint8_t *p)
{
    return ((uint32_t)p[0] << 8) | (uint32_t)p[1];
}

static uint32_t adler32(const uint8_t *data, size_t size)
{
    uint32_t a = 1;
    uint32_t b = 0;
    for (size_t i = 0; i < size; i++) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

static bool inflate_zlib(const uint8_t *data, size_t size, size_t expected,
                         uint8_t **out, size_t *out_size, char *errbuf,
                         size_t errcap)
{
    if (data == NULL || size < 6 || out == NULL || out_size == NULL) {
        png_error(errbuf, errcap, "truncated zlib stream");
        return false;
    }
    uint8_t cmf = data[0];
    uint8_t flg = data[1];
    if ((cmf & 0x0Fu) != 8 || (cmf >> 4) > 7 ||
        ((((uint32_t)cmf << 8) | flg) % 31u) != 0 ||
        (flg & 0x20u) != 0) {
        png_error(errbuf, errcap, "unsupported zlib header");
        return false;
    }
    if (size < 6) {
        png_error(errbuf, errcap, "truncated zlib trailer");
        return false;
    }
    size_t raw_size = size - 6;
    uint8_t *raw = NULL;
    size_t raw_out_size = 0;
    if (!sm_inflate(data + 2, raw_size, expected, &raw, &raw_out_size,
                    errbuf, errcap)) {
        return false;
    }
    if (raw_out_size != expected) {
        free(raw);
        png_error(errbuf, errcap, "zlib size mismatch");
        return false;
    }
    uint32_t expected_adler = read_be32(data + size - 4);
    if (adler32(raw, raw_out_size) != expected_adler) {
        free(raw);
        png_error(errbuf, errcap, "zlib checksum mismatch");
        return false;
    }
    *out = raw;
    *out_size = raw_out_size;
    return true;
}

static uint32_t sample_value(const uint8_t *row, size_t bit_offset,
                             unsigned bit_depth)
{
    if (bit_depth == 8) {
        return row[bit_offset >> 3];
    }
    if (bit_depth == 16) {
        size_t index = bit_offset >> 3;
        return ((uint32_t)row[index] << 8) | row[index + 1];
    }
    size_t index = bit_offset >> 3;
    unsigned shift = 8u - bit_depth - (unsigned)(bit_offset & 7u);
    uint32_t mask = (1u << bit_depth) - 1u;
    return ((uint32_t)row[index] >> shift) & mask;
}

static uint32_t scale_sample(uint32_t value, unsigned bit_depth)
{
    if (bit_depth == 16) {
        return value >> 8;
    }
    if (bit_depth == 8) {
        return value;
    }
    uint32_t max = (1u << bit_depth) - 1u;
    return (value * 255u + max / 2u) / max;
}

static bool unfilter_rows(uint8_t *filtered, size_t row_bytes, uint32_t height,
                          size_t bpp, char *errbuf, size_t errcap)
{
    uint8_t *previous = NULL;
    for (uint32_t y = 0; y < height; y++) {
        uint8_t *row = filtered + (size_t)y * (row_bytes + 1u);
        uint8_t filter = row[0];
        uint8_t *current = row + 1;
        for (size_t i = 0; i < row_bytes; i++) {
            uint8_t left = i >= bpp ? current[i - bpp] : 0;
            uint8_t up = previous != NULL ? previous[i] : 0;
            uint8_t up_left = previous != NULL && i >= bpp
                                  ? previous[i - bpp]
                                  : 0;
            switch (filter) {
            case 0:
                break;
            case 1:
                current[i] = (uint8_t)(current[i] + left);
                break;
            case 2:
                current[i] = (uint8_t)(current[i] + up);
                break;
            case 3:
                current[i] = (uint8_t)(current[i] +
                                       (uint8_t)(((unsigned)left + up) / 2u));
                break;
            case 4: {
                int p = (int)left + (int)up - (int)up_left;
                int pa = p - (int)left;
                int pb = p - (int)up;
                int pc = p - (int)up_left;
                if (pa < 0) {
                    pa = -pa;
                }
                if (pb < 0) {
                    pb = -pb;
                }
                if (pc < 0) {
                    pc = -pc;
                }
                uint8_t predictor = pa <= pb && pa <= pc
                                        ? left
                                        : (pb <= pc ? up : up_left);
                current[i] = (uint8_t)(current[i] + predictor);
                break;
            }
            default:
                png_error(errbuf, errcap, "unsupported PNG filter");
                return false;
            }
        }
        previous = current;
    }
    return true;
}

static bool decode_pass(uint32_t *pixels, uint32_t image_width,
                       const uint8_t *filtered, size_t row_bytes,
                       uint32_t pass_width, uint32_t pass_height,
                       uint32_t x_start, uint32_t x_step, uint32_t y_start,
                       uint32_t y_step, unsigned color_type,
                       unsigned bit_depth, const uint8_t *palette,
                       size_t palette_size, const uint8_t *transparency,
                       size_t transparency_size, char *errbuf, size_t errcap)
{
    size_t palette_entries = palette != NULL ? palette_size / 3u : 0;
    for (uint32_t y = 0; y < pass_height; y++) {
        const uint8_t *row = filtered + (size_t)y * (row_bytes + 1u) + 1u;
        uint32_t dst_y = y_start + y * y_step;
        for (uint32_t x = 0; x < pass_width; x++) {
            uint32_t red = 0;
            uint32_t green = 0;
            uint32_t blue = 0;
            uint32_t alpha = 255;
            if (color_type == 0) {
                size_t bit_offset = (size_t)x * bit_depth;
                uint32_t sample = sample_value(row, bit_offset, bit_depth);
                uint32_t gray = scale_sample(sample, bit_depth);
                red = green = blue = gray;
                if (transparency != NULL && transparency_size >= 2 &&
                    sample == read_be16(transparency)) {
                    alpha = 0;
                }
            } else if (color_type == 2) {
                size_t bit_offset = (size_t)x * bit_depth * 3u;
                uint32_t r = sample_value(row, bit_offset, bit_depth);
                uint32_t g =
                    sample_value(row, bit_offset + bit_depth, bit_depth);
                uint32_t b =
                    sample_value(row, bit_offset + bit_depth * 2u, bit_depth);
                red = scale_sample(r, bit_depth);
                green = scale_sample(g, bit_depth);
                blue = scale_sample(b, bit_depth);
                if (transparency != NULL && transparency_size >= 6 &&
                    r == read_be16(transparency) &&
                    g == read_be16(transparency + 2) &&
                    b == read_be16(transparency + 4)) {
                    alpha = 0;
                }
            } else if (color_type == 3) {
                size_t bit_offset = (size_t)x * bit_depth;
                uint32_t index = sample_value(row, bit_offset, bit_depth);
                if (index >= palette_entries) {
                    png_error(errbuf, errcap, "PNG palette index");
                    return false;
                }
                red = palette[index * 3u];
                green = palette[index * 3u + 1u];
                blue = palette[index * 3u + 2u];
                if (transparency != NULL && index < transparency_size) {
                    alpha = transparency[index];
                }
            } else if (color_type == 4) {
                size_t bit_offset = (size_t)x * bit_depth * 2u;
                uint32_t gray = scale_sample(
                    sample_value(row, bit_offset, bit_depth), bit_depth);
                red = green = blue = gray;
                alpha = scale_sample(
                    sample_value(row, bit_offset + bit_depth, bit_depth),
                    bit_depth);
            } else {
                size_t bit_offset = (size_t)x * bit_depth * 4u;
                red = scale_sample(
                    sample_value(row, bit_offset, bit_depth), bit_depth);
                green = scale_sample(
                    sample_value(row, bit_offset + bit_depth, bit_depth),
                    bit_depth);
                blue = scale_sample(
                    sample_value(row, bit_offset + bit_depth * 2u, bit_depth),
                    bit_depth);
                alpha = scale_sample(
                    sample_value(row, bit_offset + bit_depth * 3u, bit_depth),
                    bit_depth);
            }
            uint32_t dst_x = x_start + x * x_step;
            pixels[(size_t)dst_y * image_width + dst_x] =
                ((alpha & 0xFFu) << 24) | ((red & 0xFFu) << 16) |
                ((green & 0xFFu) << 8) | (blue & 0xFFu);
        }
    }
    return true;
}

bool sm_png_decode(const uint8_t *data, size_t size, SmPngImage *out,
                   char *errbuf, size_t errcap)
{
    static const uint8_t signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n',
                                         0x1A, '\n'};
    if (out == NULL) {
        png_error(errbuf, errcap, "invalid PNG output");
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (data == NULL || size < 8 || memcmp(data, signature, 8) != 0) {
        png_error(errbuf, errcap, "not a PNG");
        return false;
    }

    uint32_t width = 0;
    uint32_t height = 0;
    unsigned bit_depth = 0;
    unsigned color_type = 0;
    bool interlaced = false;
    bool have_header = false;
    bool have_end = false;
    const uint8_t *palette = NULL;
    size_t palette_size = 0;
    const uint8_t *transparency = NULL;
    size_t transparency_size = 0;
    uint8_t *idat = NULL;
    size_t idat_size = 0;
    size_t idat_capacity = 0;
    size_t pos = 8;

    while (pos + 12u <= size) {
        uint32_t length = read_be32(data + pos);
        const uint8_t *type = data + pos + 4;
        if ((size_t)length > size - pos - 12u) {
            png_error(errbuf, errcap, "truncated PNG chunk");
            free(idat);
            return false;
        }
        const uint8_t *chunk = data + pos + 8;
        if (memcmp(type, "IHDR", 4) == 0) {
            if (have_header || length != 13) {
                png_error(errbuf, errcap, "invalid IHDR");
                free(idat);
                return false;
            }
            width = read_be32(chunk);
            height = read_be32(chunk + 4);
            bit_depth = chunk[8];
            color_type = chunk[9];
            unsigned compression = chunk[10];
            unsigned filter_method = chunk[11];
            unsigned interlace = chunk[12];
            if (width == 0 || height == 0 ||
                (uint64_t)width * height > SM_PNG_MAX_PIXELS) {
                png_error(errbuf, errcap, "PNG dimensions out of range");
                free(idat);
                return false;
            }
            if (compression != 0 || filter_method != 0) {
                png_error(errbuf, errcap, "unsupported PNG method");
                free(idat);
                return false;
            }
            if (interlace > 1) {
                png_error(errbuf, errcap, "unsupported PNG interlace method");
                free(idat);
                return false;
            }
            interlaced = interlace != 0;
            have_header = true;
        } else if (memcmp(type, "PLTE", 4) == 0) {
            if (length == 0 || length % 3 != 0 || length > 768) {
                png_error(errbuf, errcap, "invalid PLTE");
                free(idat);
                return false;
            }
            palette = chunk;
            palette_size = length;
        } else if (memcmp(type, "tRNS", 4) == 0) {
            transparency = chunk;
            transparency_size = length;
        } else if (memcmp(type, "IDAT", 4) == 0) {
            if (length > SIZE_MAX - idat_size) {
                png_error(errbuf, errcap, "PNG IDAT too large");
                free(idat);
                return false;
            }
            size_t needed = idat_size + length;
            if (needed > idat_capacity) {
                size_t capacity = idat_capacity == 0 ? 4096 : idat_capacity;
                while (capacity < needed) {
                    if (capacity > SIZE_MAX / 2) {
                        capacity = needed;
                        break;
                    }
                    capacity *= 2;
                }
                uint8_t *grown = (uint8_t *)realloc(idat, capacity);
                if (grown == NULL) {
                    png_error(errbuf, errcap, "out of memory");
                    free(idat);
                    return false;
                }
                idat = grown;
                idat_capacity = capacity;
            }
            memcpy(idat + idat_size, chunk, length);
            idat_size += length;
        } else if (memcmp(type, "IEND", 4) == 0) {
            have_end = true;
            pos += 12u + length;
            break;
        }
        pos += 12u + length;
    }

    if (!have_header || idat_size == 0) {
        png_error(errbuf, errcap, "missing PNG header or data");
        free(idat);
        return false;
    }
    if (!have_end) {
        /* Some encoders omit IEND only in malformed streams; reject those. */
        png_error(errbuf, errcap, "missing PNG IEND");
        free(idat);
        return false;
    }

    unsigned channels = 0;
    switch (color_type) {
    case 0:
        channels = 1;
        if (bit_depth != 1 && bit_depth != 2 && bit_depth != 4 &&
            bit_depth != 8 && bit_depth != 16) {
            goto bad_depth;
        }
        break;
    case 2:
        channels = 3;
        if (bit_depth != 8 && bit_depth != 16) {
            goto bad_depth;
        }
        break;
    case 3:
        channels = 1;
        if (bit_depth != 1 && bit_depth != 2 && bit_depth != 4 &&
            bit_depth != 8) {
            goto bad_depth;
        }
        if (palette == NULL || palette_size == 0) {
            png_error(errbuf, errcap, "palette PNG missing PLTE");
            free(idat);
            return false;
        }
        break;
    case 4:
        channels = 2;
        if (bit_depth != 8 && bit_depth != 16) {
            goto bad_depth;
        }
        break;
    case 6:
        channels = 4;
        if (bit_depth != 8 && bit_depth != 16) {
            goto bad_depth;
        }
        break;
    default:
        png_error(errbuf, errcap, "unsupported PNG color type");
        free(idat);
        return false;
    }

    {
        size_t bpp = (channels * bit_depth + 7u) / 8u;
        if (bpp == 0) {
            bpp = 1;
        }
        size_t pixel_count = (size_t)width * height;
        uint32_t *pixels =
            (uint32_t *)calloc(pixel_count, sizeof(uint32_t));
        if (pixels == NULL) {
            png_error(errbuf, errcap, "out of memory");
            free(idat);
            return false;
        }

        uint8_t *filtered = NULL;
        size_t unpacked_size = 0;
        if (!interlaced) {
            uint64_t row_bits = (uint64_t)width * channels * bit_depth;
            uint64_t row_bytes64 = (row_bits + 7u) / 8u;
            uint64_t filtered64 = (row_bytes64 + 1u) * height;
            if (row_bytes64 == 0 || row_bytes64 > SIZE_MAX ||
                filtered64 > SM_PNG_MAX_FILTERED) {
                png_error(errbuf, errcap, "PNG row size out of range");
                free(pixels);
                free(idat);
                return false;
            }
            size_t row_bytes = (size_t)row_bytes64;
            if (!inflate_zlib(idat, idat_size, (size_t)filtered64, &filtered,
                              &unpacked_size, errbuf, errcap)) {
                free(pixels);
                free(idat);
                return false;
            }
            free(idat);
            idat = NULL;
            if (!unfilter_rows(filtered, row_bytes, height, bpp, errbuf,
                               errcap) ||
                !decode_pass(pixels, width, filtered, row_bytes, width,
                             height, 0, 1, 0, 1, color_type, bit_depth,
                             palette, palette_size, transparency,
                             transparency_size, errbuf, errcap)) {
                free(filtered);
                free(pixels);
                return false;
            }
        } else {
            /* Adam7: seven reduced images, each filtered independently. */
            static const uint8_t x_start[7] = {0, 4, 0, 2, 0, 1, 0};
            static const uint8_t y_start[7] = {0, 0, 4, 0, 2, 0, 1};
            static const uint8_t x_step[7] = {8, 8, 4, 4, 2, 2, 1};
            static const uint8_t y_step[7] = {8, 8, 8, 4, 4, 2, 2};
            uint32_t pass_width[7] = {0};
            uint32_t pass_height[7] = {0};
            size_t pass_row_bytes[7] = {0};
            uint64_t filtered64 = 0;
            for (unsigned pass = 0; pass < 7; pass++) {
                pass_width[pass] =
                    width > x_start[pass]
                        ? (width - x_start[pass] + x_step[pass] - 1u) /
                              x_step[pass]
                        : 0;
                pass_height[pass] =
                    height > y_start[pass]
                        ? (height - y_start[pass] + y_step[pass] - 1u) /
                              y_step[pass]
                        : 0;
                if (pass_width[pass] == 0 || pass_height[pass] == 0) {
                    continue;
                }
                uint64_t row_bits = (uint64_t)pass_width[pass] * channels *
                                    bit_depth;
                uint64_t row_bytes64 = (row_bits + 7u) / 8u;
                if (row_bytes64 > SIZE_MAX) {
                    png_error(errbuf, errcap, "PNG row size out of range");
                    free(pixels);
                    free(idat);
                    return false;
                }
                pass_row_bytes[pass] = (size_t)row_bytes64;
                filtered64 += ((uint64_t)pass_row_bytes[pass] + 1u) *
                              pass_height[pass];
            }
            if (filtered64 == 0 || filtered64 > SM_PNG_MAX_FILTERED ||
                filtered64 > SIZE_MAX) {
                png_error(errbuf, errcap, "PNG row size out of range");
                free(pixels);
                free(idat);
                return false;
            }
            if (!inflate_zlib(idat, idat_size, (size_t)filtered64, &filtered,
                              &unpacked_size, errbuf, errcap)) {
                free(pixels);
                free(idat);
                return false;
            }
            free(idat);
            idat = NULL;
            size_t offset = 0;
            for (unsigned pass = 0; pass < 7; pass++) {
                if (pass_width[pass] == 0 || pass_height[pass] == 0) {
                    continue;
                }
                if (!unfilter_rows(filtered + offset, pass_row_bytes[pass],
                                   pass_height[pass], bpp, errbuf, errcap) ||
                    !decode_pass(pixels, width, filtered + offset,
                                 pass_row_bytes[pass], pass_width[pass],
                                 pass_height[pass], x_start[pass],
                                 x_step[pass], y_start[pass], y_step[pass],
                                 color_type, bit_depth, palette, palette_size,
                                 transparency, transparency_size, errbuf,
                                 errcap)) {
                    free(filtered);
                    free(pixels);
                    return false;
                }
                offset += (pass_row_bytes[pass] + 1u) * pass_height[pass];
            }
        }
        free(filtered);
        out->width = width;
        out->height = height;
        out->pixels = pixels;
        return true;
    }

bad_depth:
    png_error(errbuf, errcap, "unsupported PNG bit depth");
    free(idat);
    return false;
}

void sm_png_free(SmPngImage *image)
{
    if (image != NULL) {
        free(image->pixels);
        image->pixels = NULL;
        image->width = 0;
        image->height = 0;
    }
}
