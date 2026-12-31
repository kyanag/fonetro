#include "vm/descriptor.h"

#include <string.h>

static bool sm_parse_field_type(const uint8_t *descriptor, size_t length,
                                size_t *pos, bool *wide)
{
    bool is_array = false;
    while (*pos < length && descriptor[*pos] == '[') {
        is_array = true;
        (*pos)++;
    }
    if (*pos >= length) {
        return false;
    }

    uint8_t type = descriptor[*pos];
    if (type == 'L') {
        (*pos)++;
        while (*pos < length && descriptor[*pos] != ';') {
            (*pos)++;
        }
        if (*pos >= length) {
            return false;
        }
        (*pos)++;
    } else if (strchr("BCDFIJSZ", (int)type) != NULL) {
        (*pos)++;
    } else {
        return false;
    }

    *wide = !is_array && (type == 'J' || type == 'D');
    return true;
}

bool sm_descriptor_parse(const uint8_t *descriptor, size_t length,
                         SmMethodDescriptor *out)
{
    if (descriptor == NULL || out == NULL || length < 3 ||
        descriptor[0] != '(') {
        return false;
    }
    memset(out, 0, sizeof(*out));

    size_t pos = 1;
    while (pos < length && descriptor[pos] != ')') {
        if (out->param_count >= SM_MAX_PARAMS) {
            return false;
        }
        bool wide = false;
        if (!sm_parse_field_type(descriptor, length, &pos, &wide)) {
            return false;
        }
        out->param_wide[out->param_count++] = wide;
        out->param_slots += wide ? 2 : 1;
    }
    if (pos >= length || descriptor[pos] != ')') {
        return false;
    }
    pos++;

    if (pos < length && descriptor[pos] == 'V') {
        out->returns_void = true;
        pos++;
    } else {
        bool wide = false;
        if (!sm_parse_field_type(descriptor, length, &pos, &wide)) {
            return false;
        }
        out->returns_wide = wide;
    }
    return pos == length;
}
