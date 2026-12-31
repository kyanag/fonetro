#include "vm/vm.h"
#include "vm/clock.h"
#include "vm/thread.h"

#include <stdlib.h>
#include <string.h>

void sm_vm_init(SmVm *vm)
{
    if (vm == NULL) {
        return;
    }
    memset(vm, 0, sizeof(*vm));
    sm_clock_init(vm);
    sm_heap_init(&vm->heap);
    sm_class_registry_init(&vm->classes);
    sm_native_registry_init(&vm->natives);
    vm->surface_width = SM_SCREEN_WIDTH;
    vm->surface_height = SM_SCREEN_HEIGHT;
    vm->surface = (uint32_t *)calloc((size_t)vm->surface_width *
                                         (size_t)vm->surface_height,
                                     sizeof(uint32_t));
    (void)sm_builtins_install(vm);
    (void)sm_sched_init(vm);
    vm->audio = sm_audio_mixer_create();
}

bool sm_vm_raise_exception(SmVm *vm, const char *class_name)
{
    if (vm == NULL || vm->has_pending_exception) {
        return vm != NULL;
    }
    SmValue exception;
    if (!sm_vm_new_exception(vm, class_name, &exception)) {
        return false;
    }
    vm->has_pending_exception = true;
    vm->pending_exception = exception;
    return true;
}

void sm_vm_clear_pending_exception(SmVm *vm)
{
    if (vm != NULL) {
        vm->has_pending_exception = false;
        vm->pending_exception = sm_value_void();
    }
}

void sm_vm_destroy(SmVm *vm)
{
    if (vm == NULL) {
        return;
    }
    SmRmsOpenStore *open = vm->rms_open_stores;
    while (open != NULL) {
        SmRmsOpenStore *next = open->next;
        free(open->name);
        free(open);
        open = next;
    }
    vm->rms_open_stores = NULL;
    sm_sched_destroy(vm);
    sm_vm_string_intern_destroy(vm);
    sm_heap_destroy(&vm->heap);
    sm_class_registry_destroy(&vm->classes);
    sm_native_registry_destroy(&vm->natives);
    sm_builtins_destroy(vm);
    sm_audio_mixer_destroy(vm->audio);
    vm->audio = NULL;
    sm_clock_destroy(vm);
    free(vm->surface);
    vm->surface = NULL;
}
