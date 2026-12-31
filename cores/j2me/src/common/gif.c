#include "common/gif.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct GifReader {
    const uint8_t *data;
    size_t size;
    size_t pos;
    size_t block_pos;
    int block_left;
    bool eof;
} GifReader;

static bool gif_fail(char *errbuf, size_t errcap, const char *message)
{
    (void)snprintf(errbuf, errcap, "%s", message);
    return false;
}

static int gif_reader_byte(GifReader *reader)
{
    if (reader->block_left == 0) {
        if (reader->eof || reader->pos >= reader->size) {
            reader->eof = true;
            return -1;
        }
        int length = reader->data[reader->pos++];
        if (length == 0) {
            reader->eof = true;
            return -1;
        }
        if (reader->pos + (size_t)length > reader->size) {
            reader->eof = true;
            return -1;
        }
        reader->block_pos = reader->pos;
        reader->block_left = length;
        reader->pos += (size_t)length;
    }
    reader->block_left--;
    return reader->data[reader->block_pos++];
}

static bool skip_subblocks(const uint8_t *data, size_t size, size_t *pos)
{
    while (*pos < size) {
        int length = data[(*pos)++];
        if (length == 0) {
            return true;
        }
        if (*pos + (size_t)length > size) {
            return false;
        }
        *pos += (size_t)length;
    }
    return false;
}

