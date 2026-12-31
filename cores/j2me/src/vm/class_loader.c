#include "vm/class_loader.h"

#include "vm/vm.h"

#include <stdlib.h>
#include <string.h>

static const CfClass *sm_class_loader_resolve(void *user,
                                              const uint8_t *name,
                                              uint16_t name_length);

void sm_class_loader_init(SmClassLoader *loader, SmVm *vm,
                          SmClassReadFn read, void *user)
{
    if (loader == NULL) {
        return;
    }
    memset(loader, 0, sizeof(*loader));
    loader->vm = vm;
    loader->read = read;
    loader->user = user;
    if (vm != NULL) {
        sm_class_registry_set_resolver(&vm->classes, sm_class_loader_resolve,
                                       loader);
    }
}

void sm_class_loader_destroy(SmClassLoader *loader)
{
    if (loader == NULL) {
        return;
    }
    if (loader->vm != NULL &&
        loader->vm->classes.resolver_user == loader) {
        sm_class_registry_set_resolver(&loader->vm->classes, NULL, NULL);
    }
    for (size_t i = 0; i < loader->loaded_count; i++) {
        cf_free(loader->loaded[i]);
    }
    free(loader->loaded);
    memset(loader, 0, sizeof(*loader));
}

static const CfClass *sm_class_loader_resolve(void *user,
                                              const uint8_t *name,
                                              uint16_t name_length)
{
    return sm_class_loader_load((SmClassLoader *)user, name, name_length);
}

const CfClass *sm_class_loader_load(SmClassLoader *loader, const uint8_t *name,
                                    uint16_t name_length)
{
    if (loader == NULL || loader->vm == NULL || loader->read == NULL ||
        name == NULL || name_length == 0) {
        return NULL;
    }
    const CfClass *existing =
        sm_class_registry_find_local(&loader->vm->classes, name, name_length);
    if (existing != NULL) {
        return existing;
    }
    if (loader->loading) {
        return NULL;
    }

    char err[256];
    uint8_t *data = NULL;
    size_t size = 0;
    loader->loading = true;
    bool ok = loader->read(loader->user, name, name_length, &data, &size, err,
                           sizeof(err));
    loader->loading = false;
    if (!ok || data == NULL) {
        free(data);
        return NULL;
    }

    CfClass *clazz = NULL;
    CfError rc = cf_parse(data, size, &clazz, err, sizeof(err));
    free(data);
    if (rc != CF_OK || clazz == NULL) {
        cf_free(clazz);
        return NULL;
    }
    if (!sm_class_registry_add(&loader->vm->classes, clazz)) {
        cf_free(clazz);
        return NULL;
    }
    if (loader->loaded_count == loader->loaded_capacity) {
        size_t capacity =
            loader->loaded_capacity == 0 ? 8 : loader->loaded_capacity * 2;
        CfClass **loaded = (CfClass **)realloc(
            loader->loaded, capacity * sizeof(*loaded));
        if (loaded == NULL) {
            cf_free(clazz);
            return NULL;
        }
        loader->loaded = loaded;
        loader->loaded_capacity = capacity;
    }
    loader->loaded[loader->loaded_count++] = clazz;
    return clazz;
}

const CfClass *sm_class_loader_load_cstr(SmClassLoader *loader,
                                         const char *name)
{
    if (name == NULL) {
        return NULL;
    }
    return sm_class_loader_load(loader, (const uint8_t *)name,
                                (uint16_t)strlen(name));
}
