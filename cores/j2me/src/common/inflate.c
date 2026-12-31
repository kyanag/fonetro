#include "common/inflate.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_BITS 15
#define MAX_LIT 288
#define MAX_DIST 32

typedef struct BitReader {
    const uint8_t *data;
    size_t size;
    size_t pos;
    uint32_t bits;
    int count;
} BitReader;

typedef struct Huffman {
    uint16_t counts[MAX_BITS + 1];
    uint16_t symbols[MAX_LIT];
    int symbol_count;
} Huffman;

typedef struct Output {
    uint8_t *data;
    size_t length;
    size_t capacity;
} Output;

static void set_error(char *err, size_t cap, const char *text)
{
    if (err != NULL && cap > 0) {
        (void)snprintf(err, cap, "%s", text);
    }
}

static int read_bits(BitReader *reader, int count)
{
    if (count == 0) {
        return 0;
    }
    while (reader->count < count) {
        if (reader->pos >= reader->size) {
            return -1;
        }
        reader->bits |= (uint32_t)reader->data[reader->pos++] << reader->count;
        reader->count += 8;
    }
    uint32_t mask = (1u << count) - 1u;
    int value = (int)(reader->bits & mask);
    reader->bits >>= count;
    reader->count -= count;
    return value;
}

static int read_bit(BitReader *reader)
{
    return read_bits(reader, 1);
}

static bool build_huffman(Huffman *table, const uint8_t *lengths, int count)
{
    memset(table, 0, sizeof(*table));
    for (int i = 0; i < count; i++) {
        if (lengths[i] > MAX_BITS) {
            return false;
        }
        table->counts[lengths[i]]++;
    }
    table->counts[0] = 0;
    uint16_t offsets[MAX_BITS + 1];
    offsets[0] = 0;
    for (int length = 1; length <= MAX_BITS; length++) {
        offsets[length] =
            (uint16_t)(offsets[length - 1] + table->counts[length - 1]);
    }
    int total = 0;
    for (int i = 0; i < count; i++) {
        if (lengths[i] != 0) {
            table->symbols[offsets[lengths[i]]++] = (uint16_t)i;
            total++;
        }
    }
    table->symbol_count = total;
    return true;
}

