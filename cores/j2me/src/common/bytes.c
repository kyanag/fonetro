#include "common/bytes.h"

#include <string.h>

void sm_reader_init(SmReader *r, const void *data, size_t size)
{
    r->data = (const uint8_t *)data;
    r->size = size;
    r->pos = 0;
    r->error = false;
}

bool sm_reader_has(const SmReader *r, size_t n)
{
    return !r->error && n <= r->size - r->pos;
}

bool sm_reader_skip(SmReader *r, size_t n)
{
    if (!sm_reader_has(r, n)) {
        r->error = true;
        return false;
    }
    r->pos += n;
    return true;
}

bool sm_reader_u1(SmReader *r, uint8_t *out)
{
    if (!sm_reader_has(r, 1)) {
        r->error = true;
        return false;
    }
    *out = r->data[r->pos++];
    return true;
}

bool sm_reader_u2(SmReader *r, uint16_t *out)
{
    if (!sm_reader_has(r, 2)) {
        r->error = true;
        return false;
    }
    *out = (uint16_t)(((uint16_t)r->data[r->pos] << 8) | r->data[r->pos + 1]);
    r->pos += 2;
    return true;
}

bool sm_reader_u4(SmReader *r, uint32_t *out)
{
    if (!sm_reader_has(r, 4)) {
        r->error = true;
        return false;
    }
    *out = ((uint32_t)r->data[r->pos] << 24) |
           ((uint32_t)r->data[r->pos + 1] << 16) |
           ((uint32_t)r->data[r->pos + 2] << 8) |
           (uint32_t)r->data[r->pos + 3];
    r->pos += 4;
    return true;
}

const uint8_t *sm_reader_take(SmReader *r, size_t n)
{
    if (!sm_reader_has(r, n)) {
        r->error = true;
        return NULL;
    }
    const uint8_t *p = r->data + r->pos;
    r->pos += n;
    return p;
}
