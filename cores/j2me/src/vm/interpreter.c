#include "vm/interpreter.h"
#include "vm/thread.h"

#include "vm/descriptor.h"
#include "vm/frame.h"
#include "vm/opcode.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SM_MAX_CALL_DEPTH 64
#define SM_MAX_CALL_SLOTS (SM_MAX_PARAMS * 2 + 1)

static bool rd_u1(const uint8_t *code, uint32_t length, uint32_t *pc,
                  uint8_t *out)
{
    if (*pc >= length) {
        return false;
    }
    *out = code[(*pc)++];
    return true;
}

static bool rd_s1(const uint8_t *code, uint32_t length, uint32_t *pc,
                  int8_t *out)
{
    uint8_t raw = 0;
    if (!rd_u1(code, length, pc, &raw)) {
        return false;
    }
    *out = (int8_t)raw;
    return true;
}

static bool rd_u2(const uint8_t *code, uint32_t length, uint32_t *pc,
                  uint16_t *out)
{
    if (length - *pc < 2u) {
        return false;
    }
    *out = (uint16_t)(((uint16_t)code[*pc] << 8) | code[*pc + 1]);
    *pc += 2;
    return true;
}

static bool rd_s2(const uint8_t *code, uint32_t length, uint32_t *pc,
                  int16_t *out)
{
    uint16_t raw = 0;
    if (!rd_u2(code, length, pc, &raw)) {
        return false;
    }
    *out = (int16_t)raw;
    return true;
}

static bool rd_s4(const uint8_t *code, uint32_t length, uint32_t *pc,
                  int32_t *out)
{
    if (length - *pc < 4u) {
        return false;
    }
    uint32_t raw = ((uint32_t)code[*pc] << 24) |
                   ((uint32_t)code[*pc + 1] << 16) |
                   ((uint32_t)code[*pc + 2] << 8) |
                   (uint32_t)code[*pc + 3];
    *pc += 4;
    *out = (int32_t)raw;
    return true;
}

static bool branch_to(uint32_t op_pc, int32_t offset, uint32_t length,
                      uint32_t *out)
{
    int64_t target = (int64_t)op_pc + (int64_t)offset;
    if (target < 0 || target >= (int64_t)length) {
        return false;
    }
    *out = (uint32_t)target;
    return true;
}

static bool member_is_wide(const CfClass *clazz, const CfMember *member)
{
    uint16_t length = 0;
    const uint8_t *desc = cf_member_descriptor(clazz, member, &length);
    return desc != NULL && length > 0 && (desc[0] == 'J' || desc[0] == 'D');
}

static bool as_array(SmValue value, SmArray **out)
{
    if (value.tag != SM_VALUE_REF || !sm_ref_is_array(value.as.ref)) {
        return false;
    }
    *out = (SmArray *)value.as.ref;
    return true;
}

static bool as_object(SmValue value, SmObject **out)
{
    if (value.tag != SM_VALUE_REF || !sm_ref_is_object(value.as.ref)) {
        return false;
    }
    *out = (SmObject *)value.as.ref;
    return true;
}

static bool array_kind_from_atype(uint8_t atype, SmArrayKind *out)
{
    switch (atype) {
    case 4:
        *out = SM_ARRAY_BOOLEAN;
        return true;
    case 5:
        *out = SM_ARRAY_CHAR;
        return true;
    case 6:
        *out = SM_ARRAY_FLOAT;
        return true;
    case 7:
        *out = SM_ARRAY_DOUBLE;
        return true;
    case 8:
        *out = SM_ARRAY_BYTE;
        return true;
    case 9:
        *out = SM_ARRAY_SHORT;
        return true;
    case 10:
        *out = SM_ARRAY_INT;
        return true;
    case 11:
        *out = SM_ARRAY_LONG;
        return true;
    default:
        return false;
    }
}

static bool array_index_ok(SmArray *array, int32_t index)
{
    return index >= 0 && (uint32_t)index < array->length;
}

static bool array_descriptor_shape(const uint8_t *name, uint16_t length,
                                   int *dimensions, SmArrayKind *leaf_kind,
                                   const CfClass **component,
                                   const SmClassRegistry *classes)
{
    if (name == NULL || dimensions == NULL || leaf_kind == NULL ||
        component == NULL || length < 2) {
        return false;
    }
    uint16_t start = 0;
    while (start < length && name[start] == '[') {
        start++;
    }
    if (start == 0 || start > 255 || start >= length) {
        return false;
    }
    *dimensions = start;
    *component = NULL;
    uint16_t rest = (uint16_t)(length - start);
    if (rest == 1) {
        switch (name[start]) {
        case 'Z':
            *leaf_kind = SM_ARRAY_BOOLEAN;
            return true;
        case 'B':
            *leaf_kind = SM_ARRAY_BYTE;
            return true;
        case 'C':
            *leaf_kind = SM_ARRAY_CHAR;
            return true;
        case 'S':
            *leaf_kind = SM_ARRAY_SHORT;
            return true;
        case 'I':
            *leaf_kind = SM_ARRAY_INT;
            return true;
        case 'J':
            *leaf_kind = SM_ARRAY_LONG;
            return true;
        case 'F':
            *leaf_kind = SM_ARRAY_FLOAT;
            return true;
        case 'D':
            *leaf_kind = SM_ARRAY_DOUBLE;
            return true;
        default:
            return false;
        }
    }
    if (name[start] == 'L' && name[length - 1] == ';' && rest >= 3) {
        *leaf_kind = SM_ARRAY_REF;
        *component = sm_class_registry_find(
            classes, name + start + 1, (uint16_t)(rest - 2));
        return true;
    }
    return false;
}

static int32_t double_to_int32(double value)
{
    if (isnan(value)) {
        return 0;
    }
    if (value >= 2147483648.0) {
        return INT32_MAX;
    }
    if (value <= -2147483648.0) {
        return INT32_MIN;
    }
    return (int32_t)value;
}

static int64_t double_to_int64(double value)
{
    if (isnan(value)) {
        return 0;
    }
    if (value >= 9223372036854775808.0) {
        return INT64_MAX;
    }
    if (value <= -9223372036854775808.0) {
        return INT64_MIN;
    }
    return (int64_t)value;
}

static int32_t float_compare(float a, float b, bool nan_greater)
{
    if (isnan(a) || isnan(b)) {
        return nan_greater ? 1 : -1;
    }
    return a < b ? -1 : a > b ? 1 : 0;
}

static int32_t double_compare(double a, double b, bool nan_greater)
{
    if (isnan(a) || isnan(b)) {
        return nan_greater ? 1 : -1;
    }
    return a < b ? -1 : a > b ? 1 : 0;
}

static bool name_is_java_lang_object(const uint8_t *name, uint16_t length)
{
    return name != NULL && length == 16 &&
           memcmp(name, "java/lang/Object", 16) == 0;
}

static bool array_is_assignable(const SmArray *array, const uint8_t *target,
                                uint16_t target_length,
                                const SmClassRegistry *classes)
{
    if (array == NULL || target == NULL) {
        return false;
    }
    if (name_is_java_lang_object(target, target_length)) {
        return true;
    }
    if (target_length < 2 || target[0] != '[') {
        return false;
    }
    if (target[1] == '[') {
        /* Multi-dimensional reference array ([[C, [[I, [[Lfoo; ...).  The
         * runtime keeps an array-of-references but has no array class object
         * for the component, so compare the shape recursively through the
         * elements.  Null elements are compatible; an empty array has no
         * evidence against the cast. */
        if (array->element_kind != SM_ARRAY_REF) {
            return false;
        }
        for (uint32_t i = 0; i < array->length; i++) {
            SmValue element = array->elements[i];
            if (element.tag != SM_VALUE_REF || element.as.ref == NULL) {
                continue;
            }
            SmArray *child = NULL;
            if (!as_array(element, &child) ||
                !array_is_assignable(child, target + 1,
                                    (uint16_t)(target_length - 1), classes)) {
                return false;
            }
        }
        return true;
    }
    if (target_length == 2) {
        SmArrayKind expected;
        switch (target[1]) {
        case 'Z':
            expected = SM_ARRAY_BOOLEAN;
            break;
        case 'B':
            expected = SM_ARRAY_BYTE;
            break;
        case 'C':
            expected = SM_ARRAY_CHAR;
            break;
        case 'S':
            expected = SM_ARRAY_SHORT;
            break;
        case 'I':
            expected = SM_ARRAY_INT;
            break;
        case 'J':
            expected = SM_ARRAY_LONG;
            break;
        case 'F':
            expected = SM_ARRAY_FLOAT;
            break;
        case 'D':
            expected = SM_ARRAY_DOUBLE;
            break;
        default:
            return false;
        }
        return array->element_kind == expected;
    }
    if (target_length >= 3 && target[1] == 'L' &&
        target[target_length - 1] == ';' &&
        array->element_kind == SM_ARRAY_REF && array->component_class != NULL) {
        const uint8_t *component = target + 2;
        uint16_t component_length = (uint16_t)(target_length - 3);
        if (name_is_java_lang_object(component, component_length)) {
            return true;
        }
        const CfClass *target_component =
            sm_class_registry_find(classes, component, component_length);
        return target_component != NULL &&
               sm_class_is_assignable(classes, target_component,
                                      array->component_class);
    }
    return false;
}

static bool ref_is_assignable(const SmClassRegistry *classes, SmValue value,
                              const uint8_t *target, uint16_t target_length)
{
    if (value.tag != SM_VALUE_REF || value.as.ref == NULL) {
        return true;
    }
    SmObject *object;
    if (as_object(value, &object)) {
        if (name_is_java_lang_object(target, target_length)) {
            return true;
        }
        const CfClass *target_class =
            sm_class_registry_find(classes, target, target_length);
        return target_class != NULL &&
               sm_class_is_assignable(classes, target_class, object->clazz);
    }
    SmArray *array;
    if (as_array(value, &array)) {
        return array_is_assignable(array, target, target_length, classes);
    }
    return false;
}

/* Pops invocation arguments (right-to-left) into their local-variable slots.
 * base_slot is 0 for static calls and 1 when slot 0 holds the receiver. */
static bool pop_call_arguments(SmFrame *frame, const SmMethodDescriptor *desc,
                               int base_slot, SmValue *args, int *out_slots)
{
    if (frame == NULL || desc == NULL || args == NULL || out_slots == NULL) {
        return false;
    }
    int offsets[SM_MAX_PARAMS];
    int slot = base_slot;
    for (int i = 0; i < desc->param_count; i++) {
        offsets[i] = slot;
        slot += desc->param_wide[i] ? 2 : 1;
    }

    memset(args, 0, (size_t)slot * sizeof(*args));
    for (int i = desc->param_count - 1; i >= 0; i--) {
        SmValue value;
        if (desc->param_wide[i]) {
            if (!sm_frame_pop_wide(frame, &value) ||
                !sm_value_is_wide(value)) {
                return false;
            }
        } else {
            if (!sm_frame_pop(frame, &value) || sm_value_is_wide(value)) {
                return false;
            }
        }
        args[offsets[i]] = value;
        if (desc->param_wide[i]) {
            args[offsets[i] + 1] = sm_value_void();
        }
    }
    *out_slots = slot;
    return true;
}

static bool find_exception_handler(const CfClass *clazz, const CfCode *code,
                                   uint32_t throw_pc, SmValue exception,
                                   const SmClassRegistry *classes,
                                   uint16_t *handler_pc)
{
    if (clazz == NULL || code == NULL || handler_pc == NULL ||
        exception.tag != SM_VALUE_REF) {
        return false;
    }
    SmObject *object = NULL;
    (void)as_object(exception, &object);
    for (uint16_t i = 0; i < code->exception_table_length; i++) {
        CfException entry;
        if (!cf_code_exception(code, i, &entry)) {
            return false;
        }
        if (throw_pc < entry.start_pc || throw_pc >= entry.end_pc) {
            continue;
        }
        if (entry.catch_type == 0) {
            *handler_pc = entry.handler_pc;
            return true;
        }
        if (object == NULL) {
            continue;
        }
        uint16_t name_length = 0;
        const uint8_t *name =
            cf_class_name(clazz, entry.catch_type, &name_length);
        if (name == NULL) {
            continue;
        }
        const CfClass *catch_class =
            sm_class_registry_find(classes, name, name_length);
        if (catch_class != NULL &&
            sm_class_is_assignable(classes, catch_class, object->clazz)) {
            *handler_pc = entry.handler_pc;
            return true;
        }
    }
    return false;
}