static bool read_palette(const uint8_t *data, size_t size, size_t *pos,
                         int count, uint32_t *palette)
{
    if (count <= 0 || count > 256 || *pos + (size_t)count * 3 > size) {
        return false;
    }
    for (int i = 0; i < count; i++) {
        uint32_t r = data[*pos];
        uint32_t g = data[*pos + 1];
        uint32_t b = data[*pos + 2];
        palette[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
        *pos += 3;
    }
    return true;
}

static int decode_code(const uint16_t *prefix, const uint8_t *suffix,
                       int code, uint8_t *stack)
{
    int sp = 0;
    while (code >= 256) {
        if (code >= 4096 || sp >= 4096) {
            return -1;
        }
        stack[sp++] = suffix[code];
        code = prefix[code];
    }
    if (sp >= 4096) {
        return -1;
    }
    stack[sp++] = (uint8_t)code;
    return sp;
}

static bool lzw_decode(const uint8_t *data, size_t size, size_t *pos,
                       int min_code_size, uint8_t *indices, size_t count,
                       char *errbuf, size_t errcap)
{
    if (min_code_size < 2 || min_code_size > 8) {
        return gif_fail(errbuf, errcap, "GIF bad LZW code size");
    }
    uint16_t prefix[4096];
    uint8_t suffix[4096];
    uint8_t stack[4096];
    for (int i = 0; i < 256; i++) {
        prefix[i] = 0;
        suffix[i] = (uint8_t)i;
    }
    int clear = 1 << min_code_size;
    int end = clear + 1;
    int next = end + 1;
    int code_size = min_code_size + 1;
    int old = -1;
    size_t written = 0;
    GifReader reader;
    memset(&reader, 0, sizeof(reader));
    reader.data = data;
    reader.size = size;
    reader.pos = *pos;
    uint32_t bit_buffer = 0;
    int bit_count = 0;
    bool done = false;
    while (!done) {
        while (bit_count < code_size) {
            int byte = gif_reader_byte(&reader);
            if (byte < 0) {
                done = true;
                break;
            }
            bit_buffer |= (uint32_t)byte << bit_count;
            bit_count += 8;
        }
        if (done) {
            break;
        }
        int code = (int)(bit_buffer & ((1u << code_size) - 1u));
        bit_buffer >>= code_size;
        bit_count -= code_size;
        if (code == clear) {
            next = end + 1;
            code_size = min_code_size + 1;
            old = -1;
            continue;
        }
        if (code == end) {
            break;
        }
        if (old < 0) {
            if (code < clear) {
                if (written < count) {
                    indices[written++] = (uint8_t)code;
                }
                old = code;
            }
            continue;
        }
        int first;
        if (code < next) {
            int sp = decode_code(prefix, suffix, code, stack);
            if (sp < 0) {
                return gif_fail(errbuf, errcap, "GIF bad LZW code");
            }
            first = stack[sp - 1];
            for (int i = sp - 1; i >= 0; i--) {
                if (written < count) {
                    indices[written++] = stack[i];
                }
            }
        } else if (code == next) {
            int sp = decode_code(prefix, suffix, old, stack);
            if (sp < 0) {
                return gif_fail(errbuf, errcap, "GIF bad LZW code");
            }
            first = stack[sp - 1];
            for (int i = sp - 1; i >= 0; i--) {
                if (written < count) {
                    indices[written++] = stack[i];
                }
            }
            if (written < count) {
                indices[written++] = (uint8_t)first;
            }
        } else {
            return gif_fail(errbuf, errcap, "GIF invalid LZW code");
        }
        if (next < 4096) {
            prefix[next] = (uint16_t)old;
            suffix[next] = (uint8_t)first;
            next++;
            if (next == (1 << code_size) && code_size < 12) {
                code_size++;
            }
        }
        old = code;
    }
    *pos = reader.pos;
    while (written < count) {
        indices[written++] = 0;
    }
    return true;
}

bool sm_gif_decode(const uint8_t *data, size_t size, SmGifImage *out,
                   char *errbuf, size_t errcap)
{
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (data == NULL || size < 13 ||
        (memcmp(data, "GIF87a", 6) != 0 && memcmp(data, "GIF89a", 6) != 0)) {
        return gif_fail(errbuf, errcap, "not a GIF");
    }
    int screen_width = data[6] | ((int)data[7] << 8);
    int screen_height = data[8] | ((int)data[9] << 8);
    uint8_t screen_packed = data[10];
    uint8_t background = data[11];
    size_t pos = 13;
    uint32_t global_palette[256];
    memset(global_palette, 0, sizeof(global_palette));
    int global_colors = 0;
    if ((screen_packed & 0x80) != 0) {
        global_colors = 2 << (screen_packed & 0x07);
        if (!read_palette(data, size, &pos, global_colors, global_palette)) {
            return gif_fail(errbuf, errcap, "GIF truncated global palette");
        }
    }
    if (screen_width <= 0 || screen_height <= 0 ||
        (uint64_t)(uint32_t)screen_width * (uint32_t)screen_height >
            (uint64_t)SIZE_MAX / sizeof(uint32_t)) {
        return gif_fail(errbuf, errcap, "GIF dimensions");
    }
    size_t screen_count =
        (size_t)(uint32_t)screen_width * (uint32_t)screen_height;
    uint32_t *pixels =
        (uint32_t *)malloc(screen_count * sizeof(uint32_t));
    if (pixels == NULL) {
        return gif_fail(errbuf, errcap, "GIF out of memory");
    }
    int transparent = -1;
    bool saw_frame = false;
    while (pos < size) {
        uint8_t block = data[pos++];
        if (block == 0x3B) {
            break;
        }
        if (block == 0x21) {
            if (pos >= size) {
                free(pixels);
                return gif_fail(errbuf, errcap, "GIF truncated extension");
            }
            uint8_t label = data[pos++];
            if (label == 0xF9) {
                if (pos + 5 > size || data[pos] < 4) {
                    free(pixels);
                    return gif_fail(errbuf, errcap, "GIF bad control block");
                }
                uint8_t packed = data[pos + 1];
                transparent = (packed & 1) != 0 ? data[pos + 4] : -1;
                pos += 5;
                if (pos >= size || data[pos] != 0) {
                    free(pixels);
                    return gif_fail(errbuf, errcap, "GIF bad control block");
                }
                pos++;
            } else if (!skip_subblocks(data, size, &pos)) {
                free(pixels);
                return gif_fail(errbuf, errcap, "GIF truncated extension");
            }
            continue;
        }
        if (block != 0x2C) {
            free(pixels);
            return gif_fail(errbuf, errcap, "GIF unknown block");
        }
        if (pos + 9 > size) {
            free(pixels);
            return gif_fail(errbuf, errcap, "GIF truncated image");
        }
        int left = data[pos] | ((int)data[pos + 1] << 8);
        int top = data[pos + 2] | ((int)data[pos + 3] << 8);
        int width = data[pos + 4] | ((int)data[pos + 5] << 8);
        int height = data[pos + 6] | ((int)data[pos + 7] << 8);
        uint8_t packed = data[pos + 8];
        pos += 9;
        if (width <= 0 || height <= 0 ||
            (uint64_t)(uint32_t)width * (uint32_t)height >
                (uint64_t)SIZE_MAX / sizeof(uint8_t)) {
            free(pixels);
            return gif_fail(errbuf, errcap, "GIF frame dimensions");
        }
        uint32_t local_palette[256];
        memset(local_palette, 0, sizeof(local_palette));
        int local_colors = 0;
        bool has_local = (packed & 0x80) != 0;
        if (has_local) {
            local_colors = 2 << (packed & 0x07);
            if (!read_palette(data, size, &pos, local_colors, local_palette)) {
                free(pixels);
                return gif_fail(errbuf, errcap, "GIF truncated local palette");
            }
        }
        int colors = has_local ? local_colors : global_colors;
        const uint32_t *palette = has_local ? local_palette : global_palette;
        if (colors == 0) {
            free(pixels);
            return gif_fail(errbuf, errcap, "GIF missing color table");
        }
        if (transparent < 0 && background < colors) {
            uint32_t fill = palette[background];
            for (size_t i = 0; i < screen_count; i++) {
                pixels[i] = fill;
            }
        } else {
            memset(pixels, 0, screen_count * sizeof(uint32_t));
        }
        if (pos >= size) {
            free(pixels);
            return gif_fail(errbuf, errcap, "GIF missing LZW data");
        }
        int min_code_size = data[pos++];
        size_t frame_count = (size_t)(uint32_t)width * (uint32_t)height;
        uint8_t *indices = (uint8_t *)malloc(frame_count);
        if (indices == NULL) {
            free(pixels);
            return gif_fail(errbuf, errcap, "GIF out of memory");
        }
        if (!lzw_decode(data, size, &pos, min_code_size, indices, frame_count,
                        errbuf, errcap)) {
            free(indices);
            free(pixels);
            return false;
        }
        bool interlaced = (packed & 0x40) != 0;
        int src_row = 0;
        int starts[4] = {0, 4, 2, 1};
        int steps[4] = {8, 8, 4, 2};
        for (int pass = 0; pass < (interlaced ? 4 : 1); pass++) {
            int start = interlaced ? starts[pass] : 0;
            int step = interlaced ? steps[pass] : 1;
            for (int y = start; y < height; y += step) {
                if (src_row >= height) {
                    break;
                }
                for (int x = 0; x < width; x++) {
                    int dst_x = left + x;
                    int dst_y = top + y;
                    if (dst_x < 0 || dst_y < 0 || dst_x >= screen_width ||
                        dst_y >= screen_height) {
                        continue;
                    }
                    int index = indices[(size_t)src_row * (size_t)width +
                                        (size_t)x];
                    if (index >= colors || index == transparent) {
                        continue;
                    }
                    pixels[(size_t)dst_y * (size_t)screen_width +
                           (size_t)dst_x] = palette[index];
                }
                src_row++;
            }
        }
        free(indices);
        saw_frame = true;
        break;
    }
    if (!saw_frame) {
        free(pixels);
        return gif_fail(errbuf, errcap, "GIF has no image frame");
    }
    out->width = (uint32_t)screen_width;
    out->height = (uint32_t)screen_height;
    out->pixels = pixels;
    return true;
}

void sm_gif_free(SmGifImage *image)
{
    if (image == NULL) {
        return;
    }
    free(image->pixels);
    image->pixels = NULL;
    image->width = 0;
    image->height = 0;
}
