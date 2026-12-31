#ifndef J2ME_VM_CLASS_REGISTRY_H
#define J2ME_VM_CLASS_REGISTRY_H

#include "classfile/classfile.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct SmClassEntry {
    const CfClass *clazz;
} SmClassEntry;

typedef const CfClass *(*SmClassResolver)(void *user, const uint8_t *name,
                                           uint16_t length);

typedef struct SmClassRegistry {
    SmClassEntry *entries;
    size_t count;
    size_t capacity;
    SmClassResolver resolver;
    void *resolver_user;
} SmClassRegistry;

void sm_class_registry_init(SmClassRegistry *registry);
void sm_class_registry_destroy(SmClassRegistry *registry);
void sm_class_registry_set_resolver(SmClassRegistry *registry,
                                    SmClassResolver resolver, void *user);

/* Registry stores borrowed pointers; CfClass must outlive the registry. */
bool sm_class_registry_add(SmClassRegistry *registry, const CfClass *clazz);
const CfClass *sm_class_registry_find_local(const SmClassRegistry *registry,
                                            const uint8_t *name,
                                            uint16_t length);
const CfClass *sm_class_registry_find(const SmClassRegistry *registry,
                                      const uint8_t *name, uint16_t length);
const CfClass *sm_class_registry_find_cstr(const SmClassRegistry *registry,
                                           const char *name);
const CfClass *sm_class_registry_super(const SmClassRegistry *registry,
                                       const CfClass *clazz);
bool sm_class_is_assignable(const SmClassRegistry *registry,
                            const CfClass *target, const CfClass *actual);

/* Resolves a field/method through the superclass chain.  Field hiding works
 * because the returned declaring class is part of the caller's key. */
bool sm_resolve_field(const SmClassRegistry *registry, const CfClass *start,
                      const char *name, const char *descriptor,
                      const CfClass **declaring, uint16_t *index);
bool sm_resolve_method(const SmClassRegistry *registry, const CfClass *start,
                       const char *name, const char *descriptor,
                       const CfClass **declaring, uint16_t *index);

#endif