static int decode_symbol(BitReader *reader, const Huffman *table)
{
    int code = 0;
    int first = 0;
    int index = 0;
    for (int length = 1; length <= MAX_BITS; length++) {
        int bit = read_bit(reader);
        if (bit < 0) {
            return -1;
        }
        code |= bit;
        int count = table->counts[length];
        if (code - first < count) {
            int at = index + (code - first);
            if (at < 0 || at >= table->symbol_count) {
                return -1;
            }
            return table->symbols[at];
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static bool output_byte(Output *output, uint8_t value)
{
    if (output->length == output->capacity) {
        size_t capacity =
            output->capacity == 0 ? 1024 : output->capacity * 2;
        uint8_t *data = (uint8_t *)realloc(output->data, capacity);
        if (data == NULL) {
            return false;
        }
        output->data = data;
        output->capacity = capacity;
    }
    output->data[output->length++] = value;
    return true;
}

static bool read_dynamic_tables(BitReader *reader, Huffman *literal,
                                Huffman *distance, char *err, size_t errcap)
{
    int hlit_bits = read_bits(reader, 5);
    int hdist_bits = read_bits(reader, 5);
    int hclen_bits = read_bits(reader, 4);
    if (hlit_bits < 0 || hdist_bits < 0 || hclen_bits < 0) {
        set_error(err, errcap, "truncated dynamic header");
        return false;
    }
    int hlit = hlit_bits + 257;
    int hdist = hdist_bits + 1;
    int hclen = hclen_bits + 4;
    if (hlit > MAX_LIT || hdist > MAX_DIST) {
        set_error(err, errcap, "bad dynamic sizes");
        return false;
    }
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5,
                                      11, 4, 12, 3, 13, 2, 14, 1, 15};
    uint8_t code_lengths[19];
    memset(code_lengths, 0, sizeof(code_lengths));
    for (int i = 0; i < hclen; i++) {
        int value = read_bits(reader, 3);
        if (value < 0) {
            set_error(err, errcap, "truncated code-length table");
            return false;
        }
        code_lengths[order[i]] = (uint8_t)value;
    }
    Huffman code_length_table;
    if (!build_huffman(&code_length_table, code_lengths, 19)) {
        set_error(err, errcap, "bad code-length table");
        return false;
    }

    uint8_t lengths[MAX_LIT + MAX_DIST];
    memset(lengths, 0, sizeof(lengths));
    int total = hlit + hdist;
    int at = 0;
    while (at < total) {
        int symbol = decode_symbol(reader, &code_length_table);
        if (symbol < 0) {
            set_error(err, errcap, "bad code length");
            return false;
        }
        if (symbol < 16) {
            lengths[at++] = (uint8_t)symbol;
        } else if (symbol == 16) {
            if (at == 0) {
                set_error(err, errcap, "repeat without previous length");
                return false;
            }
            int repeat = read_bits(reader, 2);
            if (repeat < 0) {
                set_error(err, errcap, "truncated repeat");
                return false;
            }
            repeat += 3;
            uint8_t previous = lengths[at - 1];
            while (repeat-- > 0 && at < total) {
                lengths[at++] = previous;
            }
        } else if (symbol == 17) {
            int repeat = read_bits(reader, 3);
            if (repeat < 0) {
                set_error(err, errcap, "truncated zero repeat");
                return false;
            }
            repeat += 3;
            while (repeat-- > 0 && at < total) {
                lengths[at++] = 0;
            }
        } else if (symbol == 18) {
            int repeat = read_bits(reader, 7);
            if (repeat < 0) {
                set_error(err, errcap, "truncated long zero repeat");
                return false;
            }
            repeat += 11;
            while (repeat-- > 0 && at < total) {
                lengths[at++] = 0;
            }
        } else {
            set_error(err, errcap, "bad code-length symbol");
            return false;
        }
    }

    if (!build_huffman(literal, lengths, hlit) ||
        !build_huffman(distance, lengths + hlit, hdist)) {
        set_error(err, errcap, "bad dynamic tables");
        return false;
    }
    return true;
}

static bool inflate_block(BitReader *reader, const Huffman *literal,
                          const Huffman *distance, Output *output, char *err,
                          size_t errcap)
{
    static const uint16_t length_base[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t length_extra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
        2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t dist_base[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
        193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
        6145, 8193, 12289, 16385, 24577};
    static const uint8_t dist_extra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
        6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

    for (;;) {
        int symbol = decode_symbol(reader, literal);
        if (symbol < 0) {
            set_error(err, errcap, "bad literal/length symbol");
            return false;
        }
        if (symbol < 256) {
            if (!output_byte(output, (uint8_t)symbol)) {
                set_error(err, errcap, "out of memory");
                return false;
            }
        } else if (symbol == 256) {
            return true;
        } else if (symbol >= 257 && symbol <= 285) {
            int index = symbol - 257;
            int length = length_base[index];
            if (length_extra[index] != 0) {
                int extra = read_bits(reader, length_extra[index]);
                if (extra < 0) {
                    set_error(err, errcap, "truncated length");
                    return false;
                }
                length += extra;
            }
            int dist_symbol = decode_symbol(reader, distance);
            if (dist_symbol < 0 || dist_symbol >= 30) {
                set_error(err, errcap, "bad distance symbol");
                return false;
            }
            int distance = dist_base[dist_symbol];
            if (dist_extra[dist_symbol] != 0) {
                int extra = read_bits(reader, dist_extra[dist_symbol]);
                if (extra < 0) {
                    set_error(err, errcap, "truncated distance");
                    return false;
                }
                distance += extra;
            }
            if (distance <= 0 || (size_t)distance > output->length) {
                set_error(err, errcap, "distance before output start");
                return false;
            }
            for (int i = 0; i < length; i++) {
                uint8_t value = output->data[output->length - distance];
                if (!output_byte(output, value)) {
                    set_error(err, errcap, "out of memory");
                    return false;
                }
            }
        } else {
            set_error(err, errcap, "reserved length symbol");
            return false;
        }
    }
}

bool sm_inflate(const uint8_t *input, size_t input_size, size_t expected_size,
                uint8_t **out, size_t *out_size, char *errbuf, size_t errcap)
{
    if (input == NULL || out == NULL || out_size == NULL) {
        set_error(errbuf, errcap, "invalid inflate arguments");
        return false;
    }
    *out = NULL;
    *out_size = 0;
    BitReader reader;
    memset(&reader, 0, sizeof(reader));
    reader.data = input;
    reader.size = input_size;

    Output output;
    memset(&output, 0, sizeof(output));
    size_t initial = expected_size > 0 ? expected_size : 1024;
    if (initial > SIZE_MAX - 1u) {
        set_error(errbuf, errcap, "inflate output too large");
        return false;
    }
    output.data = (uint8_t *)malloc(initial);
    if (output.data == NULL) {
        set_error(errbuf, errcap, "out of memory");
        return false;
    }
    output.capacity = initial;

    bool final = false;
    while (!final) {
        int final_bit = read_bit(&reader);
        int type = read_bits(&reader, 2);
        if (final_bit < 0 || type < 0) {
            set_error(errbuf, errcap, "truncated block header");
            free(output.data);
            return false;
        }
        final = final_bit != 0;
        if (type == 0) {
            /* A stored block starts at the next byte boundary.  The bits
             * still buffered are exactly the unconsumed rest of the current
             * partial byte (never more than 7), so dropping them advances to
             * the boundary; LEN/NLEN are then read from reader.pos.  Skipping
             * the complement amount instead overshoots into the LEN bytes
             * whenever fewer than 4 bits are buffered and desynchronizes the
             * LEN/NLEN pair ("stored length mismatch"). */
            reader.bits = 0;
            reader.count = 0;
            if (reader.pos + 4u > reader.size) {
                set_error(errbuf, errcap, "truncated stored length");
                free(output.data);
                return false;
            }
            uint32_t length = (uint32_t)reader.data[reader.pos] |
                              ((uint32_t)reader.data[reader.pos + 1] << 8);
            uint32_t complement =
                (uint32_t)reader.data[reader.pos + 2] |
                ((uint32_t)reader.data[reader.pos + 3] << 8);
            reader.pos += 4;
            if ((length ^ 0xffffu) != complement) {
                set_error(errbuf, errcap, "stored length mismatch");
                free(output.data);
                return false;
            }
            if (reader.pos + length > reader.size) {
                set_error(errbuf, errcap, "truncated stored data");
                free(output.data);
                return false;
            }
            for (uint32_t i = 0; i < length; i++) {
                if (!output_byte(&output, reader.data[reader.pos++])) {
                    set_error(errbuf, errcap, "out of memory");
                    free(output.data);
                    return false;
                }
            }
            reader.bits = 0;
            reader.count = 0;
        } else if (type == 1 || type == 2) {
            Huffman literal;
            Huffman distance;
            if (type == 1) {
                uint8_t literal_lengths[MAX_LIT];
                for (int i = 0; i <= 143; i++) literal_lengths[i] = 8;
                for (int i = 144; i <= 255; i++) literal_lengths[i] = 9;
                for (int i = 256; i <= 279; i++) literal_lengths[i] = 7;
                for (int i = 280; i <= 287; i++) literal_lengths[i] = 8;
                uint8_t distance_lengths[MAX_DIST];
                for (int i = 0; i < MAX_DIST; i++) distance_lengths[i] = 5;
                if (!build_huffman(&literal, literal_lengths, MAX_LIT) ||
                    !build_huffman(&distance, distance_lengths, MAX_DIST)) {
                    set_error(errbuf, errcap, "bad fixed tables");
                    free(output.data);
                    return false;
                }
            } else if (!read_dynamic_tables(&reader, &literal, &distance,
                                            errbuf, errcap)) {
                free(output.data);
                return false;
            }
            if (!inflate_block(&reader, &literal, &distance, &output, errbuf,
                               errcap)) {
                free(output.data);
                return false;
            }
        } else {
            set_error(errbuf, errcap, "reserved deflate block");
            free(output.data);
            return false;
        }
    }

    if (expected_size != 0 && output.length != expected_size) {
        set_error(errbuf, errcap, "inflate size mismatch");
        free(output.data);
        return false;
    }
    *out = output.data;
    *out_size = output.length;
    return true;
}
