#include "common/zip.h"

#include "common/inflate.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_error(char *err, size_t cap, const char *text)
{
    if (err != NULL && cap > 0) {
        (void)snprintf(err, cap, "%s", text);
    }
}

static uint16_t read_u2(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_u4(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool sm_zip_open(const uint8_t *data, size_t size, SmZip *zip,
                 char *errbuf, size_t errcap)
{
    if (zip == NULL) {
        set_error(errbuf, errcap, "null zip");
        return false;
    }
    memset(zip, 0, sizeof(*zip));
    if (data == NULL || size < 22u) {
        set_error(errbuf, errcap, "truncated zip");
        return false;
    }

    size_t eocd = SIZE_MAX;
    size_t lowest = size > 65557u ? size - 65557u : 0u;
    for (size_t i = size - 22u;; i--) {
        if (read_u4(data + i) == 0x06054b50u) {
            eocd = i;
            break;
        }
        if (i == lowest) {
            break;
        }
    }
    if (eocd == SIZE_MAX || eocd + 22u > size) {
        set_error(errbuf, errcap, "zip end-of-central-directory not found");
        return false;
    }
    uint16_t entry_count = read_u2(data + eocd + 10);
    uint32_t central_size = read_u4(data + eocd + 12);
    uint32_t central_offset = read_u4(data + eocd + 16);
    if (entry_count == 0xffffu || central_size == 0xffffffffu ||
        central_offset == 0xffffffffu ||
        (size_t)central_offset + central_size > size) {
        set_error(errbuf, errcap, "zip64/truncated central directory");
        return false;
    }

    SmZipEntry *entries =
        (SmZipEntry *)calloc(entry_count, sizeof(*entries));
    if (entries == NULL && entry_count != 0) {
        set_error(errbuf, errcap, "zip allocation");
        return false;
    }
    size_t pos = central_offset;
    size_t end = (size_t)central_offset + central_size;
    for (uint16_t i = 0; i < entry_count; i++) {
        if (pos + 46u > end || read_u4(data + pos) != 0x02014b50u) {
            set_error(errbuf, errcap, "bad zip central entry");
            goto fail;
        }
        SmZipEntry *entry = &entries[i];
        entry->method = read_u2(data + pos + 10);
        entry->compressed_size = read_u4(data + pos + 20);
        entry->uncompressed_size = read_u4(data + pos + 24);
        uint16_t name_length = read_u2(data + pos + 28);
        uint16_t extra_length = read_u2(data + pos + 30);
        uint16_t comment_length = read_u2(data + pos + 32);
        entry->local_offset = read_u4(data + pos + 42);
        if (pos + 46u + name_length + extra_length + comment_length > end) {
            set_error(errbuf, errcap, "truncated zip central entry");
            goto fail;
        }
        entry->name = (char *)malloc((size_t)name_length + 1u);
        if (entry->name == NULL) {
            set_error(errbuf, errcap, "zip name allocation");
            goto fail;
        }
        memcpy(entry->name, data + pos + 46u, name_length);
        entry->name[name_length] = '\0';
        pos += 46u + name_length + extra_length + comment_length;
    }

    zip->data = data;
    zip->size = size;
    zip->entries = entries;
    zip->count = entry_count;
    return true;

fail:
    for (uint16_t i = 0; i < entry_count; i++) {
        free(entries[i].name);
    }
    free(entries);
    return false;
}

void sm_zip_close(SmZip *zip)
{
    if (zip == NULL) {
        return;
    }
    for (size_t i = 0; i < zip->count; i++) {
        free(zip->entries[i].name);
    }
    free(zip->entries);
    memset(zip, 0, sizeof(*zip));
}

const SmZipEntry *sm_zip_find(const SmZip *zip, const uint8_t *name,
                              uint16_t name_length)
{
    if (zip == NULL || name == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < zip->count; i++) {
        const SmZipEntry *entry = &zip->entries[i];
        if (entry->name != NULL && strlen(entry->name) == name_length &&
            memcmp(entry->name, name, name_length) == 0) {
            return entry;
        }
    }
    return NULL;
}

bool sm_zip_read(const SmZip *zip, const SmZipEntry *entry, uint8_t **out,
                 size_t *out_size, char *errbuf, size_t errcap)
{
    if (zip == NULL || entry == NULL || out == NULL || out_size == NULL) {
        set_error(errbuf, errcap, "invalid zip read");
        return false;
    }
    *out = NULL;
    *out_size = 0;
    if ((size_t)entry->local_offset + 30u > zip->size) {
        set_error(errbuf, errcap, "truncated local header");
        return false;
    }
    const uint8_t *local = zip->data + entry->local_offset;
    if (read_u4(local) != 0x04034b50u) {
        set_error(errbuf, errcap, "bad local header");
        return false;
    }
    uint16_t name_length = read_u2(local + 26);
    uint16_t extra_length = read_u2(local + 28);
    size_t data_offset =
        (size_t)entry->local_offset + 30u + name_length + extra_length;
    if (data_offset + entry->compressed_size > zip->size) {
        set_error(errbuf, errcap, "truncated zip data");
        return false;
    }
    if (entry->method == 0) {
        size_t size = entry->compressed_size;
        uint8_t *data = (uint8_t *)malloc(size == 0 ? 1u : size);
        if (data == NULL) {
            set_error(errbuf, errcap, "zip allocation");
            return false;
        }
        memcpy(data, zip->data + data_offset, size);
        *out = data;
        *out_size = size;
        return true;
    }
    if (entry->method == 8) {
        return sm_inflate(zip->data + data_offset, entry->compressed_size,
                          entry->uncompressed_size, out, out_size, errbuf,
                          errcap);
    }
    set_error(errbuf, errcap, "unsupported zip compression");
    return false;
}
