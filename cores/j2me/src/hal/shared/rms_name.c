#include "hal/shared/rms_name.h"

#include <stdint.h>
#include <string.h>

static const char base32_alphabet[] = "abcdefghijklmnopqrstuvwxyz234567";

static bool safe_name_char(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
}

static bool needs_encoding(const char *name)
{
    if (name[0] == '~') {
        return true;
    }
    for (const unsigned char *p = (const unsigned char *)name; *p != '\0';
         p++) {
        if (!safe_name_char(*p)) {
            return true;
        }
    }
    return false;
}

static int base32_value(char c)
{
    if (c >= 'a' && c <= 'z') {
        return c - 'a';
    }
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= '2' && c <= '7') {
        return 26 + (c - '2');
    }
    return -1;
}

bool sm_rms_encode_name(const char *name, char *out, size_t cap)
{
    if (name == NULL || name[0] == '\0' || out == NULL || cap == 0) {
        return false;
    }
    if (!needs_encoding(name)) {
        size_t length = strlen(name);
        if (length + 1u > cap) {
            return false;
        }
        memcpy(out, name, length + 1u);
        return true;
    }
    if (cap < 2u) {
        return false;
    }
    size_t pos = 0;
    out[pos++] = '~';
    uint32_t accumulator = 0;
    unsigned bits = 0;
    for (const unsigned char *p = (const unsigned char *)name; *p != '\0';
         p++) {
        accumulator = (accumulator << 8) | (uint32_t)*p;
        bits += 8u;
        while (bits >= 5u) {
            bits -= 5u;
            if (pos + 1u >= cap) {
                return false;
            }
            out[pos++] = base32_alphabet[(accumulator >> bits) & 31u];
        }
    }
    if (bits > 0u) {
        if (pos + 1u >= cap) {
            return false;
        }
        out[pos++] = base32_alphabet[(accumulator << (5u - bits)) & 31u];
    }
    out[pos] = '\0';
    return true;
}

bool sm_rms_decode_name(const char *file_name, char *out, size_t cap)
{
    if (file_name == NULL || file_name[0] == '\0' || out == NULL ||
        cap == 0) {
        return false;
    }
    if (file_name[0] != '~') {
        size_t length = strlen(file_name);
        if (length + 1u > cap) {
            return false;
        }
        memcpy(out, file_name, length + 1u);
        return true;
    }
    size_t pos = 0;
    uint32_t accumulator = 0;
    unsigned bits = 0;
    for (const char *p = file_name + 1; *p != '\0'; p++) {
        int value = base32_value(*p);
        if (value < 0) {
            return false;
        }
        accumulator = (accumulator << 5) | (uint32_t)value;
        bits += 5u;
        if (bits >= 8u) {
            bits -= 8u;
            unsigned char byte = (unsigned char)((accumulator >> bits) & 0xffu);
            if (byte == 0 || pos + 1u >= cap) {
                return false;
            }
            out[pos++] = (char)byte;
        }
    }
    if (bits >= 5u) {
        return false;
    }
    if (bits > 0u && (accumulator & ((1u << bits) - 1u)) != 0) {
        return false;
    }
    if (pos == 0) {
        return false;
    }
    out[pos] = '\0';
    return true;
}
