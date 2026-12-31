#ifndef J2ME_COMMON_ZIP_H
#define J2ME_COMMON_ZIP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct SmZipEntry {
    char *name;
    uint16_t method;
    uint32_t compressed_size;
    uint32_t uncompressed_size;
    uint32_t local_offset;
} SmZipEntry;

typedef struct SmZip {
    const uint8_t *data;
    size_t size;
    SmZipEntry *entries;
    size_t count;
} SmZip;

bool sm_zip_open(const uint8_t *data, size_t size, SmZip *zip,
                 char *errbuf, size_t errcap);
void sm_zip_close(SmZip *zip);
const SmZipEntry *sm_zip_find(const SmZip *zip, const uint8_t *name,
                              uint16_t name_length);
bool sm_zip_read(const SmZip *zip, const SmZipEntry *entry, uint8_t **out,
                 size_t *out_size, char *errbuf, size_t errcap);

#endif
