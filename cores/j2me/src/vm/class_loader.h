#ifndef J2ME_VM_CLASS_LOADER_H
#define J2ME_VM_CLASS_LOADER_H

#include "classfile/classfile.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct SmVm;

/* Reads one class file by its slash-separated binary name.  The loader frees
 * the returned buffer after parsing. */
typedef bool (*SmClassReadFn)(void *user, const uint8_t *name,
                              uint16_t name_length, uint8_t **data,
                              size_t *size, char *errbuf, size_t errcap);

typedef struct SmClassLoader {
    struct SmVm *vm;
    SmClassReadFn read;
    void *user;
    CfClass **loaded;
    size_t loaded_count;
    size_t loaded_capacity;
    bool loading;
} SmClassLoader;

void sm_class_loader_init(SmClassLoader *loader, struct SmVm *vm,
                          SmClassReadFn read, void *user);
void sm_class_loader_destroy(SmClassLoader *loader);
const CfClass *sm_class_loader_load(SmClassLoader *loader, const uint8_t *name,
                                    uint16_t name_length);
const CfClass *sm_class_loader_load_cstr(SmClassLoader *loader,
                                         const char *name);

#endif
