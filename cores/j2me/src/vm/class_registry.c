#include "vm/class_registry.h"

#include <stdlib.h>
#include <string.h>

#define SM_MAX_SUPER_DEPTH 64

void sm_class_registry_init(SmClassRegistry *registry)
{
    if (registry != NULL) {
        memset(registry, 0, sizeof(*registry));
    }
}

void sm_class_registry_set_resolver(SmClassRegistry *registry,
                                    SmClassResolver resolver, void *user)
{
    if (registry != NULL) {
        registry->resolver = resolver;
        registry->resolver_user = user;
    }
}

void sm_class_registry_destroy(SmClassRegistry *registry)
{
    if (registry == NULL) {
        return;
    }
    free(registry->entries);
    memset(registry, 0, sizeof(*registry));
}

static const uint8_t *class_name(const CfClass *clazz, uint16_t *length)
{
    if (clazz == NULL) {
        return NULL;
    }
    return cf_class_name(clazz, clazz->this_class, length);
}

bool sm_class_registry_add(SmClassRegistry *registry, const CfClass *clazz)
{
    if (registry == NULL || clazz == NULL) {
        return false;
    }
    uint16_t length = 0;
    const uint8_t *name = class_name(clazz, &length);
    if (name == NULL) {
        return false;
    }
    const CfClass *existing =
        sm_class_registry_find_local(registry, name, length);
    if (existing != NULL) {
        return existing == clazz;
    }

    if (registry->count == registry->capacity) {
        size_t capacity = registry->capacity == 0 ? 8 : registry->capacity * 2;
        SmClassEntry *entries = (SmClassEntry *)realloc(
            registry->entries, capacity * sizeof(*entries));
        if (entries == NULL) {
            return false;
        }
        registry->entries = entries;
        registry->capacity = capacity;
    }
    registry->entries[registry->count++].clazz = clazz;
    return true;
}

const CfClass *sm_class_registry_find_local(const SmClassRegistry *registry,
                                            const uint8_t *name,
                                            uint16_t length)
{
    if (registry == NULL || name == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < registry->count; i++) {
        const CfClass *clazz = registry->entries[i].clazz;
        uint16_t candidate_length = 0;
        const uint8_t *candidate = class_name(clazz, &candidate_length);
        if (candidate != NULL && candidate_length == length &&
            memcmp(candidate, name, length) == 0) {
            return clazz;
        }
    }
    return NULL;
}

const CfClass *sm_class_registry_find(const SmClassRegistry *registry,
                                      const uint8_t *name, uint16_t length)
{
    const CfClass *found =
        sm_class_registry_find_local(registry, name, length);
    if (found != NULL || registry == NULL || registry->resolver == NULL) {
        return found;
    }
    return registry->resolver(registry->resolver_user, name, length);
}

const CfClass *sm_class_registry_find_cstr(const SmClassRegistry *registry,
                                           const char *name)
{
    if (name == NULL) {
        return NULL;
    }
    return sm_class_registry_find(registry, (const uint8_t *)name,
                                  (uint16_t)strlen(name));
}

const CfClass *sm_class_registry_super(const SmClassRegistry *registry,
                                       const CfClass *clazz)
{
    if (registry == NULL || clazz == NULL || clazz->super_class == 0) {
        return NULL;
    }
    uint16_t length = 0;
    const uint8_t *name = cf_class_name(clazz, clazz->super_class, &length);
    if (name == NULL) {
        return NULL;
    }
    return sm_class_registry_find(registry, name, length);
}

static bool class_implements(const SmClassRegistry *registry,
                             const CfClass *actual, const CfClass *target,
                             int depth)
{
    if (actual == NULL || target == NULL || depth > SM_MAX_SUPER_DEPTH) {
        return false;
    }
    for (const CfClass *clazz = actual; clazz != NULL;
         clazz = sm_class_registry_super(registry, clazz)) {
        if (clazz == target) {
            return true;
        }
        for (uint16_t i = 0; i < clazz->interfaces_count; i++) {
            uint16_t length = 0;
            const uint8_t *name =
                cf_class_name(clazz, clazz->interfaces[i], &length);
            if (name == NULL) {
                continue;
            }
            const CfClass *iface =
                sm_class_registry_find(registry, name, length);
            if (iface != NULL &&
                class_implements(registry, iface, target, depth + 1)) {
                return true;
            }
        }
    }
    return false;
}

bool sm_class_is_assignable(const SmClassRegistry *registry,
                            const CfClass *target, const CfClass *actual)
{
    if (target == NULL || actual == NULL) {
        return false;
    }
    if (target == actual) {
        return true;
    }
    if (class_implements(registry, actual, target, 0)) {
        return true;
    }
    uint16_t length = 0;
    const uint8_t *name =
        cf_class_name(target, target->this_class, &length);
    return name != NULL && length == 16 &&
           memcmp(name, "java/lang/Object", 16) == 0;
}

bool sm_resolve_field(const SmClassRegistry *registry, const CfClass *start,
                      const char *name, const char *descriptor,
                      const CfClass **declaring, uint16_t *index)
{
    if (start == NULL || name == NULL || declaring == NULL || index == NULL) {
        return false;
    }
    const CfClass *clazz = start;
    for (int depth = 0; clazz != NULL && depth < SM_MAX_SUPER_DEPTH;
         depth++) {
        int found = cf_find_field(clazz, name, descriptor);
        if (found >= 0) {
            *declaring = clazz;
            *index = (uint16_t)found;
            return true;
        }
        clazz = sm_class_registry_super(registry, clazz);
    }
    return false;
}

bool sm_resolve_method(const SmClassRegistry *registry, const CfClass *start,
                       const char *name, const char *descriptor,
                       const CfClass **declaring, uint16_t *index)
{
    if (start == NULL || name == NULL || declaring == NULL || index == NULL) {
        return false;
    }
    const CfClass *clazz = start;
    for (int depth = 0; clazz != NULL && depth < SM_MAX_SUPER_DEPTH;
         depth++) {
        int found = cf_find_method(clazz, name, descriptor);
        if (found >= 0) {
            *declaring = clazz;
            *index = (uint16_t)found;
            return true;
        }
        clazz = sm_class_registry_super(registry, clazz);
    }
    return false;
}
