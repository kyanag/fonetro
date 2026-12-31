#ifndef J2ME_COMMON_MANIFEST_H
#define J2ME_COMMON_MANIFEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct SmManifestEntry {
    char *key;
    char *value;
} SmManifestEntry;

typedef struct SmManifest {
    SmManifestEntry *entries;
    size_t count;
    size_t capacity;
} SmManifest;

bool sm_manifest_parse(const uint8_t *data, size_t size, SmManifest *manifest,
                       char *errbuf, size_t errcap);
void sm_manifest_close(SmManifest *manifest);
const char *sm_manifest_get(const SmManifest *manifest, const char *key);

#endif
