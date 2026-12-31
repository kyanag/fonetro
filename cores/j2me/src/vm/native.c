#include "vm/native.h"

#include <stdlib.h>
#include <string.h>

void sm_native_registry_init(SmNativeRegistry *registry)
{
    if (registry != NULL) {
        memset(registry, 0, sizeof(*registry));
    }
}

void sm_native_registry_destroy(SmNativeRegistry *registry)
{
    if (registry == NULL) {
        return;
    }
    free(registry->entries);
    memset(registry, 0, sizeof(*registry));
}

static bool text_equals(const char *text, const uint8_t *bytes, uint16_t length)
{
    return text != NULL && strlen(text) == length &&
           memcmp(text, bytes, length) == 0;
}

bool sm_native_registry_add(SmNativeRegistry *registry, const char *owner,
                            const char *name, const char *descriptor,
                            SmNativeFn fn)
{
    if (registry == NULL || owner == NULL || name == NULL ||
        descriptor == NULL || fn == NULL) {
        return false;
    }
    for (size_t i = 0; i < registry->count; i++) {
        const SmNativeEntry *entry = &registry->entries[i];
        if (strcmp(entry->owner, owner) == 0 &&
            strcmp(entry->name, name) == 0 &&
            strcmp(entry->descriptor, descriptor) == 0) {
            return false;
        }
    }
    if (registry->count == registry->capacity) {
        size_t capacity = registry->capacity == 0 ? 8 : registry->capacity * 2;
        SmNativeEntry *entries = (SmNativeEntry *)realloc(
            registry->entries, capacity * sizeof(*entries));
        if (entries == NULL) {
            return false;
        }
        registry->entries = entries;
        registry->capacity = capacity;
    }
    SmNativeEntry *entry = &registry->entries[registry->count++];
    entry->owner = owner;
    entry->name = name;
    entry->descriptor = descriptor;
    entry->fn = fn;
    return true;
}

const SmNativeEntry *sm_native_registry_find(const SmNativeRegistry *registry,
                                             const uint8_t *owner,
                                             uint16_t owner_length,
                                             const uint8_t *name,
                                             uint16_t name_length,
                                             const uint8_t *descriptor,
                                             uint16_t descriptor_length)
{
    if (registry == NULL || owner == NULL || name == NULL ||
        descriptor == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < registry->count; i++) {
        const SmNativeEntry *entry = &registry->entries[i];
        if (text_equals(entry->owner, owner, owner_length) &&
            text_equals(entry->name, name, name_length) &&
            text_equals(entry->descriptor, descriptor, descriptor_length)) {
            return entry;
        }
    }
    return NULL;
}