static bool try_handle_exception(SmFrame *frame, const CfClass *clazz,
                                 const CfCode *code, uint32_t op_pc,
                                 SmValue exception,
                                 const SmClassRegistry *classes,
                                 uint32_t *handler_pc)
{
    uint16_t found = 0;
    if (!find_exception_handler(clazz, code, op_pc, exception, classes,
                                &found)) {
        return false;
    }
    sm_frame_clear_stack(frame);
    if (!sm_frame_push(frame, exception)) {
        return false;
    }
    *handler_pc = found;
    return true;
}

SmInterpResult sm_ensure_class_initialized(SmVm *vm, const CfClass *clazz)
{
    SmInterpResult result;
    memset(&result, 0, sizeof(result));
    result.status = SM_INTERP_OK;
    result.value = sm_value_void();
    if (vm == NULL || clazz == NULL) {
        result.status = SM_INTERP_ARGUMENT;
        (void)snprintf(result.message, sizeof(result.message),
                       "class initialization without class/vm");
        return result;
    }

    const CfClass *super = sm_class_registry_super(&vm->classes, clazz);
    if (super != NULL) {
        result = sm_ensure_class_initialized(vm, super);
        if (result.status != SM_INTERP_OK) {
            return result;
        }
    }

    SmClassState *state = sm_heap_class_state(&vm->heap, clazz);
    if (state == NULL) {
        result.status = SM_INTERP_ALLOC;
        (void)snprintf(result.message, sizeof(result.message),
                       "cannot allocate class state");
        return result;
    }
    if (state->initialized || state->initializing) {
        return result;
    }
    state->initializing = true;
    int clinit = cf_find_method(clazz, "<clinit>", "()V");
    if (clinit >= 0) {
        result = sm_interpret(vm, clazz, (uint16_t)clinit, NULL, 0);
        if (result.status != SM_INTERP_OK) {
            state->initializing = false;
            return result;
        }
    }
    state->initialized = true;
    state->initializing = false;
    return result;
}

static SmInterpResult interp_depth(SmVm *vm, const CfClass *clazz,
                                   uint16_t method_index, const SmValue *args,
                                   int arg_count, int depth);

SmInterpResult sm_interpret(SmVm *vm, const CfClass *clazz,
                            uint16_t method_index, const SmValue *args,
                            int arg_count)
{
    SmInterpResult result;
    memset(&result, 0, sizeof(result));
    if (!sm_sched_enter(vm)) {
        result.status = SM_INTERP_STOPPED;
        (void)snprintf(result.message, sizeof(result.message),
                       "VM stopped");
        return result;
    }
    result = interp_depth(vm, clazz, method_index, args, arg_count, 0);
    sm_sched_leave(vm);
    return result;
}

static SmInterpResult interp_run(SmVm *vm, const CfClass *clazz,
                                 uint16_t method_index, const SmValue *args,
                                 int arg_count, int depth);

/* ACC_SYNCHRONIZED instance methods take the receiver's monitor for the whole
 * call (JVMS 2.11.10).  Static synchronized methods would need a class
 * monitor; no guest jar exercises them, so they run without the implicit
 * lock (registered deviation). */
static SmInterpResult interp_depth(SmVm *vm, const CfClass *clazz,
                                   uint16_t method_index, const SmValue *args,
                                   int arg_count, int depth)
{
    void *monitor = NULL;
    bool synchronized = false;
    if (clazz != NULL && method_index < clazz->methods_count) {
        const CfMember *method = &clazz->methods[method_index];
        if ((method->access_flags & 0x0020u) != 0 &&
            (method->access_flags & 0x0008u) == 0 && arg_count > 0 &&
            args != NULL && args[0].tag == SM_VALUE_REF &&
            args[0].as.ref != NULL) {
            monitor = args[0].as.ref;
            synchronized = true;
        }
    }
    if (synchronized && !sm_sched_monitor_enter(vm, monitor)) {
        SmInterpResult stopped;
        memset(&stopped, 0, sizeof(stopped));
        stopped.status = SM_INTERP_STOPPED;
        stopped.value = sm_value_void();
        (void)snprintf(stopped.message, sizeof(stopped.message),
                       "VM stopped");
        return stopped;
    }
    SmInterpResult result =
        interp_run(vm, clazz, method_index, args, arg_count, depth);
    if (synchronized) {
        (void)sm_sched_monitor_exit(vm, monitor);
    }
    return result;
}

