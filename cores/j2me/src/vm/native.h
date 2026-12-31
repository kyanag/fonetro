#ifndef J2ME_VM_NATIVE_H
#define J2ME_VM_NATIVE_H

#include "classfile/classfile.h"
#include "vm/value.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct SmVm;

/* Native method implementation.  args/arg_slots follow the frame convention:
 * slot 0 is the receiver for instance methods; long/double use two slots.
 * Return false on failure and put an ASCII diagnostic in errbuf. */
typedef bool (*SmNativeFn)(struct SmVm *vm, const CfClass *declaring,
                           const SmValue *args, int arg_slots,
                           SmValue *result, char *errbuf, size_t errcap);

typedef struct SmNativeEntry {
    const char *owner;
    const char *name;
    const char *descriptor;
    SmNativeFn fn;
} SmNativeEntry;

typedef struct SmNativeRegistry {
    SmNativeEntry *entries;
    size_t count;
    size_t capacity;
} SmNativeRegistry;

void sm_native_registry_init(SmNativeRegistry *registry);
void sm_native_registry_destroy(SmNativeRegistry *registry);
bool sm_native_registry_add(SmNativeRegistry *registry, const char *owner,
                            const char *name, const char *descriptor,
                            SmNativeFn fn);
const SmNativeEntry *sm_native_registry_find(const SmNativeRegistry *registry,
                                             const uint8_t *owner,
                                             uint16_t owner_length,
                                             const uint8_t *name,
                                             uint16_t name_length,
                                             const uint8_t *descriptor,
                                             uint16_t descriptor_length);

#endif
