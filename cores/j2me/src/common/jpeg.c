#include "common/jpeg.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JPEG_MAX_COMPONENTS 4
#define JPEG_MAX_HUFF_TABLES 4
#define JPEG_PI 3.14159265358979323846

/* Zig-zag position -> natural row-major position. */
static const uint8_t kJpegZigzag[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

typedef struct JpegQuant {
    uint16_t q[64];
    bool present;
} JpegQuant;

typedef struct JpegHuff {
    uint8_t bits[17];
    uint8_t values[256];
    int first[17];
    int index[17];
    int count;
    bool present;
} JpegHuff;

typedef struct JpegComponent {
    uint8_t id;
    uint8_t h;
    uint8_t v;
    uint8_t tq;
    uint8_t td;
    uint8_t ta;
    int32_t dc_pred;
    uint8_t *plane;
    uint32_t stride;
    uint32_t plane_w;
    uint32_t plane_h;
} JpegComponent;

typedef struct JpegDecoder {
    const uint8_t *data;
    size_t size;
    size_t pos;
    int width;
    int height;
    int ncomp;
    int max_h;
    int max_v;
    int mcu_cols;
    int mcu_rows;
    int restart_interval;
    JpegComponent comps[JPEG_MAX_COMPONENTS];
    JpegQuant quant[4];
    JpegHuff huff[2][JPEG_MAX_HUFF_TABLES];
} JpegDecoder;

typedef struct JpegBits {
    JpegDecoder *decoder;
    size_t pos;
    uint32_t buffer;
    int bits;
    bool hit_marker;
} JpegBits;

static bool jpeg_fail(char *errbuf, size_t errcap, const char *message)
{
    (void)snprintf(errbuf, errcap, "%s", message);
    return false;
}

static bool read_u8(JpegDecoder *decoder, uint8_t *out)
{
    if (decoder->pos >= decoder->size) {
        return false;
    }
    *out = decoder->data[decoder->pos++];
    return true;
}

static bool read_u16(JpegDecoder *decoder, uint16_t *out)
{
    if (decoder->pos + 2 > decoder->size) {
        return false;
    }
    *out = (uint16_t)(((uint16_t)decoder->data[decoder->pos] << 8) |
                      decoder->data[decoder->pos + 1]);
    decoder->pos += 2;
    return true;
}

static int next_marker(JpegDecoder *decoder)
{
    while (decoder->pos < decoder->size) {
        while (decoder->pos < decoder->size &&
               decoder->data[decoder->pos] != 0xFF) {
            decoder->pos++;
        }
        while (decoder->pos < decoder->size &&
               decoder->data[decoder->pos] == 0xFF) {
            decoder->pos++;
        }
        if (decoder->pos >= decoder->size) {
            return -1;
        }
        int marker = decoder->data[decoder->pos++];
        if (marker == 0x00) {
            continue;
        }
        return marker;
    }
    return -1;
}

static bool parse_dqt(JpegDecoder *decoder, size_t end, char *errbuf,
                      size_t errcap)
{
    while (decoder->pos + 1 <= end) {
        uint8_t pq_tq = decoder->data[decoder->pos++];
        int precision = pq_tq >> 4;
        int table = pq_tq & 0x0F;
        if (precision > 1 || table >= 4) {
            return jpeg_fail(errbuf, errcap, "JPEG bad quantization table");
        }
        int bytes = precision == 0 ? 1 : 2;
        if (decoder->pos + (size_t)64 * (size_t)bytes > end) {
            return jpeg_fail(errbuf, errcap, "JPEG truncated DQT");
        }
        for (int i = 0; i < 64; i++) {
            int value;
            if (precision == 0) {
                value = decoder->data[decoder->pos++];
            } else {
                value = ((int)decoder->data[decoder->pos] << 8) |
                        decoder->data[decoder->pos + 1];
                decoder->pos += 2;
            }
            decoder->quant[table].q[kJpegZigzag[i]] = (uint16_t)value;
        }
        decoder->quant[table].present = true;
    }
    return true;
}

static bool build_huff(JpegHuff *huff, const uint8_t *counts,
                       const uint8_t *values, int value_count,
                       char *errbuf, size_t errcap)
{
    memset(huff, 0, sizeof(*huff));
    int total = 0;
    for (int i = 0; i < 16; i++) {
        huff->bits[i + 1] = counts[i];
        total += counts[i];
        if (total > 256) {
            return jpeg_fail(errbuf, errcap, "JPEG too many Huffman symbols");
        }
    }
    if (total != value_count) {
        return jpeg_fail(errbuf, errcap, "JPEG bad Huffman table");
    }
    memcpy(huff->values, values, (size_t)total);
    huff->count = total;
    int code = 0;
    int index = 0;
    for (int length = 1; length <= 16; length++) {
        huff->first[length] = code;
        huff->index[length] = index;
        code = (code + huff->bits[length]) << 1;
        index += huff->bits[length];
    }
    huff->present = true;
    return true;
}

static bool parse_dht(JpegDecoder *decoder, size_t end, char *errbuf,
                      size_t errcap)
{
    while (decoder->pos + 17 <= end) {
        uint8_t tc_th = decoder->data[decoder->pos++];
        int table_class = tc_th >> 4;
        int table = tc_th & 0x0F;
        if (table_class > 1 || table >= JPEG_MAX_HUFF_TABLES) {
            return jpeg_fail(errbuf, errcap, "JPEG bad Huffman selector");
        }
        uint8_t counts[16];
        memcpy(counts, decoder->data + decoder->pos, 16);
        decoder->pos += 16;
        int total = 0;
        for (int i = 0; i < 16; i++) {
            total += counts[i];
        }
        if (total > 256 || decoder->pos + (size_t)total > end) {
            return jpeg_fail(errbuf, errcap, "JPEG truncated DHT");
        }
        if (!build_huff(&decoder->huff[table_class][table], counts,
                        decoder->data + decoder->pos, total, errbuf, errcap)) {
            return false;
        }
        decoder->pos += (size_t)total;
    }
    return true;
}

static JpegComponent *find_component(JpegDecoder *decoder, uint8_t id)
{
    for (int i = 0; i < decoder->ncomp; i++) {
        if (decoder->comps[i].id == id) {
            return &decoder->comps[i];
        }
    }
    return NULL;
}

static bool allocate_planes(JpegDecoder *decoder, char *errbuf, size_t errcap)
{
    for (int i = 0; i < decoder->ncomp; i++) {
        JpegComponent *component = &decoder->comps[i];
        if (component->plane != NULL) {
            continue;
        }
        int blocks_x = (decoder->width * component->h +
                        (8 * decoder->max_h) - 1) /
                       (8 * decoder->max_h);
        int blocks_y = (decoder->height * component->v +
                        (8 * decoder->max_v) - 1) /
                       (8 * decoder->max_v);
        int interleaved_blocks_x = decoder->mcu_cols * component->h;
        int interleaved_blocks_y = decoder->mcu_rows * component->v;
        if (interleaved_blocks_x > blocks_x) {
            blocks_x = interleaved_blocks_x;
        }
        if (interleaved_blocks_y > blocks_y) {
            blocks_y = interleaved_blocks_y;
        }
        uint32_t width = (uint32_t)blocks_x * 8u;
        uint32_t height = (uint32_t)blocks_y * 8u;
        if (width == 0 || height == 0 ||
            (uint64_t)width * height > SIZE_MAX) {
            return jpeg_fail(errbuf, errcap, "JPEG component dimensions");
        }
        component->plane = (uint8_t *)calloc((size_t)width * height, 1);
        if (component->plane == NULL) {
            return jpeg_fail(errbuf, errcap, "JPEG out of memory");
        }
        component->stride = width;
        component->plane_w = width;
        component->plane_h = height;
    }
    return true;
}

static bool parse_sof(JpegDecoder *decoder, size_t end, char *errbuf,
                      size_t errcap)
{
    if (decoder->pos + 6 > end) {
        return jpeg_fail(errbuf, errcap, "JPEG truncated SOF");
    }
    int precision = decoder->data[decoder->pos++];
    uint16_t height;
    uint16_t width;
    if (!read_u16(decoder, &height) || !read_u16(decoder, &width)) {
        return jpeg_fail(errbuf, errcap, "JPEG truncated SOF");
    }
    uint8_t ncomp;
    if (!read_u8(decoder, &ncomp)) {
        return jpeg_fail(errbuf, errcap, "JPEG truncated SOF");
    }
    if (precision != 8 || width == 0 || height == 0 || ncomp < 1 ||
        ncomp > JPEG_MAX_COMPONENTS) {
        return jpeg_fail(errbuf, errcap, "JPEG unsupported SOF");
    }
    if (decoder->pos + (size_t)ncomp * 3 > end) {
        return jpeg_fail(errbuf, errcap, "JPEG truncated component table");
    }
    decoder->width = width;
    decoder->height = height;
    decoder->ncomp = ncomp;
    decoder->max_h = 1;
    decoder->max_v = 1;
    memset(decoder->comps, 0, sizeof(decoder->comps));
    for (int i = 0; i < ncomp; i++) {
        uint8_t id = decoder->data[decoder->pos++];
        uint8_t sampling = decoder->data[decoder->pos++];
        uint8_t table = decoder->data[decoder->pos++];
        int h = sampling >> 4;
        int v = sampling & 0x0F;
        if (h < 1 || h > 4 || v < 1 || v > 4 || table >= 4) {
            return jpeg_fail(errbuf, errcap, "JPEG bad sampling factor");
        }
        for (int j = 0; j < i; j++) {
            if (decoder->comps[j].id == id) {
                return jpeg_fail(errbuf, errcap, "JPEG duplicate component");
            }
        }
        decoder->comps[i].id = id;
        decoder->comps[i].h = (uint8_t)h;
        decoder->comps[i].v = (uint8_t)v;
        decoder->comps[i].tq = table;
        if (h > decoder->max_h) {
            decoder->max_h = h;
        }
        if (v > decoder->max_v) {
            decoder->max_v = v;
        }
    }
    decoder->mcu_cols =
        (decoder->width + 8 * decoder->max_h - 1) / (8 * decoder->max_h);
    decoder->mcu_rows =
        (decoder->height + 8 * decoder->max_v - 1) / (8 * decoder->max_v);
    return true;
}

static int receive_bits(JpegBits *bits, int count)
{
    int value = 0;
    for (int i = 0; i < count; i++) {
        if (bits->bits == 0) {
            if (bits->pos < bits->decoder->size) {
                uint8_t byte = bits->decoder->data[bits->pos++];
                if (byte == 0xFF) {
                    if (bits->pos < bits->decoder->size &&
                        bits->decoder->data[bits->pos] == 0x00) {
                        bits->pos++;
                    } else {
                        bits->hit_marker = true;
                        byte = 0;
                    }
                }
                bits->buffer = byte;
            } else {
                bits->buffer = 0;
            }
            bits->bits = 8;
        }
        bits->bits--;
        value = (value << 1) | ((bits->buffer >> bits->bits) & 1u);
    }
    return value;
}

static int extend_value(int value, int count)
{
    if (count == 0) {
        return 0;
    }
    int threshold = 1 << (count - 1);
    if (value < threshold) {
        value -= (1 << count) - 1;
    }
    return value;
}

static int huff_decode(JpegBits *bits, const JpegHuff *huff)
{
    int code = 0;
    for (int length = 1; length <= 16; length++) {
        code = (code << 1) | receive_bits(bits, 1);
        int count = huff->bits[length];
        if (count > 0 && code >= huff->first[length] &&
            code < huff->first[length] + count) {
            return huff->values[huff->index[length] +
                                code - huff->first[length]];
        }
    }
    return -1;
}

static void idct_block(const int32_t *coefficients, uint8_t *plane,
                       uint32_t stride, uint32_t x0, uint32_t y0,
                       uint32_t plane_w, uint32_t plane_h)
{
    static bool initialized = false;
    static double cosine[8][8];
    if (!initialized) {
        for (int x = 0; x < 8; x++) {
            for (int u = 0; u < 8; u++) {
                double scale = u == 0 ? 1.0 / sqrt(2.0) : 1.0;
                cosine[x][u] =
                    scale *
                    cos(((2.0 * (double)x + 1.0) * (double)u * JPEG_PI) /
                        16.0);
            }
        }
        initialized = true;
    }
    for (int y = 0; y < 8; y++) {
        if (y0 + (uint32_t)y >= plane_h) {
            break;
        }
        for (int x = 0; x < 8; x++) {
            if (x0 + (uint32_t)x >= plane_w) {
                break;
            }
            double sum = 0.0;
            for (int v = 0; v < 8; v++) {
                for (int u = 0; u < 8; u++) {
                    sum += cosine[x][u] * cosine[y][v] *
                           (double)coefficients[v * 8 + u];
                }
            }
            int value = (int)lrint(sum * 0.25) + 128;
            if (value < 0) {
                value = 0;
            } else if (value > 255) {
                value = 255;
            }
            plane[(y0 + (uint32_t)y) * stride + x0 + (uint32_t)x] =
                (uint8_t)value;
        }
    }
}

static bool decode_block(JpegBits *bits, JpegComponent *component, int dc_table,
                         int ac_table, uint32_t x0, uint32_t y0, char *errbuf,
                         size_t errcap)
{
    const JpegHuff *dc = &bits->decoder->huff[0][dc_table];
    const JpegHuff *ac = &bits->decoder->huff[1][ac_table];
    if (!dc->present || !ac->present) {
        return jpeg_fail(errbuf, errcap, "JPEG missing Huffman table");
    }
    if (!bits->decoder->quant[component->tq].present) {
        return jpeg_fail(errbuf, errcap, "JPEG missing quantization table");
    }
    int32_t coefficients[64];
    memset(coefficients, 0, sizeof(coefficients));
    int dc_bits = huff_decode(bits, dc);
    if (dc_bits < 0 || dc_bits > 15) {
        return jpeg_fail(errbuf, errcap, "JPEG bad DC coefficient");
    }
    component->dc_pred += extend_value(receive_bits(bits, dc_bits), dc_bits);
    coefficients[0] = component->dc_pred;
    int k = 1;
    while (k < 64) {
        int rs = huff_decode(bits, ac);
        if (rs < 0) {
            return jpeg_fail(errbuf, errcap, "JPEG bad AC coefficient");
        }
        int run = rs >> 4;
        int size = rs & 0x0F;
        if (size == 0) {
            if (run == 15) {
                k += 16;
                continue;
            }
            break;
        }
        k += run;
        if (k >= 64) {
            return jpeg_fail(errbuf, errcap, "JPEG AC run overflow");
        }
        coefficients[kJpegZigzag[k]] =
            extend_value(receive_bits(bits, size), size);
        k++;
    }
    for (int i = 0; i < 64; i++) {
        coefficients[i] *=
            (int32_t)bits->decoder->quant[component->tq].q[i];
    }
    idct_block(coefficients, component->plane, component->stride, x0, y0,
               component->plane_w, component->plane_h);
    return true;
}

static bool consume_restart(JpegBits *bits, char *errbuf, size_t errcap)
{
    bits->bits = 0;
    bits->hit_marker = false;
    JpegDecoder *decoder = bits->decoder;
    while (bits->pos < decoder->size &&
           decoder->data[bits->pos] != 0xFF) {
        bits->pos++;
    }
    while (bits->pos < decoder->size &&
           decoder->data[bits->pos] == 0xFF) {
        bits->pos++;
    }
    if (bits->pos >= decoder->size) {
        return jpeg_fail(errbuf, errcap, "JPEG missing restart marker");
    }
    uint8_t marker = decoder->data[bits->pos++];
    if (marker < 0xD0 || marker > 0xD7) {
        return jpeg_fail(errbuf, errcap, "JPEG bad restart marker");
    }
    for (int i = 0; i < decoder->ncomp; i++) {
        decoder->comps[i].dc_pred = 0;
    }
    return true;
}

static bool decode_scan(JpegDecoder *decoder, const int *scan_comp,
                        const int *dc_tables, const int *ac_tables,
                        int scan_count, size_t entropy_start, size_t *out_pos,
                        char *errbuf, size_t errcap)
{
    JpegBits bits;
    memset(&bits, 0, sizeof(bits));
    bits.decoder = decoder;
    bits.pos = entropy_start;
    for (int i = 0; i < decoder->ncomp; i++) {
        decoder->comps[i].dc_pred = 0;
    }
    if (scan_count == 1) {
        JpegComponent *component = &decoder->comps[scan_comp[0]];
        int blocks_x = (decoder->width * component->h +
                        (8 * decoder->max_h) - 1) /
                       (8 * decoder->max_h);
        int blocks_y = (decoder->height * component->v +
                        (8 * decoder->max_v) - 1) /
                       (8 * decoder->max_v);
        int total = blocks_x * blocks_y;
        int units = 0;
        for (int by = 0; by < blocks_y; by++) {
            for (int bx = 0; bx < blocks_x; bx++) {
                if (!decode_block(&bits, component, dc_tables[0],
                                  ac_tables[0], (uint32_t)bx * 8u,
                                  (uint32_t)by * 8u, errbuf, errcap)) {
                    return false;
                }
                units++;
                if (decoder->restart_interval > 0 &&
                    units % decoder->restart_interval == 0 &&
                    units != total) {
                    if (!consume_restart(&bits, errbuf, errcap)) {
                        return false;
                    }
                }
            }
        }
    } else {
        int total = decoder->mcu_cols * decoder->mcu_rows;
        int units = 0;
        for (int my = 0; my < decoder->mcu_rows; my++) {
            for (int mx = 0; mx < decoder->mcu_cols; mx++) {
                for (int c = 0; c < scan_count; c++) {
                    JpegComponent *component = &decoder->comps[scan_comp[c]];
                    for (int by = 0; by < component->v; by++) {
                        for (int bx = 0; bx < component->h; bx++) {
                            if (!decode_block(
                                    &bits, component, dc_tables[c],
                                    ac_tables[c],
                                    (uint32_t)(mx * component->h + bx) * 8u,
                                    (uint32_t)(my * component->v + by) * 8u,
                                    errbuf, errcap)) {
                                return false;
                            }
                        }
                    }
                }
                units++;
                if (decoder->restart_interval > 0 &&
                    units % decoder->restart_interval == 0 &&
                    units != total) {
                    if (!consume_restart(&bits, errbuf, errcap)) {
                        return false;
                    }
                }
            }
        }
    }
    *out_pos = bits.pos;
    return true;
}

static bool parse_sos(JpegDecoder *decoder, size_t end, size_t *out_pos,
                      char *errbuf, size_t errcap)
{
    uint8_t scan_count = 0;
    if (!read_u8(decoder, &scan_count) || scan_count < 1 ||
        scan_count > (uint8_t)decoder->ncomp) {
        return jpeg_fail(errbuf, errcap, "JPEG bad scan header");
    }
    int scan_comp[JPEG_MAX_COMPONENTS];
    int dc_tables[JPEG_MAX_COMPONENTS];
    int ac_tables[JPEG_MAX_COMPONENTS];
    if (decoder->pos + (size_t)scan_count * 2 + 3 > end) {
        return jpeg_fail(errbuf, errcap, "JPEG truncated SOS");
    }
    for (int i = 0; i < scan_count; i++) {
        uint8_t id = decoder->data[decoder->pos++];
        uint8_t selectors = decoder->data[decoder->pos++];
        JpegComponent *component = find_component(decoder, id);
        if (component == NULL) {
            return jpeg_fail(errbuf, errcap, "JPEG scan component missing");
        }
        for (int j = 0; j < i; j++) {
            if (scan_comp[j] == (int)(component - decoder->comps)) {
                return jpeg_fail(errbuf, errcap, "JPEG duplicate scan component");
            }
        }
        scan_comp[i] = (int)(component - decoder->comps);
        component->td = selectors >> 4;
        component->ta = selectors & 0x0F;
        dc_tables[i] = component->td;
        ac_tables[i] = component->ta;
    }
    uint8_t ss = decoder->data[decoder->pos++];
    uint8_t se = decoder->data[decoder->pos++];
    uint8_t ahal = decoder->data[decoder->pos++];
    if (ss != 0 || se != 63 || ahal != 0) {
        return jpeg_fail(errbuf, errcap, "JPEG progressive scan unsupported");
    }
    if (!allocate_planes(decoder, errbuf, errcap)) {
        return false;
    }
    return decode_scan(decoder, scan_comp, dc_tables, ac_tables, scan_count,
                       end, out_pos, errbuf, errcap);
}

static uint8_t clamp_sample(int value)
{
    if (value < 0) {
        return 0;
    }
    if (value > 255) {
        return 255;
    }
    return (uint8_t)value;
}

static bool output_image(JpegDecoder *decoder, SmJpegImage *out, char *errbuf,
                         size_t errcap)
{
    if (decoder->ncomp != 1 && decoder->ncomp != 3) {
        return jpeg_fail(errbuf, errcap, "JPEG color model unsupported");
    }
    if (decoder->ncomp == 3 && (decoder->comps[0].plane == NULL ||
                                decoder->comps[1].plane == NULL ||
                                decoder->comps[2].plane == NULL)) {
        return jpeg_fail(errbuf, errcap, "JPEG missing component plane");
    }
    size_t count =
        (size_t)(uint32_t)decoder->width * (uint32_t)decoder->height;
    if (count == 0 || count > SIZE_MAX / sizeof(uint32_t)) {
        return jpeg_fail(errbuf, errcap, "JPEG image dimensions");
    }
    uint32_t *pixels = (uint32_t *)malloc(count * sizeof(uint32_t));
    if (pixels == NULL) {
        return jpeg_fail(errbuf, errcap, "JPEG out of memory");
    }
    JpegComponent *y = &decoder->comps[0];
    JpegComponent *cb = decoder->ncomp == 3 ? &decoder->comps[1] : NULL;
    JpegComponent *cr = decoder->ncomp == 3 ? &decoder->comps[2] : NULL;
    for (int py = 0; py < decoder->height; py++) {
        for (int px = 0; px < decoder->width; px++) {
            int sy = (py * y->v) / decoder->max_v;
            int sx = (px * y->h) / decoder->max_h;
            if ((uint32_t)sx >= y->plane_w) {
                sx = (int)y->plane_w - 1;
            }
            if ((uint32_t)sy >= y->plane_h) {
                sy = (int)y->plane_h - 1;
            }
            int lum = y->plane[(uint32_t)sy * y->stride + (uint32_t)sx];
            int r;
            int g;
            int b;
            if (cb == NULL || cr == NULL) {
                r = g = b = lum;
            } else {
                int csx = (px * cb->h) / decoder->max_h;
                int csy = (py * cb->v) / decoder->max_v;
                if ((uint32_t)csx >= cb->plane_w) {
                    csx = (int)cb->plane_w - 1;
                }
                if ((uint32_t)csy >= cb->plane_h) {
                    csy = (int)cb->plane_h - 1;
                }
                int blue = cb->plane[(uint32_t)csy * cb->stride +
                                     (uint32_t)csx] -
                           128;
                int red = cr->plane[(uint32_t)csy * cr->stride +
                                    (uint32_t)csx] -
                          128;
                r = lum + (int)lrint(1.402 * red);
                g = lum - (int)lrint(0.344136 * blue + 0.714136 * red);
                b = lum + (int)lrint(1.772 * blue);
            }
            pixels[(size_t)py * (uint32_t)decoder->width + (uint32_t)px] =
                0xFF000000u | ((uint32_t)clamp_sample(r) << 16) |
                ((uint32_t)clamp_sample(g) << 8) | clamp_sample(b);
        }
    }
    out->width = (uint32_t)decoder->width;
    out->height = (uint32_t)decoder->height;
    out->pixels = pixels;
    return true;
}

static void free_decoder(JpegDecoder *decoder)
{
    for (int i = 0; i < JPEG_MAX_COMPONENTS; i++) {
        free(decoder->comps[i].plane);
        decoder->comps[i].plane = NULL;
    }
}

bool sm_jpeg_decode(const uint8_t *data, size_t size, SmJpegImage *out,
                    char *errbuf, size_t errcap)
{
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (data == NULL || size < 4 || data[0] != 0xFF || data[1] != 0xD8) {
        return jpeg_fail(errbuf, errcap, "not a JPEG");
    }
    JpegDecoder decoder;
    memset(&decoder, 0, sizeof(decoder));
    decoder.data = data;
    decoder.size = size;
    decoder.pos = 2;
    bool saw_sof = false;
    bool saw_scan = false;
    bool done = false;
    bool ok = true;
    while (ok && decoder.pos < size) {
        int marker = next_marker(&decoder);
        if (marker < 0) {
            break;
        }
        if (marker == 0xD9) {
            done = true;
            break;
        }
        if (marker == 0xD8 || (marker >= 0xD0 && marker <= 0xD7) ||
            marker == 0x01) {
            continue;
        }
        uint16_t length = 0;
        if (!read_u16(&decoder, &length) || length < 2) {
            ok = jpeg_fail(errbuf, errcap, "JPEG truncated segment");
            break;
        }
        size_t end = decoder.pos + (size_t)length - 2;
        if (end > size) {
            ok = jpeg_fail(errbuf, errcap, "JPEG segment overruns file");
            break;
        }
        if (marker == 0xDB) {
            ok = parse_dqt(&decoder, end, errbuf, errcap);
            decoder.pos = end;
        } else if (marker == 0xC4) {
            ok = parse_dht(&decoder, end, errbuf, errcap);
            decoder.pos = end;
        } else if (marker == 0xC0 || marker == 0xC1) {
            if (saw_sof) {
                ok = jpeg_fail(errbuf, errcap, "JPEG duplicate SOF");
            } else {
                ok = parse_sof(&decoder, end, errbuf, errcap);
                saw_sof = true;
            }
            decoder.pos = end;
        } else if (marker == 0xC2 || marker == 0xC6 || marker == 0xCA ||
                   marker == 0xCE) {
            ok = jpeg_fail(errbuf, errcap, "JPEG progressive unsupported");
        } else if (marker == 0xDD) {
            uint16_t interval = 0;
            if (end - decoder.pos < 2 || !read_u16(&decoder, &interval)) {
                ok = jpeg_fail(errbuf, errcap, "JPEG bad DRI");
            } else {
                decoder.restart_interval = interval;
            }
            decoder.pos = end;
        } else if (marker == 0xDA) {
            if (!saw_sof) {
                ok = jpeg_fail(errbuf, errcap, "JPEG scan before SOF");
                break;
            }
            size_t scan_end = end;
            ok = parse_sos(&decoder, end, &scan_end, errbuf, errcap);
            if (ok) {
                saw_scan = true;
                decoder.pos = scan_end;
            }
        } else {
            decoder.pos = end;
        }
    }
    if (ok && !saw_scan) {
        ok = jpeg_fail(errbuf, errcap, "JPEG has no scan");
    }
    if (ok && !done) {
        /* A missing EOI is common in truncated resources.  If all scans were
         * decoded, the image is still usable. */
    }
    if (ok) {
        ok = output_image(&decoder, out, errbuf, errcap);
    }
    free_decoder(&decoder);
    if (!ok) {
        memset(out, 0, sizeof(*out));
    }
    return ok;
}

void sm_jpeg_free(SmJpegImage *image)
{
    if (image == NULL) {
        return;
    }
    free(image->pixels);
    image->pixels = NULL;
    image->width = 0;
    image->height = 0;
}