static SmInterpResult interp_run(SmVm *vm, const CfClass *clazz,
                                 uint16_t method_index, const SmValue *args,
                                 int arg_count, int depth)
{
    SmHeap *heap = vm == NULL ? NULL : &vm->heap;
    SmClassRegistry *classes = vm == NULL ? NULL : &vm->classes;
    SmInterpResult result;
    memset(&result, 0, sizeof(result));
    result.status = SM_INTERP_OK;
    result.value = sm_value_void();

    if (clazz == NULL || depth > SM_MAX_CALL_DEPTH) {
        result.status = depth > SM_MAX_CALL_DEPTH ? SM_INTERP_DEPTH
                                                  : SM_INTERP_ARGUMENT;
        (void)snprintf(result.message, sizeof(result.message),
                       depth > SM_MAX_CALL_DEPTH ? "call depth exceeded"
                                                 : "null class");
        return result;
    }

    if (getenv("SHARME_TRACE") != NULL &&
        strstr(getenv("SHARME_TRACE"), "call") != NULL &&
        method_index < clazz->methods_count) {
        const char *trace = getenv("SHARME_TRACE");
        const char *filter = strstr(trace, "call:");
        uint16_t owner_length = 0;
        uint16_t name_length = 0;
        uint16_t descriptor_length = 0;
        const uint8_t *owner =
            cf_class_name(clazz, clazz->this_class, &owner_length);
        bool trace_it = true;
        if (filter != NULL && owner != NULL) {
            filter += 5;
            size_t filter_length = strcspn(filter, ",");
            trace_it = filter_length == 0 ||
                       (owner_length >= filter_length &&
                        memcmp(owner, filter, filter_length) == 0);
        }
        if (trace_it) {
            const uint8_t *name = cf_member_name(
                clazz, &clazz->methods[method_index], &name_length);
            const uint8_t *descriptor = cf_member_descriptor(
                clazz, &clazz->methods[method_index], &descriptor_length);
            fprintf(stderr, "call %.*s.%.*s%.*s\n", (int)owner_length,
                    owner != NULL ? (const char *)owner : "?",
                    (int)name_length, name != NULL ? (const char *)name : "?",
                    (int)descriptor_length,
                    descriptor != NULL ? (const char *)descriptor : "?");
            fflush(stderr);
        }
    }
    CfCode code;
    if (!cf_method_code(clazz, method_index, &code)) {
        if (vm != NULL && method_index < clazz->methods_count) {
            const CfMember *method = &clazz->methods[method_index];
            uint16_t owner_length = 0;
            uint16_t name_length = 0;
            uint16_t descriptor_length = 0;
            const uint8_t *name =
                cf_member_name(clazz, method, &name_length);
            const uint8_t *descriptor =
                cf_member_descriptor(clazz, method, &descriptor_length);
            const SmNativeEntry *native = NULL;
            const CfClass *native_owner = clazz;
            for (int owner_depth = 0;
                 native_owner != NULL && owner_depth < 32;
                 owner_depth++) {
                owner_length = 0;
                const uint8_t *owner = cf_class_name(
                    native_owner, native_owner->this_class, &owner_length);
                native = sm_native_registry_find(
                    &vm->natives, owner, owner_length, name, name_length,
                    descriptor, descriptor_length);
                if (native != NULL) {
                    break;
                }
                native_owner =
                    sm_class_registry_super(classes, native_owner);
            }
            if (native != NULL) {
                if (arg_count < 0 || (arg_count > 0 && args == NULL)) {
                    result.status = SM_INTERP_ARGUMENT;
                    (void)snprintf(result.message, sizeof(result.message),
                                   "bad native argument slots %d",
                                   arg_count);
                    return result;
                }
                SmValue native_value = sm_value_void();
                if (!native->fn(vm, clazz, args, arg_count, &native_value,
                                result.message, sizeof(result.message))) {
                    if (vm->has_pending_exception) {
                        result.status = SM_INTERP_EXCEPTION;
                        result.value = vm->pending_exception;
                        const char *trace = getenv("SHARME_TRACE");
                        if (trace != NULL && strstr(trace, "throw") != NULL) {
                            uint16_t no_len = 0;
                            uint16_t exc_len = 0;
                            const uint8_t *no_name = cf_class_name(
                                native_owner, native_owner->this_class,
                                &no_len);
                            const uint8_t *exc_name = NULL;
                            if (result.value.tag == SM_VALUE_REF &&
                                result.value.as.ref != NULL &&
                                sm_ref_is_object(result.value.as.ref)) {
                                const SmObject *exc =
                                    (const SmObject *)result.value.as.ref;
                                exc_name = cf_class_name(
                                    exc->clazz, exc->clazz->this_class,
                                    &exc_len);
                            }
                            fprintf(stderr,
                                    "j2me: trace: native %.*s.%.*s%.*s "
                                    "threw %.*s\n",
                                    (int)no_len,
                                    no_name != NULL ? (const char *)no_name
                                                    : "?",
                                    (int)name_length,
                                    name != NULL ? (const char *)name : "?",
                                    (int)descriptor_length,
                                    descriptor != NULL
                                        ? (const char *)descriptor
                                        : "?",
                                    (int)exc_len,
                                    exc_name != NULL
                                        ? (const char *)exc_name
                                        : "?");
                            fflush(stderr);
                        }
                        sm_vm_clear_pending_exception(vm);
                    } else {
                        result.status = SM_INTERP_NATIVE;
                    }
                    return result;
                }
                result.status = SM_INTERP_OK;
                result.value = native_value;
                return result;
            }
        }
        result.status = SM_INTERP_NO_CODE;
        if (vm != NULL && method_index < clazz->methods_count) {
            uint16_t name_length = 0;
            uint16_t descriptor_length = 0;
            const uint8_t *name = cf_member_name(
                clazz, &clazz->methods[method_index], &name_length);
            const uint8_t *descriptor = cf_member_descriptor(
                clazz, &clazz->methods[method_index], &descriptor_length);
            (void)snprintf(result.message, sizeof(result.message),
                           "method #%u has no Code attribute: %.*s%.*s "
                           "flags=%04x",
                           method_index, (int)name_length,
                           name != NULL ? (const char *)name : "?",
                           (int)descriptor_length,
                           descriptor != NULL ? (const char *)descriptor : "?",
                           (unsigned)clazz->methods[method_index].access_flags);
        } else {
            (void)snprintf(result.message, sizeof(result.message),
                           "method #%u has no Code attribute", method_index);
        }
        return result;
    }

    SmFrame frame;
    sm_frame_init(&frame);
    if (!sm_frame_alloc(&frame, code.max_stack, code.max_locals)) {
        result.status = SM_INTERP_ALLOC;
        (void)snprintf(result.message, sizeof(result.message),
                       "cannot allocate frame");
        return result;
    }
    if (arg_count < 0 || arg_count > code.max_locals ||
        (arg_count > 0 && args == NULL)) {
        result.status = SM_INTERP_ARGUMENT;
        (void)snprintf(result.message, sizeof(result.message),
                       "bad argument slots %d (max_locals=%u)", arg_count,
                       code.max_locals);
        sm_frame_destroy(&frame);
        return result;
    }
    for (int i = 0; i < arg_count; i++) {
        if (!sm_frame_set_local(&frame, i, args[i])) {
            result.status = SM_INTERP_ARGUMENT;
            (void)snprintf(result.message, sizeof(result.message),
                           "argument %d does not fit locals", i);
            sm_frame_destroy(&frame);
            return result;
        }
    }

    uint32_t pc = 0;
    uint32_t quantum = 0;
    while (pc < code.code_length) {
        uint32_t op_pc = pc;
        uint8_t op = code.code[pc++];

#define FAIL(st, ...)                                                         \
    do {                                                                       \
        result.status = (st);                                                  \
        result.pc = op_pc;                                                     \
        (void)snprintf(result.message, sizeof(result.message), __VA_ARGS__);   \
        sm_frame_destroy(&frame);                                              \
        return result;                                                         \
    } while (0)

#define NEED_U1(dst)                                                           \
    do {                                                                       \
        if (!rd_u1(code.code, code.code_length, &pc, &(dst))) {                \
            FAIL(SM_INTERP_BAD_CODE, "truncated operand at pc %u", op_pc);     \
        }                                                                      \
    } while (0)

#define NEED_S1(dst)                                                           \
    do {                                                                       \
        if (!rd_s1(code.code, code.code_length, &pc, &(dst))) {                \
            FAIL(SM_INTERP_BAD_CODE, "truncated operand at pc %u", op_pc);     \
        }                                                                      \
    } while (0)

#define NEED_U2(dst)                                                           \
    do {                                                                       \
        if (!rd_u2(code.code, code.code_length, &pc, &(dst))) {                \
            FAIL(SM_INTERP_BAD_CODE, "truncated operand at pc %u", op_pc);     \
        }                                                                      \
    } while (0)

#define NEED_S2(dst)                                                           \
    do {                                                                       \
        if (!rd_s2(code.code, code.code_length, &pc, &(dst))) {                \
            FAIL(SM_INTERP_BAD_CODE, "truncated operand at pc %u", op_pc);     \
        }                                                                      \
    } while (0)

#define NEED_S4(dst)                                                           \
    do {                                                                       \
        if (!rd_s4(code.code, code.code_length, &pc, &(dst))) {                \
            FAIL(SM_INTERP_BAD_CODE, "truncated operand at pc %u", op_pc);     \
        }                                                                      \
    } while (0)

#define PUSH_VALUE(v)                                                          \
    do {                                                                       \
        if (!sm_frame_push(&frame, (v))) {                                     \
            FAIL(SM_INTERP_STACK, "operand stack overflow at pc %u", op_pc);   \
        }                                                                      \
    } while (0)

#define PUSH_WIDE(v)                                                           \
    do {                                                                       \
        if (!sm_frame_push_wide(&frame, (v))) {                                \
            FAIL(SM_INTERP_STACK, "operand stack overflow at pc %u", op_pc);   \
        }                                                                      \
    } while (0)

#define POP_VALUE(v)                                                           \
    do {                                                                       \
        if (!sm_frame_pop(&frame, &(v))) {                                     \
            FAIL(SM_INTERP_STACK, "operand stack underflow at pc %u", op_pc);  \
        }                                                                      \
    } while (0)

#define POP_WIDE(v)                                                            \
    do {                                                                       \
        if (!sm_frame_pop_wide(&frame, &(v))) {                                \
            FAIL(SM_INTERP_STACK, "operand stack underflow at pc %u", op_pc);  \
        }                                                                      \
        if (!sm_value_is_wide(v)) {                                            \
            FAIL(SM_INTERP_BAD_CODE, "expected wide value at pc %u", op_pc);   \
        }                                                                      \
    } while (0)

#define POP_INT(v)                                                             \
    do {                                                                       \
        POP_VALUE(v);                                                          \
        if ((v).tag != SM_VALUE_INT) {                                         \
            FAIL(SM_INTERP_BAD_CODE, "expected int at pc %u", op_pc);          \
        }                                                                      \
    } while (0)

#define POP_REF(v)                                                             \
    do {                                                                       \
        POP_VALUE(v);                                                          \
        if ((v).tag != SM_VALUE_REF) {                                         \
            FAIL(SM_INTERP_BAD_CODE, "expected ref at pc %u", op_pc);          \
        }                                                                      \
    } while (0)

#define POP_LONG(v)                                                            \
    do {                                                                       \
        POP_WIDE(v);                                                           \
        if ((v).tag != SM_VALUE_LONG) {                                        \
            FAIL(SM_INTERP_BAD_CODE, "expected long at pc %u", op_pc);         \
        }                                                                      \
    } while (0)

#define POP_FLOAT(v)                                                           \
    do {                                                                       \
        POP_VALUE(v);                                                          \
        if ((v).tag != SM_VALUE_FLOAT) {                                       \
            FAIL(SM_INTERP_BAD_CODE, "expected float at pc %u", op_pc);        \
        }                                                                      \
    } while (0)

#define POP_DOUBLE(v)                                                          \
    do {                                                                       \
        POP_WIDE(v);                                                           \
        if ((v).tag != SM_VALUE_DOUBLE) {                                      \
            FAIL(SM_INTERP_BAD_CODE, "expected double at pc %u", op_pc);       \
        }                                                                      \
    } while (0)

#define DO_BRANCH(offset)                                                      \
    do {                                                                       \
        if (!branch_to(op_pc, (offset), code.code_length, &pc)) {              \
            FAIL(SM_INTERP_BAD_CODE, "bad branch at pc %u", op_pc);            \
        }                                                                      \
    } while (0)

#define RAISE_JAVA(class_name)                                                 \
    do {                                                                       \
        SmValue raise_value;                                                   \
        if (vm == NULL ||                                                      \
            !sm_vm_new_exception(vm, (class_name), &raise_value)) {            \
            FAIL(SM_INTERP_ALLOC, "cannot create %s", (class_name));           \
        }                                                                      \
        if (getenv("SHARME_TRACE") != NULL &&                                  \
            strstr(getenv("SHARME_TRACE"), "throw") != NULL) {                 \
            uint16_t trace_owner_length = 0;                                   \
            uint16_t trace_name_length = 0;                                    \
            uint16_t trace_desc_length = 0;                                    \
            const uint8_t *trace_owner = cf_class_name(                        \
                clazz, clazz->this_class, &trace_owner_length);                \
            const uint8_t *trace_name = cf_member_name(                        \
                clazz, &clazz->methods[method_index], &trace_name_length);     \
            const uint8_t *trace_desc = cf_member_descriptor(                  \
                clazz, &clazz->methods[method_index], &trace_desc_length);     \
            fprintf(stderr,                                                    \
                    "j2me: trace: throw %s at %.*s.%.*s%.*s pc=%u\n",       \
                    (class_name), (int)trace_owner_length,                     \
                    trace_owner != NULL ? (const char *)trace_owner : "?",     \
                    (int)trace_name_length,                                    \
                    trace_name != NULL ? (const char *)trace_name : "?",       \
                    (int)trace_desc_length,                                    \
                    trace_desc != NULL ? (const char *)trace_desc : "?",       \
                    op_pc);                                                    \
            fflush(stderr);                                                    \
        }                                                                      \
        uint32_t raise_handler = 0;                                            \
        if (try_handle_exception(&frame, clazz, &code, op_pc, raise_value,     \
                                 classes, &raise_handler)) {                   \
            pc = raise_handler;                                                \
            goto raise_handled;                                                \
        }                                                                      \
        sm_frame_destroy(&frame);                                              \
        result.status = SM_INTERP_EXCEPTION;                                   \
        result.value = raise_value;                                            \
        return result;                                                         \
    } while (0)

        if (++quantum >= 4096u) {
            quantum = 0;
            if (sm_sched_stopping(vm)) {
                result.status = SM_INTERP_STOPPED;
                result.pc = op_pc;
                (void)snprintf(result.message, sizeof(result.message),
                               "VM stopped at pc %u", op_pc);
                sm_frame_destroy(&frame);
                return result;
            }
            sm_sched_yield(vm);
        }

        switch (op) {
        case SM_OP_NOP:
            break;

        case SM_OP_ACONST_NULL:
            PUSH_VALUE(sm_value_ref(NULL));
            break;

        case SM_OP_ICONST_M1:
            PUSH_VALUE(sm_value_int(-1));
            break;
        case SM_OP_ICONST0:
            PUSH_VALUE(sm_value_int(0));
            break;
        case SM_OP_ICONST1:
            PUSH_VALUE(sm_value_int(1));
            break;
        case SM_OP_ICONST2:
            PUSH_VALUE(sm_value_int(2));
            break;
        case SM_OP_ICONST3:
            PUSH_VALUE(sm_value_int(3));
            break;
        case SM_OP_ICONST4:
            PUSH_VALUE(sm_value_int(4));
            break;
        case SM_OP_ICONST5:
            PUSH_VALUE(sm_value_int(5));
            break;

        case SM_OP_LCONST0:
            PUSH_WIDE(sm_value_long(0));
            break;
        case SM_OP_LCONST1:
            PUSH_WIDE(sm_value_long(1));
            break;
        case SM_OP_FCONST0:
            PUSH_VALUE(sm_value_float(0.0f));
            break;
        case SM_OP_FCONST1:
            PUSH_VALUE(sm_value_float(1.0f));
            break;
        case SM_OP_FCONST2:
            PUSH_VALUE(sm_value_float(2.0f));
            break;
        case SM_OP_DCONST0:
            PUSH_WIDE(sm_value_double(0.0));
            break;
        case SM_OP_DCONST1:
            PUSH_WIDE(sm_value_double(1.0));
            break;

        case SM_OP_BIPUSH: {
            int8_t value = 0;
            NEED_S1(value);
            PUSH_VALUE(sm_value_int(value));
            break;
        }
        case SM_OP_SIPUSH: {
            int16_t value = 0;
            NEED_S2(value);
            PUSH_VALUE(sm_value_int(value));
            break;
        }
        case SM_OP_LDC:
        case SM_OP_LDC_W: {
            uint16_t index = 0;
            if (op == SM_OP_LDC) {
                uint8_t small = 0;
                NEED_U1(small);
                index = small;
            } else {
                NEED_U2(index);
            }
            int32_t iv = 0;
            float fv = 0.0f;
            const CfCpEntry *constant = cf_cp(clazz, index);
            if (cf_int_constant(clazz, index, &iv)) {
                PUSH_VALUE(sm_value_int(iv));
            } else if (cf_float_constant(clazz, index, &fv)) {
                PUSH_VALUE(sm_value_float(fv));
            } else if (constant != NULL &&
                       constant->tag == CF_CP_STRING) {
                uint16_t text_length = 0;
                const uint8_t *text =
                    cf_utf8(clazz, constant->u.single.index, &text_length);
                SmValue string_value;
                if (vm == NULL || text == NULL ||
                    !sm_vm_intern_string(vm, text, text_length,
                                         &string_value)) {
                    FAIL(SM_INTERP_ALLOC, "cannot create string constant");
                }
                PUSH_VALUE(string_value);
            } else if (constant != NULL && constant->tag == CF_CP_CLASS) {
                uint16_t name_length = 0;
                const uint8_t *name =
                    cf_utf8(clazz, constant->u.single.index, &name_length);
                char internal[512];
                SmValue class_value;
                if (vm == NULL || name == NULL ||
                    name_length >= sizeof(internal)) {
                    FAIL(SM_INTERP_BAD_CODE, "invalid class constant");
                }
                memcpy(internal, name, name_length);
                internal[name_length] = '\0';
                if (!sm_builtins_class_literal(vm, internal, &class_value)) {
                    FAIL(SM_INTERP_ALLOC, "cannot create class constant");
                }
                PUSH_VALUE(class_value);
            } else {
                FAIL(SM_INTERP_UNSUPPORTED,
                     "ldc constant #%u is not int/float/string/class", index);
            }
            break;
        }
        case SM_OP_LDC2_W: {
            uint16_t index = 0;
            NEED_U2(index);
            int64_t lv = 0;
            double dv = 0.0;
            if (cf_long_constant(clazz, index, &lv)) {
                PUSH_WIDE(sm_value_long(lv));
            } else if (cf_double_constant(clazz, index, &dv)) {
                PUSH_WIDE(sm_value_double(dv));
            } else {
                FAIL(SM_INTERP_UNSUPPORTED,
                     "ldc2_w constant #%u is not long/double", index);
            }
            break;
        }

        case SM_OP_ILOAD:
        case SM_OP_LLOAD:
        case SM_OP_FLOAD:
        case SM_OP_DLOAD:
        case SM_OP_ALOAD: {
            uint8_t index = 0;
            NEED_U1(index);
            SmValue value;
            if (op == SM_OP_LLOAD || op == SM_OP_DLOAD) {
                if (!sm_frame_get_local_wide(&frame, index, &value)) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "wide local %u out of range at pc %u", index, op_pc);
                }
                PUSH_WIDE(value);
            } else {
                if (!sm_frame_get_local(&frame, index, &value)) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "local %u out of range at pc %u", index, op_pc);
                }
                PUSH_VALUE(value);
            }
            break;
        }
        case SM_OP_ILOAD0:
        case SM_OP_ILOAD1:
        case SM_OP_ILOAD2:
        case SM_OP_ILOAD3:
        case SM_OP_LLOAD0:
        case SM_OP_LLOAD1:
        case SM_OP_LLOAD2:
        case SM_OP_LLOAD3:
        case SM_OP_FLOAD0:
        case SM_OP_FLOAD1:
        case SM_OP_FLOAD2:
        case SM_OP_FLOAD3:
        case SM_OP_DLOAD0:
        case SM_OP_DLOAD1:
        case SM_OP_DLOAD2:
        case SM_OP_DLOAD3:
        case SM_OP_ALOAD0:
        case SM_OP_ALOAD1:
        case SM_OP_ALOAD2:
        case SM_OP_ALOAD3: {
            int index;
            bool wide = false;
            if (op >= SM_OP_ALOAD0) {
                index = op - SM_OP_ALOAD0;
            } else if (op >= SM_OP_DLOAD0) {
                index = op - SM_OP_DLOAD0;
                wide = true;
            } else if (op >= SM_OP_FLOAD0) {
                index = op - SM_OP_FLOAD0;
            } else if (op >= SM_OP_LLOAD0) {
                index = op - SM_OP_LLOAD0;
                wide = true;
            } else {
                index = op - SM_OP_ILOAD0;
            }
            SmValue value;
            if (wide) {
                if (!sm_frame_get_local_wide(&frame, index, &value)) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "wide local %d out of range at pc %u", index,
                         op_pc);
                }
                PUSH_WIDE(value);
            } else {
                if (!sm_frame_get_local(&frame, index, &value)) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "local %d out of range at pc %u", index, op_pc);
                }
                PUSH_VALUE(value);
            }
            break;
        }

        case SM_OP_ISTORE:
        case SM_OP_LSTORE:
        case SM_OP_FSTORE:
        case SM_OP_DSTORE:
        case SM_OP_ASTORE: {
            uint8_t index = 0;
            NEED_U1(index);
            SmValue value;
            if (op == SM_OP_LSTORE || op == SM_OP_DSTORE) {
                POP_WIDE(value);
                if (!sm_frame_set_local_wide(&frame, index, value)) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "wide local %u out of range at pc %u", index, op_pc);
                }
            } else {
                POP_VALUE(value);
                if (!sm_frame_set_local(&frame, index, value)) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "local %u out of range at pc %u", index, op_pc);
                }
            }
            break;
        }
        case SM_OP_ISTORE0:
        case SM_OP_ISTORE1:
        case SM_OP_ISTORE2:
        case SM_OP_ISTORE3:
        case SM_OP_LSTORE0:
        case SM_OP_LSTORE1:
        case SM_OP_LSTORE2:
        case SM_OP_LSTORE3:
        case SM_OP_FSTORE0:
        case SM_OP_FSTORE1:
        case SM_OP_FSTORE2:
        case SM_OP_FSTORE3:
        case SM_OP_DSTORE0:
        case SM_OP_DSTORE1:
        case SM_OP_DSTORE2:
        case SM_OP_DSTORE3:
        case SM_OP_ASTORE0:
        case SM_OP_ASTORE1:
        case SM_OP_ASTORE2:
        case SM_OP_ASTORE3: {
            int index;
            bool wide = false;
            if (op >= SM_OP_ASTORE0) {
                index = op - SM_OP_ASTORE0;
            } else if (op >= SM_OP_DSTORE0) {
                index = op - SM_OP_DSTORE0;
                wide = true;
            } else if (op >= SM_OP_FSTORE0) {
                index = op - SM_OP_FSTORE0;
            } else if (op >= SM_OP_LSTORE0) {
                index = op - SM_OP_LSTORE0;
                wide = true;
            } else {
                index = op - SM_OP_ISTORE0;
            }
            SmValue value;
            if (wide) {
                POP_WIDE(value);
                if (!sm_frame_set_local_wide(&frame, index, value)) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "wide local %d out of range at pc %u", index,
                         op_pc);
                }
            } else {
                POP_VALUE(value);
                if (!sm_frame_set_local(&frame, index, value)) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "local %d out of range at pc %u", index, op_pc);
                }
            }
            break;
        }

        case SM_OP_WIDE: {
            uint8_t subop = 0;
            NEED_U1(subop);
            uint16_t index = 0;
            NEED_U2(index);
            SmValue value;
            if (subop == SM_OP_ILOAD || subop == SM_OP_FLOAD ||
                subop == SM_OP_ALOAD) {
                if (!sm_frame_get_local(&frame, index, &value)) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "wide local %u out of range at pc %u", index, op_pc);
                }
                PUSH_VALUE(value);
            } else if (subop == SM_OP_LLOAD || subop == SM_OP_DLOAD) {
                if (!sm_frame_get_local_wide(&frame, index, &value)) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "wide local %u out of range at pc %u", index, op_pc);
                }
                PUSH_WIDE(value);
            } else if (subop == SM_OP_ISTORE || subop == SM_OP_FSTORE ||
                       subop == SM_OP_ASTORE) {
                POP_VALUE(value);
                if (!sm_frame_set_local(&frame, index, value)) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "wide local %u out of range at pc %u", index, op_pc);
                }
            } else if (subop == SM_OP_LSTORE || subop == SM_OP_DSTORE) {
                POP_WIDE(value);
                if (!sm_frame_set_local_wide(&frame, index, value)) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "wide local %u out of range at pc %u", index, op_pc);
                }
            } else if (subop == SM_OP_IINC) {
                int16_t delta = 0;
                NEED_S2(delta);
                if (!sm_frame_get_local(&frame, index, &value) ||
                    value.tag != SM_VALUE_INT) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "wide iinc local %u is not int", index);
                }
                int32_t next =
                    (int32_t)((uint32_t)sm_value_as_int(value) +
                              (uint32_t)(int32_t)delta);
                frame.locals[index] = sm_value_int(next);
            } else {
                FAIL(SM_INTERP_UNSUPPORTED,
                     "wide opcode 0x%02x at pc %u", subop, op_pc);
            }
            break;
        }

        case SM_OP_IADD:
        case SM_OP_ISUB:
        case SM_OP_IMUL: {
            SmValue bv;
            SmValue av;
            POP_INT(bv);
            POP_INT(av);
            uint32_t a = (uint32_t)sm_value_as_int(av);
            uint32_t b = (uint32_t)sm_value_as_int(bv);
            uint32_t value = op == SM_OP_IADD ? a + b
                             : op == SM_OP_ISUB ? a - b
                                                : a * b;
            PUSH_VALUE(sm_value_int((int32_t)value));
            break;
        }
        case SM_OP_ISHL:
        case SM_OP_ISHR:
        case SM_OP_IUSHR: {
            SmValue count_value;
            SmValue av;
            POP_INT(count_value);
            POP_INT(av);
            uint32_t count =
                (uint32_t)sm_value_as_int(count_value) & 0x1fu;
            uint32_t a = (uint32_t)sm_value_as_int(av);
            if (op == SM_OP_ISHL) {
                PUSH_VALUE(sm_value_int((int32_t)(a << count)));
            } else if (op == SM_OP_ISHR) {
                PUSH_VALUE(sm_value_int(
                    (int32_t)((int32_t)a >> count)));
            } else {
                PUSH_VALUE(sm_value_int((int32_t)(a >> count)));
            }
            break;
        }
        case SM_OP_IAND:
        case SM_OP_IOR:
        case SM_OP_IXOR: {
            SmValue bv;
            SmValue av;
            POP_INT(bv);
            POP_INT(av);
            uint32_t a = (uint32_t)sm_value_as_int(av);
            uint32_t b = (uint32_t)sm_value_as_int(bv);
            uint32_t value = op == SM_OP_IAND ? (a & b)
                             : op == SM_OP_IOR ? (a | b)
                                               : (a ^ b);
            PUSH_VALUE(sm_value_int((int32_t)value));
            break;
        }
        case SM_OP_IDIV:
        case SM_OP_IREM: {
            SmValue bv;
            SmValue av;
            POP_INT(bv);
            POP_INT(av);
            int32_t b = sm_value_as_int(bv);
            int32_t a = sm_value_as_int(av);
            if (b == 0) {
                RAISE_JAVA("java/lang/ArithmeticException");
            }
            int32_t value;
            if (a == INT32_MIN && b == -1) {
                value = op == SM_OP_IDIV ? INT32_MIN : 0;
            } else {
                value = op == SM_OP_IDIV ? a / b : a % b;
            }
            PUSH_VALUE(sm_value_int(value));
            break;
        }
        case SM_OP_INEG: {
            SmValue av;
            POP_INT(av);
            PUSH_VALUE(sm_value_int((int32_t)(0u - (uint32_t)sm_value_as_int(av))));
            break;
        }
        case SM_OP_IINC: {
            uint8_t index = 0;
            int8_t delta = 0;
            NEED_U1(index);
            NEED_S1(delta);
            SmValue value;
            if (!sm_frame_get_local(&frame, index, &value) ||
                value.tag != SM_VALUE_INT) {
                FAIL(SM_INTERP_BAD_CODE, "iinc local %u is not int", index);
            }
            int32_t next = (int32_t)((uint32_t)sm_value_as_int(value) +
                                     (uint32_t)(int32_t)delta);
            frame.locals[index] = sm_value_int(next);
            break;
        }
        case SM_OP_LADD:
        case SM_OP_LSUB:
        case SM_OP_LMUL:
        case SM_OP_LAND:
        case SM_OP_LOR:
        case SM_OP_LXOR: {
            SmValue bv;
            SmValue av;
            POP_LONG(bv);
            POP_LONG(av);
            uint64_t a = (uint64_t)sm_value_as_long(av);
            uint64_t b = (uint64_t)sm_value_as_long(bv);
            uint64_t value;
            if (op == SM_OP_LADD) {
                value = a + b;
            } else if (op == SM_OP_LSUB) {
                value = a - b;
            } else if (op == SM_OP_LMUL) {
                value = a * b;
            } else if (op == SM_OP_LAND) {
                value = a & b;
            } else if (op == SM_OP_LOR) {
                value = a | b;
            } else {
                value = a ^ b;
            }
            PUSH_WIDE(sm_value_long((int64_t)value));
            break;
        }
        case SM_OP_LDIV:
        case SM_OP_LREM: {
            SmValue bv;
            SmValue av;
            POP_LONG(bv);
            POP_LONG(av);
            int64_t b = sm_value_as_long(bv);
            int64_t a = sm_value_as_long(av);
            if (b == 0) {
                RAISE_JAVA("java/lang/ArithmeticException");
            }
            int64_t value;
            if (a == INT64_MIN && b == -1) {
                value = op == SM_OP_LDIV ? INT64_MIN : 0;
            } else {
                value = op == SM_OP_LDIV ? a / b : a % b;
            }
            PUSH_WIDE(sm_value_long(value));
            break;
        }
        case SM_OP_LNEG: {
            SmValue av;
            POP_LONG(av);
            PUSH_WIDE(sm_value_long(
                (int64_t)(0ull - (uint64_t)sm_value_as_long(av))));
            break;
        }
        case SM_OP_LSHL:
        case SM_OP_LSHR:
        case SM_OP_LUSHR: {
            SmValue count_value;
            SmValue av;
            POP_INT(count_value);
            POP_LONG(av);
            uint32_t count = (uint32_t)sm_value_as_int(count_value) & 0x3fu;
            int64_t a = sm_value_as_long(av);
            int64_t value;
            if (op == SM_OP_LSHL) {
                value = (int64_t)((uint64_t)a << count);
            } else if (op == SM_OP_LSHR) {
                value = a >> count;
            } else {
                value = (int64_t)((uint64_t)a >> count);
            }
            PUSH_WIDE(sm_value_long(value));
            break;
        }
        case SM_OP_LCMP: {
            SmValue bv;
            SmValue av;
            POP_LONG(bv);
            POP_LONG(av);
            int64_t a = sm_value_as_long(av);
            int64_t b = sm_value_as_long(bv);
            PUSH_VALUE(sm_value_int(a < b ? -1 : a > b ? 1 : 0));
            break;
        }

        case SM_OP_FADD:
        case SM_OP_FSUB:
        case SM_OP_FMUL:
        case SM_OP_FDIV:
        case SM_OP_FREM: {
            SmValue bv;
            SmValue av;
            POP_FLOAT(bv);
            POP_FLOAT(av);
            float a = sm_value_as_float(av);
            float b = sm_value_as_float(bv);
            float value;
            if (op == SM_OP_FADD) {
                value = a + b;
            } else if (op == SM_OP_FSUB) {
                value = a - b;
            } else if (op == SM_OP_FMUL) {
                value = a * b;
            } else if (op == SM_OP_FDIV) {
                value = a / b;
            } else {
                value = fmodf(a, b);
            }
            PUSH_VALUE(sm_value_float(value));
            break;
        }
        case SM_OP_FNEG: {
            SmValue av;
            POP_FLOAT(av);
            PUSH_VALUE(sm_value_float(-sm_value_as_float(av)));
            break;
        }
        case SM_OP_FCMPL:
        case SM_OP_FCMPG: {
            SmValue bv;
            SmValue av;
            POP_FLOAT(bv);
            POP_FLOAT(av);
            PUSH_VALUE(sm_value_int(float_compare(
                sm_value_as_float(av), sm_value_as_float(bv),
                op == SM_OP_FCMPG)));
            break;
        }

        case SM_OP_DADD:
        case SM_OP_DSUB:
        case SM_OP_DMUL:
        case SM_OP_DDIV:
        case SM_OP_DREM: {
            SmValue bv;
            SmValue av;
            POP_DOUBLE(bv);
            POP_DOUBLE(av);
            double a = sm_value_as_double(av);
            double b = sm_value_as_double(bv);
            double value;
            if (op == SM_OP_DADD) {
                value = a + b;
            } else if (op == SM_OP_DSUB) {
                value = a - b;
            } else if (op == SM_OP_DMUL) {
                value = a * b;
            } else if (op == SM_OP_DDIV) {
                value = a / b;
            } else {
                value = fmod(a, b);
            }
            PUSH_WIDE(sm_value_double(value));
            break;
        }
        case SM_OP_DNEG: {
            SmValue av;
            POP_DOUBLE(av);
            PUSH_WIDE(sm_value_double(-sm_value_as_double(av)));
            break;
        }
        case SM_OP_DCMPL:
        case SM_OP_DCMPG: {
            SmValue bv;
            SmValue av;
            POP_DOUBLE(bv);
            POP_DOUBLE(av);
            PUSH_VALUE(sm_value_int(double_compare(
                sm_value_as_double(av), sm_value_as_double(bv),
                op == SM_OP_DCMPG)));
            break;
        }

        case SM_OP_I2L: {
            SmValue av;
            POP_INT(av);
            PUSH_WIDE(sm_value_long((int64_t)sm_value_as_int(av)));
            break;
        }
        case SM_OP_I2F: {
            SmValue av;
            POP_INT(av);
            PUSH_VALUE(sm_value_float((float)sm_value_as_int(av)));
            break;
        }
        case SM_OP_I2D: {
            SmValue av;
            POP_INT(av);
            PUSH_WIDE(sm_value_double((double)sm_value_as_int(av)));
            break;
        }
        case SM_OP_L2I: {
            SmValue av;
            POP_LONG(av);
            PUSH_VALUE(sm_value_int(
                (int32_t)(uint32_t)(uint64_t)sm_value_as_long(av)));
            break;
        }
        case SM_OP_L2F: {
            SmValue av;
            POP_LONG(av);
            PUSH_VALUE(sm_value_float((float)sm_value_as_long(av)));
            break;
        }
        case SM_OP_L2D: {
            SmValue av;
            POP_LONG(av);
            PUSH_WIDE(sm_value_double((double)sm_value_as_long(av)));
            break;
        }
        case SM_OP_F2I: {
            SmValue av;
            POP_FLOAT(av);
            PUSH_VALUE(sm_value_int(
                double_to_int32((double)sm_value_as_float(av))));
            break;
        }
        case SM_OP_F2L: {
            SmValue av;
            POP_FLOAT(av);
            PUSH_WIDE(sm_value_long(
                double_to_int64((double)sm_value_as_float(av))));
            break;
        }
        case SM_OP_F2D: {
            SmValue av;
            POP_FLOAT(av);
            PUSH_WIDE(
                sm_value_double((double)sm_value_as_float(av)));
            break;
        }
        case SM_OP_D2I: {
            SmValue av;
            POP_DOUBLE(av);
            PUSH_VALUE(sm_value_int(
                double_to_int32(sm_value_as_double(av))));
            break;
        }
        case SM_OP_D2L: {
            SmValue av;
            POP_DOUBLE(av);
            PUSH_WIDE(sm_value_long(
                double_to_int64(sm_value_as_double(av))));
            break;
        }
        case SM_OP_D2F: {
            SmValue av;
            POP_DOUBLE(av);
            PUSH_VALUE(sm_value_float(
                (float)sm_value_as_double(av)));
            break;
        }

        case SM_OP_I2B:
        case SM_OP_I2C:
        case SM_OP_I2S: {
            SmValue av;
            POP_INT(av);
            int32_t value = sm_value_as_int(av);
            if (op == SM_OP_I2B) {
                value = (int8_t)value;
            } else if (op == SM_OP_I2C) {
                value = (uint16_t)value;
            } else {
                value = (int16_t)value;
            }
            PUSH_VALUE(sm_value_int(value));
            break;
        }

        case SM_OP_POP: {
            SmValue value;
            POP_VALUE(value);
            if (sm_value_is_wide(value)) {
                FAIL(SM_INTERP_BAD_CODE, "pop of wide value at pc %u", op_pc);
            }
            break;
        }
        case SM_OP_POP2: {
            if (frame.sp > 0 && sm_value_is_wide(frame.stack[frame.sp - 1])) {
                SmValue value;
                POP_WIDE(value);
            } else {
                SmValue first;
                SmValue second;
                POP_VALUE(first);
                POP_VALUE(second);
            }
            break;
        }
        case SM_OP_DUP: {
            if (frame.sp <= 0) {
                FAIL(SM_INTERP_STACK, "operand stack underflow at pc %u", op_pc);
            }
            SmValue value = frame.stack[frame.sp - 1];
            if (sm_value_is_wide(value)) {
                FAIL(SM_INTERP_BAD_CODE, "dup of wide value at pc %u", op_pc);
            }
            PUSH_VALUE(value);
            break;
        }
        case SM_OP_SWAP: {
            if (frame.sp < 2) {
                FAIL(SM_INTERP_STACK, "operand stack underflow at pc %u", op_pc);
            }
            SmValue a = frame.stack[frame.sp - 1];
            SmValue b = frame.stack[frame.sp - 2];
            if (sm_value_is_wide(a) || sm_value_is_wide(b)) {
                FAIL(SM_INTERP_BAD_CODE, "swap of wide value at pc %u", op_pc);
            }
            frame.stack[frame.sp - 1] = b;
            frame.stack[frame.sp - 2] = a;
            break;
        }
        case SM_OP_DUP_X1: {
            if (frame.sp < 2) {
                FAIL(SM_INTERP_STACK, "operand stack underflow at pc %u", op_pc);
            }
            SmValue value1 = frame.stack[frame.sp - 1];
            SmValue value2 = frame.stack[frame.sp - 2];
            if (sm_value_is_wide(value1) || sm_value_is_wide(value2)) {
                FAIL(SM_INTERP_BAD_CODE, "dup_x1 of wide value at pc %u",
                     op_pc);
            }
            frame.stack[frame.sp - 2] = value1;
            frame.stack[frame.sp - 1] = value2;
            PUSH_VALUE(value1);
            break;
        }
        case SM_OP_DUP_X2: {
            if (frame.sp < 3) {
                FAIL(SM_INTERP_STACK, "operand stack underflow at pc %u", op_pc);
            }
            SmValue value1 = frame.stack[frame.sp - 1];
            if (sm_value_is_wide(value1)) {
                FAIL(SM_INTERP_BAD_CODE, "dup_x2 of wide top at pc %u",
                     op_pc);
            }
            if (sm_value_is_wide(frame.stack[frame.sp - 3]) &&
                frame.stack[frame.sp - 2].tag == SM_VALUE_VOID) {
                SmValue value2 = frame.stack[frame.sp - 3];
                frame.stack[frame.sp - 3] = value1;
                frame.stack[frame.sp - 2] = value2;
                frame.stack[frame.sp - 1] = sm_value_void();
                PUSH_VALUE(value1);
            } else if (!sm_value_is_wide(frame.stack[frame.sp - 3]) &&
                       !sm_value_is_wide(frame.stack[frame.sp - 2])) {
                SmValue value2 = frame.stack[frame.sp - 2];
                SmValue value3 = frame.stack[frame.sp - 3];
                frame.stack[frame.sp - 3] = value1;
                frame.stack[frame.sp - 2] = value3;
                frame.stack[frame.sp - 1] = value2;
                PUSH_VALUE(value1);
            } else {
                FAIL(SM_INTERP_BAD_CODE, "bad dup_x2 stack at pc %u", op_pc);
            }
            break;
        }
        case SM_OP_DUP2: {
            if (frame.sp < 2) {
                FAIL(SM_INTERP_STACK, "operand stack underflow at pc %u", op_pc);
            }
            if (sm_value_is_wide(frame.stack[frame.sp - 2]) &&
                frame.stack[frame.sp - 1].tag == SM_VALUE_VOID) {
                SmValue value = frame.stack[frame.sp - 2];
                PUSH_WIDE(value);
            } else if (!sm_value_is_wide(frame.stack[frame.sp - 2]) &&
                       !sm_value_is_wide(frame.stack[frame.sp - 1])) {
                SmValue value2 = frame.stack[frame.sp - 2];
                SmValue value1 = frame.stack[frame.sp - 1];
                PUSH_VALUE(value2);
                PUSH_VALUE(value1);
            } else {
                FAIL(SM_INTERP_BAD_CODE, "bad dup2 stack at pc %u", op_pc);
            }
            break;
        }
        case SM_OP_DUP2_X1: {
            if (frame.sp < 3) {
                FAIL(SM_INTERP_STACK, "operand stack underflow at pc %u", op_pc);
            }
            SmValue value1 = frame.stack[frame.sp - 1];
            if (sm_value_is_wide(value1)) {
                FAIL(SM_INTERP_BAD_CODE, "dup2_x1 of wide top at pc %u",
                     op_pc);
            }
            if (sm_value_is_wide(frame.stack[frame.sp - 3]) &&
                frame.stack[frame.sp - 2].tag == SM_VALUE_VOID) {
                SmValue value2 = frame.stack[frame.sp - 3];
                frame.stack[frame.sp - 3] = value1;
                frame.stack[frame.sp - 2] = value2;
                frame.stack[frame.sp - 1] = sm_value_void();
                PUSH_VALUE(value1);
            } else if (!sm_value_is_wide(frame.stack[frame.sp - 3]) &&
                       !sm_value_is_wide(frame.stack[frame.sp - 2])) {
                SmValue value2 = frame.stack[frame.sp - 2];
                SmValue value3 = frame.stack[frame.sp - 3];
                frame.stack[frame.sp - 3] = value2;
                frame.stack[frame.sp - 2] = value1;
                frame.stack[frame.sp - 1] = value3;
                PUSH_VALUE(value2);
                PUSH_VALUE(value1);
            } else {
                FAIL(SM_INTERP_BAD_CODE, "bad dup2_x1 stack at pc %u",
                     op_pc);
            }
            break;
        }
        case SM_OP_DUP2_X2: {
            /* JVMS dup2_x2 has four forms.  A category-2 value occupies
             * [value, VOID] in this frame, so a wide value on the top of the
             * stack is the pair (sp-2, sp-1). */
            if (frame.sp < 3) {
                FAIL(SM_INTERP_STACK, "operand stack underflow at pc %u", op_pc);
            }
            bool top_wide = frame.sp >= 2 &&
                            frame.stack[frame.sp - 1].tag == SM_VALUE_VOID &&
                            sm_value_is_wide(frame.stack[frame.sp - 2]);
            if (top_wide) {
                /* Form 2: ..., value3(cat1), value2(cat2) -> ...,
                 * value2, value3, value2.
                 * Form 4: ..., value3(cat2), value2(cat2) -> ...,
                 * value2, value3, value2. */
                if (frame.sp < 3) {
                    FAIL(SM_INTERP_STACK, "operand stack underflow at pc %u",
                         op_pc);
                }
                SmValue value2 = frame.stack[frame.sp - 2];
                if (!sm_value_is_wide(frame.stack[frame.sp - 3]) &&
                    frame.stack[frame.sp - 3].tag != SM_VALUE_VOID) {
                    if (frame.sp > frame.stack_capacity - 2) {
                        FAIL(SM_INTERP_STACK,
                             "operand stack overflow at pc %u", op_pc);
                    }
                    SmValue value3 = frame.stack[frame.sp - 3];
                    frame.stack[frame.sp - 3] = value2;
                    frame.stack[frame.sp - 2] = sm_value_void();
                    frame.stack[frame.sp - 1] = value3;
                    PUSH_WIDE(value2);
                } else if (frame.sp >= 4 &&
                           frame.stack[frame.sp - 3].tag == SM_VALUE_VOID &&
                           sm_value_is_wide(frame.stack[frame.sp - 4])) {
                    if (frame.sp > frame.stack_capacity - 2) {
                        FAIL(SM_INTERP_STACK,
                             "operand stack overflow at pc %u", op_pc);
                    }
                    SmValue value3 = frame.stack[frame.sp - 4];
                    frame.stack[frame.sp - 4] = value2;
                    frame.stack[frame.sp - 3] = sm_value_void();
                    frame.stack[frame.sp - 2] = value3;
                    frame.stack[frame.sp - 1] = sm_value_void();
                    PUSH_WIDE(value2);
                } else {
                    FAIL(SM_INTERP_BAD_CODE, "bad dup2_x2 stack at pc %u",
                         op_pc);
                }
            } else {
                /* Form 1: ..., value3, value2, value1 (all cat1) -> ...,
                 * value1, value3, value2, value1.
                 * Form 3: ..., value3(cat2), value2, value1 -> ...,
                 * value1, value3, value2, value1. */
                SmValue value1 = frame.stack[frame.sp - 1];
                if (value1.tag == SM_VALUE_VOID) {
                    FAIL(SM_INTERP_BAD_CODE, "bad dup2_x2 stack at pc %u",
                         op_pc);
                }
                if (frame.sp >= 4 &&
                    sm_value_is_wide(frame.stack[frame.sp - 4]) &&
                    frame.stack[frame.sp - 3].tag == SM_VALUE_VOID &&
                    frame.stack[frame.sp - 2].tag != SM_VALUE_VOID &&
                    !sm_value_is_wide(frame.stack[frame.sp - 2])) {
                    if (frame.sp >= frame.stack_capacity) {
                        FAIL(SM_INTERP_STACK,
                             "operand stack overflow at pc %u", op_pc);
                    }
                    SmValue value3 = frame.stack[frame.sp - 4];
                    SmValue value2 = frame.stack[frame.sp - 2];
                    frame.stack[frame.sp - 4] = value1;
                    frame.stack[frame.sp - 3] = value3;
                    frame.stack[frame.sp - 2] = sm_value_void();
                    frame.stack[frame.sp - 1] = value2;
                    PUSH_VALUE(value1);
                } else if (frame.sp >= 3 &&
                           frame.stack[frame.sp - 2].tag != SM_VALUE_VOID &&
                           !sm_value_is_wide(frame.stack[frame.sp - 2]) &&
                           frame.stack[frame.sp - 3].tag != SM_VALUE_VOID &&
                           !sm_value_is_wide(frame.stack[frame.sp - 3])) {
                    if (frame.sp >= frame.stack_capacity) {
                        FAIL(SM_INTERP_STACK,
                             "operand stack overflow at pc %u", op_pc);
                    }
                    SmValue value2 = frame.stack[frame.sp - 2];
                    SmValue value3 = frame.stack[frame.sp - 3];
                    frame.stack[frame.sp - 3] = value1;
                    frame.stack[frame.sp - 2] = value3;
                    frame.stack[frame.sp - 1] = value2;
                    PUSH_VALUE(value1);
                } else {
                    FAIL(SM_INTERP_BAD_CODE, "bad dup2_x2 stack at pc %u",
                         op_pc);
                }
            }
            break;
        }

        case SM_OP_NEW: {
            uint16_t index = 0;
            NEED_U2(index);
            if (cf_cp(clazz, index) == NULL ||
                cf_cp(clazz, index)->tag != CF_CP_CLASS) {
                FAIL(SM_INTERP_BAD_CODE, "new #%u is not a Class", index);
            }
            uint16_t name_length = 0;
            const uint8_t *name = cf_class_name(clazz, index, &name_length);
            const CfClass *new_class =
                sm_class_registry_find(classes, name, name_length);
            if (name == NULL || new_class == NULL) {
                FAIL(SM_INTERP_UNSUPPORTED, "new of unregistered class %.*s",
                     (int)name_length,
                     name == NULL ? "?" : (const char *)name);
            }
            SmInterpResult init =
                sm_ensure_class_initialized(vm, new_class);
            if (init.status == SM_INTERP_EXCEPTION) {
                uint32_t handler_pc = 0;
                if (try_handle_exception(&frame, clazz, &code, op_pc,
                                         init.value, classes, &handler_pc)) {
                    pc = handler_pc;
                    break;
                }
                sm_frame_destroy(&frame);
                return init;
            }
            if (init.status != SM_INTERP_OK) {
                sm_frame_destroy(&frame);
                return init;
            }
            if (heap == NULL) {
                FAIL(SM_INTERP_HEAP, "new requires a heap");
            }
            SmObject *obj = sm_heap_new_object(heap, new_class);
            if (obj == NULL) {
                FAIL(SM_INTERP_ALLOC, "cannot allocate object");
            }
            PUSH_VALUE(sm_value_ref(obj));
            break;
        }
        case SM_OP_NEWARRAY: {
            uint8_t atype = 0;
            NEED_U1(atype);
            SmArrayKind kind;
            if (!array_kind_from_atype(atype, &kind)) {
                FAIL(SM_INTERP_BAD_CODE, "bad newarray type %u", atype);
            }
            SmValue length_value;
            POP_INT(length_value);
            int32_t length = sm_value_as_int(length_value);
            if (length < 0) {
                RAISE_JAVA("java/lang/NegativeArraySizeException");
            }
            if (heap == NULL) {
                FAIL(SM_INTERP_HEAP, "newarray requires a heap");
            }
            SmArray *arr =
                sm_heap_new_array(heap, kind, (uint32_t)length);
            if (arr == NULL) {
                FAIL(SM_INTERP_ALLOC, "cannot allocate array");
            }
            PUSH_VALUE(sm_value_ref(arr));
            break;
        }
        case SM_OP_ANEWARRAY: {
            uint16_t index = 0;
            NEED_U2(index);
            if (cf_cp(clazz, index) == NULL ||
                cf_cp(clazz, index)->tag != CF_CP_CLASS) {
                FAIL(SM_INTERP_BAD_CODE, "anewarray #%u is not a Class", index);
            }
            uint16_t component_length = 0;
            const uint8_t *component_name =
                cf_class_name(clazz, index, &component_length);
            const CfClass *component =
                sm_class_registry_find(classes, component_name,
                                       component_length);
            SmValue length_value;
            POP_INT(length_value);
            int32_t length = sm_value_as_int(length_value);
            if (length < 0) {
                RAISE_JAVA("java/lang/NegativeArraySizeException");
            }
            if (heap == NULL) {
                FAIL(SM_INTERP_HEAP, "anewarray requires a heap");
            }
            SmArray *arr =
                sm_heap_new_array(heap, SM_ARRAY_REF, (uint32_t)length);
            if (arr == NULL) {
                FAIL(SM_INTERP_ALLOC, "cannot allocate array");
            }
            arr->component_class = component;
            PUSH_VALUE(sm_value_ref(arr));
            break;
        }
        case SM_OP_MULTIANEWARRAY: {
            uint16_t index = 0;
            uint8_t dimensions = 0;
            NEED_U2(index);
            NEED_U1(dimensions);
            if (dimensions == 0) {
                FAIL(SM_INTERP_BAD_CODE,
                     "multianewarray with zero dimensions");
            }
            if (cf_cp(clazz, index) == NULL ||
                cf_cp(clazz, index)->tag != CF_CP_CLASS) {
                FAIL(SM_INTERP_BAD_CODE,
                     "multianewarray #%u is not a Class", index);
            }
            uint16_t name_length = 0;
            const uint8_t *name =
                cf_class_name(clazz, index, &name_length);
            int declared_dimensions = 0;
            SmArrayKind leaf_kind = SM_ARRAY_REF;
            const CfClass *leaf_component = NULL;
            if (!array_descriptor_shape(name, name_length,
                                        &declared_dimensions, &leaf_kind,
                                        &leaf_component, classes) ||
                dimensions > declared_dimensions) {
                FAIL(SM_INTERP_BAD_CODE,
                     "bad multianewarray descriptor %.*s", (int)name_length,
                     name == NULL ? "?" : (const char *)name);
            }
            uint32_t lengths[256];
            memset(lengths, 0, sizeof(lengths));
            for (int i = dimensions - 1; i >= 0; i--) {
                SmValue length_value;
                POP_INT(length_value);
                int32_t length = sm_value_as_int(length_value);
                if (length < 0) {
                    RAISE_JAVA("java/lang/NegativeArraySizeException");
                }
                lengths[i] = (uint32_t)length;
            }
            if (heap == NULL) {
                FAIL(SM_INTERP_HEAP, "multianewarray requires a heap");
            }
            if (dimensions < declared_dimensions) {
                leaf_kind = SM_ARRAY_REF;
                leaf_component = NULL;
            }
            SmArray *arr = sm_heap_new_multiarray(
                heap, leaf_kind, leaf_component, lengths, dimensions);
            if (arr == NULL) {
                FAIL(SM_INTERP_ALLOC, "cannot allocate multiarray");
            }
            PUSH_VALUE(sm_value_ref(arr));
            break;
        }
        case SM_OP_ARRAYLENGTH: {
            SmValue ref;
            POP_REF(ref);
            if (ref.as.ref == NULL) {
                RAISE_JAVA("java/lang/NullPointerException");
            }
            SmArray *arr;
            if (!as_array(ref, &arr)) {
                FAIL(SM_INTERP_BAD_CODE, "arraylength on non-array");
            }
            PUSH_VALUE(sm_value_int((int32_t)arr->length));
            break;
        }

        case SM_OP_IALOAD:
        case SM_OP_LALOAD:
        case SM_OP_FALOAD:
        case SM_OP_DALOAD:
        case SM_OP_AALOAD:
        case SM_OP_BALOAD:
        case SM_OP_CALOAD:
        case SM_OP_SALOAD: {
            SmValue index_value;
            POP_INT(index_value);
            SmValue array_value;
            POP_REF(array_value);
            if (array_value.as.ref == NULL) {
                RAISE_JAVA("java/lang/NullPointerException");
            }
            SmArray *arr;
            if (!as_array(array_value, &arr)) {
                FAIL(SM_INTERP_BAD_CODE, "array load on non-array");
            }
            int32_t index = sm_value_as_int(index_value);
            if (!array_index_ok(arr, index)) {
                if (getenv("SHARME_TRACE") != NULL &&
                    strstr(getenv("SHARME_TRACE"), "throw") != NULL) {
                    fprintf(stderr,
                            "j2me: trace: array index %d out of %u\n",
                            (int)index, (unsigned)arr->length);
                    fflush(stderr);
                }
                RAISE_JAVA("java/lang/ArrayIndexOutOfBoundsException");
            }
            SmValue element = arr->elements[index];
            if (op == SM_OP_IALOAD) {
                if (arr->element_kind != SM_ARRAY_INT) {
                    FAIL(SM_INTERP_BAD_CODE, "iaload on non-int array");
                }
                PUSH_VALUE(element);
            } else if (op == SM_OP_LALOAD) {
                if (arr->element_kind != SM_ARRAY_LONG) {
                    FAIL(SM_INTERP_BAD_CODE, "laload on non-long array");
                }
                PUSH_WIDE(element);
            } else if (op == SM_OP_FALOAD) {
                if (arr->element_kind != SM_ARRAY_FLOAT) {
                    FAIL(SM_INTERP_BAD_CODE, "faload on non-float array");
                }
                PUSH_VALUE(element);
            } else if (op == SM_OP_DALOAD) {
                if (arr->element_kind != SM_ARRAY_DOUBLE) {
                    FAIL(SM_INTERP_BAD_CODE, "daload on non-double array");
                }
                PUSH_WIDE(element);
            } else if (op == SM_OP_AALOAD) {
                if (arr->element_kind != SM_ARRAY_REF) {
                    FAIL(SM_INTERP_BAD_CODE, "aaload on non-ref array");
                }
                PUSH_VALUE(element);
            } else if (op == SM_OP_BALOAD) {
                if (arr->element_kind == SM_ARRAY_BYTE) {
                    PUSH_VALUE(sm_value_int((int8_t)sm_value_as_int(element)));
                } else if (arr->element_kind == SM_ARRAY_BOOLEAN) {
                    PUSH_VALUE(sm_value_int(sm_value_as_int(element) != 0));
                } else {
                    FAIL(SM_INTERP_BAD_CODE, "baload on non-byte array");
                }
            } else if (op == SM_OP_CALOAD) {
                if (arr->element_kind != SM_ARRAY_CHAR) {
                    FAIL(SM_INTERP_BAD_CODE, "caload on non-char array");
                }
                PUSH_VALUE(sm_value_int((uint16_t)sm_value_as_int(element)));
            } else {
                if (arr->element_kind != SM_ARRAY_SHORT) {
                    FAIL(SM_INTERP_BAD_CODE, "saload on non-short array");
                }
                PUSH_VALUE(sm_value_int((int16_t)sm_value_as_int(element)));
            }
            break;
        }

        case SM_OP_IASTORE:
        case SM_OP_LASTORE:
        case SM_OP_FASTORE:
        case SM_OP_DASTORE:
        case SM_OP_AASTORE:
        case SM_OP_BASTORE:
        case SM_OP_CASTORE:
        case SM_OP_SASTORE: {
            SmValue value;
            if (op == SM_OP_LASTORE || op == SM_OP_DASTORE) {
                POP_WIDE(value);
            } else {
                POP_VALUE(value);
            }
            SmValue index_value;
            POP_INT(index_value);
            SmValue array_value;
            POP_REF(array_value);
            if (array_value.as.ref == NULL) {
                RAISE_JAVA("java/lang/NullPointerException");
            }
            SmArray *arr;
            if (!as_array(array_value, &arr)) {
                FAIL(SM_INTERP_BAD_CODE, "array store on non-array");
            }
            int32_t index = sm_value_as_int(index_value);
            if (!array_index_ok(arr, index)) {
                if (getenv("SHARME_TRACE") != NULL &&
                    strstr(getenv("SHARME_TRACE"), "throw") != NULL) {
                    fprintf(stderr,
                            "j2me: trace: array index %d out of %u\n",
                            (int)index, (unsigned)arr->length);
                    fflush(stderr);
                }
                RAISE_JAVA("java/lang/ArrayIndexOutOfBoundsException");
            }
            if (op == SM_OP_IASTORE) {
                if (arr->element_kind != SM_ARRAY_INT ||
                    value.tag != SM_VALUE_INT) {
                    FAIL(SM_INTERP_BAD_CODE, "iastore type mismatch");
                }
                arr->elements[index] = value;
            } else if (op == SM_OP_LASTORE) {
                if (arr->element_kind != SM_ARRAY_LONG) {
                    FAIL(SM_INTERP_BAD_CODE, "lastore type mismatch");
                }
                arr->elements[index] = value;
            } else if (op == SM_OP_FASTORE) {
                if (arr->element_kind != SM_ARRAY_FLOAT ||
                    value.tag != SM_VALUE_FLOAT) {
                    FAIL(SM_INTERP_BAD_CODE, "fastore type mismatch");
                }
                arr->elements[index] = value;
            } else if (op == SM_OP_DASTORE) {
                if (arr->element_kind != SM_ARRAY_DOUBLE) {
                    FAIL(SM_INTERP_BAD_CODE, "dastore type mismatch");
                }
                arr->elements[index] = value;
            } else if (op == SM_OP_AASTORE) {
                if (arr->element_kind != SM_ARRAY_REF ||
                    value.tag != SM_VALUE_REF) {
                    FAIL(SM_INTERP_BAD_CODE, "aastore type mismatch");
                }
                if (arr->component_class != NULL && value.as.ref != NULL) {
                    uint16_t component_length = 0;
                    const uint8_t *component = cf_class_name(
                        arr->component_class, arr->component_class->this_class,
                        &component_length);
                    if (component != NULL &&
                        !ref_is_assignable(classes, value, component,
                                           component_length)) {
                        RAISE_JAVA("java/lang/ArrayStoreException");
                    }
                }
                arr->elements[index] = value;
            } else if (op == SM_OP_BASTORE) {
                if (value.tag != SM_VALUE_INT ||
                    (arr->element_kind != SM_ARRAY_BYTE &&
                     arr->element_kind != SM_ARRAY_BOOLEAN)) {
                    FAIL(SM_INTERP_BAD_CODE, "bastore type mismatch");
                }
                int32_t raw = sm_value_as_int(value);
                arr->elements[index] =
                    sm_value_int(arr->element_kind == SM_ARRAY_BOOLEAN
                                     ? (raw != 0)
                                     : (int8_t)raw);
            } else if (op == SM_OP_CASTORE) {
                if (arr->element_kind != SM_ARRAY_CHAR ||
                    value.tag != SM_VALUE_INT) {
                    FAIL(SM_INTERP_BAD_CODE, "castore type mismatch");
                }
                arr->elements[index] =
                    sm_value_int((uint16_t)sm_value_as_int(value));
            } else {
                if (arr->element_kind != SM_ARRAY_SHORT ||
                    value.tag != SM_VALUE_INT) {
                    FAIL(SM_INTERP_BAD_CODE, "sastore type mismatch");
                }
                arr->elements[index] =
                    sm_value_int((int16_t)sm_value_as_int(value));
            }
            break;
        }

        case SM_OP_CHECKCAST:
        case SM_OP_INSTANCEOF: {
            uint16_t index = 0;
            NEED_U2(index);
            if (cf_cp(clazz, index) == NULL ||
                cf_cp(clazz, index)->tag != CF_CP_CLASS) {
                FAIL(SM_INTERP_BAD_CODE,
                     "type check #%u is not a Class", index);
            }
            uint16_t target_length = 0;
            const uint8_t *target =
                cf_class_name(clazz, index, &target_length);
            if (target == NULL) {
                FAIL(SM_INTERP_BAD_CODE, "type check has no class name");
            }
            SmValue value;
            POP_REF(value);
            if (value.as.ref == NULL) {
                if (op == SM_OP_INSTANCEOF) {
                    PUSH_VALUE(sm_value_int(0));
                } else {
                    PUSH_VALUE(value);
                }
                break;
            }
            bool assignable =
                ref_is_assignable(classes, value, target, target_length);
            if (op == SM_OP_INSTANCEOF) {
                PUSH_VALUE(sm_value_int(assignable ? 1 : 0));
            } else {
                if (!assignable) {
                    RAISE_JAVA("java/lang/ClassCastException");
                }
                PUSH_VALUE(value);
            }
            break;
        }

        case SM_OP_GETFIELD:
        case SM_OP_PUTFIELD: {
            uint16_t index = 0;
            NEED_U2(index);
            CfRef ref;
            if (!cf_ref(clazz, index, &ref) ||
                ref.tag != CF_CP_FIELDREF) {
                FAIL(SM_INTERP_BAD_CODE,
                     "field access #%u is not a Fieldref", index);
            }
            bool wide = ref.descriptor_length > 0 &&
                        (ref.descriptor[0] == 'J' ||
                         ref.descriptor[0] == 'D');
            SmValue value;
            if (op == SM_OP_PUTFIELD) {
                if (wide) {
                    POP_WIDE(value);
                } else {
                    POP_VALUE(value);
                }
            }
            SmValue object_value;
            POP_REF(object_value);
            if (object_value.as.ref == NULL) {
                RAISE_JAVA("java/lang/NullPointerException");
            }
            SmObject *obj;
            if (!as_object(object_value, &obj)) {
                FAIL(SM_INTERP_BAD_CODE, "field access on non-object");
            }
            const CfClass *owner =
                sm_class_registry_find(classes, ref.owner, ref.owner_length);
            const CfClass *declaring = NULL;
            uint16_t field = 0;
            if (owner == NULL ||
                !sm_resolve_field(classes, owner, (const char *)ref.name,
                                  (const char *)ref.descriptor, &declaring,
                                  &field)) {
                FAIL(SM_INTERP_BAD_CODE, "field %.*s not found",
                     (int)ref.name_length, (const char *)ref.name);
            }
            const CfMember *field_member = &declaring->fields[field];
            if ((field_member->access_flags & 0x0008u) != 0) {
                FAIL(SM_INTERP_BAD_CODE, "instance access to static field");
            }
            if (op == SM_OP_GETFIELD) {
                if (!sm_object_get_field(obj, declaring, field, &value)) {
                    FAIL(SM_INTERP_BAD_CODE, "cannot read field");
                }
                if (wide) {
                    PUSH_WIDE(value);
                } else {
                    PUSH_VALUE(value);
                }
            } else {
                if (!sm_object_set_field(obj, declaring, field, value)) {
                    FAIL(SM_INTERP_ALLOC, "cannot write field");
                }
            }
            break;
        }
        case SM_OP_GETSTATIC:
        case SM_OP_PUTSTATIC: {
            uint16_t index = 0;
            NEED_U2(index);
            CfRef ref;
            if (!cf_ref(clazz, index, &ref) ||
                ref.tag != CF_CP_FIELDREF) {
                FAIL(SM_INTERP_BAD_CODE,
                     "static field #%u is not a Fieldref", index);
            }
            const CfClass *owner =
                sm_class_registry_find(classes, ref.owner, ref.owner_length);
            const CfClass *declaring = NULL;
            uint16_t field = 0;
            if (owner == NULL ||
                !sm_resolve_field(classes, owner, (const char *)ref.name,
                                  (const char *)ref.descriptor, &declaring,
                                  &field)) {
                FAIL(SM_INTERP_BAD_CODE, "static field %.*s not found",
                     (int)ref.name_length, (const char *)ref.name);
            }
            const CfMember *field_member = &declaring->fields[field];
            if ((field_member->access_flags & 0x0008u) == 0) {
                FAIL(SM_INTERP_BAD_CODE, "static access to instance field");
            }
            SmInterpResult init =
                sm_ensure_class_initialized(vm, declaring);
            if (init.status == SM_INTERP_EXCEPTION) {
                uint32_t handler_pc = 0;
                if (try_handle_exception(&frame, clazz, &code, op_pc,
                                         init.value, classes, &handler_pc)) {
                    pc = handler_pc;
                    break;
                }
                sm_frame_destroy(&frame);
                return init;
            }
            if (init.status != SM_INTERP_OK) {
                sm_frame_destroy(&frame);
                return init;
            }
            if (heap == NULL) {
                FAIL(SM_INTERP_HEAP, "static field access requires a heap");
            }
            SmClassState *state = sm_heap_class_state(heap, declaring);
            if (state == NULL) {
                FAIL(SM_INTERP_ALLOC, "cannot allocate class state");
            }
            bool wide = member_is_wide(declaring, field_member);
            if (op == SM_OP_GETSTATIC) {
                SmValue value = state->statics[field];
                if (wide) {
                    PUSH_WIDE(value);
                } else {
                    PUSH_VALUE(value);
                }
            } else {
                SmValue value;
                if (wide) {
                    POP_WIDE(value);
                } else {
                    POP_VALUE(value);
                }
                state->statics[field] = value;
            }
            break;
        }

        case SM_OP_IFEQ:
        case SM_OP_IFNE:
        case SM_OP_IFLT:
        case SM_OP_IFGE:
        case SM_OP_IFGT:
        case SM_OP_IFLE: {
            int16_t offset = 0;
            NEED_S2(offset);
            SmValue value;
            POP_INT(value);
            int32_t v = sm_value_as_int(value);
            bool take = op == SM_OP_IFEQ ? v == 0
                        : op == SM_OP_IFNE ? v != 0
                        : op == SM_OP_IFLT ? v < 0
                        : op == SM_OP_IFGE ? v >= 0
                        : op == SM_OP_IFGT ? v > 0
                                           : v <= 0;
            if (take) {
                DO_BRANCH(offset);
            }
            break;
        }
        case SM_OP_IF_ICMPEQ:
        case SM_OP_IF_ICMPNE:
        case SM_OP_IF_ICMPLT:
        case SM_OP_IF_ICMPGE:
        case SM_OP_IF_ICMPGT:
        case SM_OP_IF_ICMPLE: {
            int16_t offset = 0;
            NEED_S2(offset);
            SmValue bv;
            SmValue av;
            POP_INT(bv);
            POP_INT(av);
            int32_t a = sm_value_as_int(av);
            int32_t b = sm_value_as_int(bv);
            bool take = op == SM_OP_IF_ICMPEQ ? a == b
                        : op == SM_OP_IF_ICMPNE ? a != b
                        : op == SM_OP_IF_ICMPLT ? a < b
                        : op == SM_OP_IF_ICMPGE ? a >= b
                        : op == SM_OP_IF_ICMPGT ? a > b
                                                : a <= b;
            if (take) {
                DO_BRANCH(offset);
            }
            break;
        }
        case SM_OP_IF_ACMPEQ:
        case SM_OP_IF_ACMPNE: {
            int16_t offset = 0;
            NEED_S2(offset);
            SmValue bv;
            SmValue av;
            POP_REF(bv);
            POP_REF(av);
            bool take = (sm_value_as_ref(av) == sm_value_as_ref(bv)) ==
                        (op == SM_OP_IF_ACMPEQ);
            if (take) {
                DO_BRANCH(offset);
            }
            break;
        }
        case SM_OP_IFNULL:
        case SM_OP_IFNONNULL: {
            int16_t offset = 0;
            NEED_S2(offset);
            SmValue value;
            POP_REF(value);
            bool is_null = sm_value_as_ref(value) == NULL;
            bool take = op == SM_OP_IFNULL ? is_null : !is_null;
            if (take) {
                DO_BRANCH(offset);
            }
            break;
        }
        case SM_OP_GOTO: {
            int16_t offset = 0;
            NEED_S2(offset);
            DO_BRANCH(offset);
            break;
        }
        case SM_OP_GOTO_W: {
            int32_t offset = 0;
            NEED_S4(offset);
            DO_BRANCH(offset);
            break;
        }
        case SM_OP_TABLESWITCH: {
            while ((pc & 3u) != 0) {
                uint8_t pad = 0;
                NEED_U1(pad);
                (void)pad;
            }
            int32_t default_offset = 0;
            int32_t low = 0;
            int32_t high = 0;
            NEED_S4(default_offset);
            NEED_S4(low);
            NEED_S4(high);
            int64_t count64 = (int64_t)high - (int64_t)low + 1;
            if (count64 < 0 ||
                (uint64_t)count64 >
                    (uint64_t)(code.code_length - pc) / 4u) {
                FAIL(SM_INTERP_BAD_CODE,
                     "bad tableswitch bounds at pc %u", op_pc);
            }
            SmValue key_value;
            POP_INT(key_value);
            int32_t key = sm_value_as_int(key_value);
            int32_t chosen = default_offset;
            uint32_t count = (uint32_t)count64;
            for (uint32_t i = 0; i < count; i++) {
                int32_t offset = 0;
                NEED_S4(offset);
                if ((int64_t)key >= low && (int64_t)key <= high &&
                    (uint64_t)((int64_t)key - low) == i) {
                    chosen = offset;
                }
            }
            if (!branch_to(op_pc, chosen, code.code_length, &pc)) {
                FAIL(SM_INTERP_BAD_CODE,
                     "bad tableswitch branch at pc %u", op_pc);
            }
            break;
        }
        case SM_OP_LOOKUPSWITCH: {
            while ((pc & 3u) != 0) {
                uint8_t pad = 0;
                NEED_U1(pad);
                (void)pad;
            }
            int32_t default_offset = 0;
            int32_t pair_count = 0;
            NEED_S4(default_offset);
            NEED_S4(pair_count);
            if (pair_count < 0 ||
                (uint64_t)pair_count >
                    (uint64_t)(code.code_length - pc) / 8u) {
                FAIL(SM_INTERP_BAD_CODE,
                     "bad lookupswitch pair count at pc %u", op_pc);
            }
            SmValue key_value;
            POP_INT(key_value);
            int32_t key = sm_value_as_int(key_value);
            int32_t chosen = default_offset;
            for (int32_t i = 0; i < pair_count; i++) {
                int32_t match = 0;
                int32_t offset = 0;
                NEED_S4(match);
                NEED_S4(offset);
                if (key == match) {
                    chosen = offset;
                }
            }
            if (!branch_to(op_pc, chosen, code.code_length, &pc)) {
                FAIL(SM_INTERP_BAD_CODE,
                     "bad lookupswitch branch at pc %u", op_pc);
            }
            break;
        }

        case SM_OP_INVOKESTATIC:
        case SM_OP_INVOKESPECIAL:
        case SM_OP_INVOKEVIRTUAL:
        case SM_OP_INVOKEINTERFACE: {
            uint16_t index = 0;
            NEED_U2(index);
            CfRef ref;
            if (!cf_ref(clazz, index, &ref)) {
                FAIL(SM_INTERP_BAD_CODE,
                     "invoke constant #%u is not a method ref", index);
            }
            const bool interface_op = op == SM_OP_INVOKEINTERFACE;
            const bool static_op = op == SM_OP_INVOKESTATIC;
            uint8_t interface_count = 0;
            if (interface_op) {
                if (ref.tag != CF_CP_INTERFACE_METHODREF) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "invokeinterface #%u is not InterfaceMethodref",
                         index);
                }
                uint8_t zero = 0;
                NEED_U1(interface_count);
                NEED_U1(zero);
                if (zero != 0) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "invokeinterface #%u reserved byte is not zero",
                         index);
                }
            } else if (static_op || op == SM_OP_INVOKEVIRTUAL) {
                if (ref.tag != CF_CP_METHODREF) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "invoke #%u is not Methodref", index);
                }
            } else if (ref.tag != CF_CP_METHODREF &&
                       ref.tag != CF_CP_INTERFACE_METHODREF) {
                FAIL(SM_INTERP_BAD_CODE,
                     "invokespecial #%u is not a method ref", index);
            }

            SmMethodDescriptor desc;
            if (!sm_descriptor_parse(ref.descriptor, ref.descriptor_length,
                                     &desc)) {
                FAIL(SM_INTERP_BAD_CODE, "bad method descriptor: %.*s",
                     (int)ref.descriptor_length,
                     (const char *)ref.descriptor);
            }
            if (interface_op &&
                (interface_count == 0 ||
                 interface_count != desc.param_slots + 1)) {
                FAIL(SM_INTERP_BAD_CODE,
                     "invokeinterface #%u bad argument count %u", index,
                     (unsigned)interface_count);
            }

            const CfClass *owner =
                sm_class_registry_find(classes, ref.owner, ref.owner_length);
            const CfClass *declaring = NULL;
            uint16_t method = 0;
            SmValue call_args[SM_MAX_CALL_SLOTS];
            int slot = 0;

            if (static_op) {
                if (owner == NULL ||
                    !sm_resolve_method(classes, owner,
                                       (const char *)ref.name,
                                       (const char *)ref.descriptor,
                                       &declaring, &method)) {
                    FAIL(SM_INTERP_UNSUPPORTED,
                         "invokestatic target not found: %.*s.%.*s%.*s",
                         (int)ref.owner_length, (const char *)ref.owner,
                         (int)ref.name_length, (const char *)ref.name,
                         (int)ref.descriptor_length,
                         (const char *)ref.descriptor);
                }
                if ((declaring->methods[method].access_flags & 0x0008u) == 0) {
                    FAIL(SM_INTERP_UNSUPPORTED,
                         "invokestatic target is not static: %.*s",
                         (int)ref.name_length, (const char *)ref.name);
                }
                SmInterpResult init =
                    sm_ensure_class_initialized(vm, declaring);
                if (init.status == SM_INTERP_EXCEPTION) {
                    uint32_t handler_pc = 0;
                    if (try_handle_exception(&frame, clazz, &code, op_pc,
                                             init.value, classes,
                                             &handler_pc)) {
                        pc = handler_pc;
                        continue;
                    }
                    sm_frame_destroy(&frame);
                    return init;
                }
                if (init.status != SM_INTERP_OK) {
                    sm_frame_destroy(&frame);
                    return init;
                }
                if (!pop_call_arguments(&frame, &desc, 0, call_args, &slot)) {
                    FAIL(SM_INTERP_STACK,
                         "bad arguments for invokestatic at pc %u", op_pc);
                }
            } else {
                if (!pop_call_arguments(&frame, &desc, 1, call_args, &slot)) {
                    FAIL(SM_INTERP_STACK,
                         "bad arguments for invoke at pc %u", op_pc);
                }
                SmValue object_value;
                POP_REF(object_value);
                if (object_value.as.ref == NULL) {
                    RAISE_JAVA("java/lang/NullPointerException");
                }
                SmObject *obj = NULL;
                const bool object_receiver = as_object(object_value, &obj);
                const CfClass *start = NULL;
                if (op == SM_OP_INVOKESPECIAL) {
                    start = owner;
                } else if (object_receiver) {
                    start = obj->clazz;
                } else if (sm_ref_is_array(object_value.as.ref)) {
                    /* Arrays are Objects in the JVM.  The only instance
                     * methods they can meaningfully reach here are the
                     * java.lang.Object natives (getClass/hashCode/equals/
                     * toString); resolve them against Object. */
                    start = sm_class_registry_find_cstr(classes,
                                                        "java/lang/Object");
                } else {
                    FAIL(SM_INTERP_BAD_CODE,
                         "invoke receiver is not an object at pc %u", op_pc);
                }
                if (start == NULL ||
                    !sm_resolve_method(classes, start,
                                       (const char *)ref.name,
                                       (const char *)ref.descriptor,
                                       &declaring, &method)) {
                    FAIL(SM_INTERP_UNSUPPORTED,
                         "invoke target not found: %.*s.%.*s%.*s",
                         (int)ref.owner_length, (const char *)ref.owner,
                         (int)ref.name_length, (const char *)ref.name,
                         (int)ref.descriptor_length,
                         (const char *)ref.descriptor);
                }
                if ((declaring->methods[method].access_flags & 0x0008u) != 0) {
                    FAIL(SM_INTERP_BAD_CODE,
                         "instance invoke target is static: %.*s",
                         (int)ref.name_length, (const char *)ref.name);
                }
                call_args[0] = object_value;
                slot = 1 + desc.param_slots;
            }

            SmInterpResult call =
                interp_depth(vm, declaring, method, call_args, slot,
                             depth + 1);
            if (call.status == SM_INTERP_EXCEPTION) {
                uint16_t handler_pc = 0;
                if (find_exception_handler(clazz, &code, op_pc, call.value,
                                           classes, &handler_pc)) {
                    sm_frame_clear_stack(&frame);
                    PUSH_VALUE(call.value);
                    pc = handler_pc;
                    continue;
                }
                sm_frame_destroy(&frame);
                return call;
            }
            if (call.status != SM_INTERP_OK) {
                sm_frame_destroy(&frame);
                return call;
            }
            if (!desc.returns_void) {
                if (desc.returns_wide) {
                    PUSH_WIDE(call.value);
                } else {
                    PUSH_VALUE(call.value);
                }
            }
            break;
        }

        case SM_OP_MONITORENTER:
        case SM_OP_MONITOREXIT: {
            SmValue monitor;
            POP_REF(monitor);
            if (monitor.as.ref == NULL) {
                RAISE_JAVA("java/lang/NullPointerException");
            }
            if (op == SM_OP_MONITORENTER) {
                if (!sm_sched_monitor_enter(vm, monitor.as.ref)) {
                    FAIL(SM_INTERP_STOPPED, "monitorenter stopped");
                }
            } else if (!sm_sched_monitor_exit(vm, monitor.as.ref)) {
                RAISE_JAVA("java/lang/IllegalMonitorStateException");
            }
            break;
        }

        case SM_OP_ATHROW: {
            SmValue exception;
            POP_REF(exception);
            SmObject *object = NULL;
            if (exception.as.ref == NULL) {
                if (vm == NULL ||
                    !sm_vm_new_exception(vm,
                                         "java/lang/NullPointerException",
                                         &exception)) {
                    FAIL(SM_INTERP_ALLOC,
                         "cannot create NullPointerException");
                }
                object = (SmObject *)exception.as.ref;
            } else if (!as_object(exception, &object)) {
                FAIL(SM_INTERP_BAD_CODE,
                     "athrow requires a Throwable object");
            }
            uint16_t handler_pc = 0;
            if (find_exception_handler(clazz, &code, op_pc, exception,
                                       classes, &handler_pc)) {
                sm_frame_clear_stack(&frame);
                PUSH_VALUE(exception);
                pc = handler_pc;
                break;
            }
            sm_frame_destroy(&frame);
            result.status = SM_INTERP_EXCEPTION;
            result.value = exception;
            return result;
        }

        case SM_OP_IRETURN: {
            SmValue value;
            POP_INT(value);
            result.value = value;
            sm_frame_destroy(&frame);
            return result;
        }
        case SM_OP_ARETURN: {
            SmValue value;
            POP_REF(value);
            result.value = value;
            sm_frame_destroy(&frame);
            return result;
        }
        case SM_OP_LRETURN:
        case SM_OP_DRETURN: {
            SmValue value;
            POP_WIDE(value);
            result.value = value;
            sm_frame_destroy(&frame);
            return result;
        }
        case SM_OP_FRETURN: {
            SmValue value;
            POP_VALUE(value);
            result.value = value;
            sm_frame_destroy(&frame);
            return result;
        }
        case SM_OP_RETURN:
            result.value = sm_value_void();
            sm_frame_destroy(&frame);
            return result;

        default:
            FAIL(SM_INTERP_UNSUPPORTED, "unsupported opcode 0x%02x at pc %u",
                 op, op_pc);
        }

