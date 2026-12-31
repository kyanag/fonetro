#include "common/manifest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *copy_text(const uint8_t *data, size_t length)
{
    char *text = (char *)malloc(length + 1u);
    if (text == NULL) {
        return NULL;
    }
    memcpy(text, data, length);
    text[length] = '\0';
    return text;
}

void sm_manifest_close(SmManifest *manifest)
{
    if (manifest == NULL) {
        return;
    }
    for (size_t i = 0; i < manifest->count; i++) {
        free(manifest->entries[i].key);
        free(manifest->entries[i].value);
    }
    free(manifest->entries);
    memset(manifest, 0, sizeof(*manifest));
}

static bool append_entry(SmManifest *manifest, char *key, char *value)
{
    if (manifest->count == manifest->capacity) {
        size_t capacity =
            manifest->capacity == 0 ? 8 : manifest->capacity * 2;
        SmManifestEntry *entries = (SmManifestEntry *)realloc(
            manifest->entries, capacity * sizeof(*entries));
        if (entries == NULL) {
            free(key);
            free(value);
            return false;
        }
        manifest->entries = entries;
        manifest->capacity = capacity;
    }
    manifest->entries[manifest->count].key = key;
    manifest->entries[manifest->count].value = value;
    manifest->count++;
    return true;
}

bool sm_manifest_parse(const uint8_t *data, size_t size, SmManifest *manifest,
                       char *errbuf, size_t errcap)
{
    if (manifest == NULL) {
        return false;
    }
    memset(manifest, 0, sizeof(*manifest));
    if (data == NULL) {
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "empty manifest");
        }
        return false;
    }

    size_t at = 0;
    while (at < size) {
        size_t start = at;
        while (at < size && data[at] != '\n') {
            at++;
        }
        size_t end = at;
        if (at < size) {
            at++;
        }
        if (end > start && data[end - 1] == '\r') {
            end--;
        }
        if (end == start) {
            continue;
        }
        if (data[start] == ' ' && manifest->count > 0) {
            SmManifestEntry *entry = &manifest->entries[manifest->count - 1];
            size_t old_length = strlen(entry->value);
            size_t add_length = end - start - 1u;
            char *value = (char *)realloc(entry->value,
                                          old_length + add_length + 1u);
            if (value == NULL) {
                sm_manifest_close(manifest);
                return false;
            }
            memcpy(value + old_length, data + start + 1u, add_length);
            value[old_length + add_length] = '\0';
            entry->value = value;
            continue;
        }
        size_t colon = start;
        while (colon < end && data[colon] != ':') {
            colon++;
        }
        if (colon == start || colon >= end) {
            continue;
        }
        size_t value_start = colon + 1u;
        while (value_start < end && data[value_start] == ' ') {
            value_start++;
        }
        char *key = copy_text(data + start, colon - start);
        char *value = copy_text(data + value_start, end - value_start);
        if (key == NULL || value == NULL ||
            !append_entry(manifest, key, value)) {
            free(key);
            free(value);
            sm_manifest_close(manifest);
            return false;
        }
    }
    return true;
}

const char *sm_manifest_get(const SmManifest *manifest, const char *key)
{
    if (manifest == NULL || key == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < manifest->count; i++) {
        if (strcmp(manifest->entries[i].key, key) == 0) {
            return manifest->entries[i].value;
        }
    }
    return NULL;
}