raise_handled:
        ;
    }

#undef FAIL
#undef NEED_U1
#undef NEED_S1
#undef NEED_U2
#undef NEED_S2
#undef NEED_S4
#undef PUSH_VALUE
#undef PUSH_WIDE
#undef POP_VALUE
#undef POP_WIDE
#undef POP_INT
#undef POP_REF
#undef DO_BRANCH

    result.status = SM_INTERP_BAD_CODE;
    result.pc = pc;
    (void)snprintf(result.message, sizeof(result.message),
                   "fell off code at pc %u", pc);
    sm_frame_destroy(&frame);
    return result;
}

const char *sm_interp_status_name(SmInterpStatus status)
{
    switch (status) {
    case SM_INTERP_OK:
        return "ok";
    case SM_INTERP_NO_CODE:
        return "no code";
    case SM_INTERP_BAD_CODE:
        return "bad bytecode";
    case SM_INTERP_STACK:
        return "operand stack";
    case SM_INTERP_UNSUPPORTED:
        return "unsupported";
    case SM_INTERP_DIV_ZERO:
        return "division by zero";
    case SM_INTERP_ALLOC:
        return "out of memory";
    case SM_INTERP_ARGUMENT:
        return "bad argument";
    case SM_INTERP_HEAP:
        return "heap";
    case SM_INTERP_DEPTH:
        return "call depth";
    case SM_INTERP_NATIVE:
        return "native";
    case SM_INTERP_EXCEPTION:
        return "exception";
    case SM_INTERP_STOPPED:
        return "stopped";
    default:
        return "unknown";
    }
}
