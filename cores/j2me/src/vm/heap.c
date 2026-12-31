#include "vm/heap.h"

#include <stdlib.h>
#include <string.h>

static SmValue sm_default_for_array_kind(SmArrayKind kind)
{
    switch (kind) {
    case SM_ARRAY_LONG:
        return sm_value_long(0);
    case SM_ARRAY_FLOAT:
        return sm_value_float(0.0f);
    case SM_ARRAY_DOUBLE:
        return sm_value_double(0.0);
    case SM_ARRAY_REF:
        return sm_value_ref(NULL);
    case SM_ARRAY_BOOLEAN:
    case SM_ARRAY_BYTE:
    case SM_ARRAY_CHAR:
    case SM_ARRAY_SHORT:
    case SM_ARRAY_INT:
    default:
        return sm_value_int(0);
    }
}

static SmValue sm_default_for_field(const CfClass *clazz, const CfMember *field)
{
    uint16_t length = 0;
    const uint8_t *desc = cf_member_descriptor(clazz, field, &length);
    if (desc == NULL || length == 0) {
        return sm_value_void();
    }
    switch (desc[0]) {
    case 'L':
    case '[':
        return sm_value_ref(NULL);
    case 'J':
        return sm_value_long(0);
    case 'D':
        return sm_value_double(0.0);
    case 'F':
        return sm_value_float(0.0f);
    default:
        return sm_value_int(0);
    }
}

void sm_heap_init(SmHeap *heap)
{
    if (heap != NULL) {
        memset(heap, 0, sizeof(*heap));
    }
}

void sm_heap_destroy(SmHeap *heap)
{
    if (heap == NULL) {
        return;
    }
    SmObject *obj = heap->objects;
    while (obj != NULL) {
        SmObject *next = obj->next;
        free(obj->slots);
        free(obj);
        obj = next;
    }
    SmArray *arr = heap->arrays;
    while (arr != NULL) {
        SmArray *next = arr->next;
        free(arr->elements);
        free(arr);
        arr = next;
    }
    SmClassState *state = heap->classes;
    while (state != NULL) {
        SmClassState *next = state->next;
        free(state->statics);
        free(state);
        state = next;
    }
    memset(heap, 0, sizeof(*heap));
}

SmObject *sm_heap_new_object(SmHeap *heap, const CfClass *clazz)
{
    if (heap == NULL || clazz == NULL) {
        return NULL;
    }
    SmObject *obj = (SmObject *)calloc(1, sizeof(*obj));
    if (obj == NULL) {
        return NULL;
    }
    obj->magic = SM_OBJECT_MAGIC;
    obj->clazz = clazz;
    obj->next = heap->objects;
    heap->objects = obj;
    return obj;
}

bool sm_object_get_field(const SmObject *object, const CfClass *declaring,
                         uint16_t index, SmValue *out)
{
    if (object == NULL || declaring == NULL || out == NULL ||
        index >= declaring->fields_count) {
        return false;
    }
    for (uint16_t i = 0; i < object->slot_count; i++) {
        const SmFieldSlot *slot = &object->slots[i];
        if (slot->declaring == declaring && slot->index == index) {
            *out = slot->value;
            return true;
        }
    }
    *out = sm_default_for_field(declaring, &declaring->fields[index]);
    return true;
}

bool sm_object_set_field(SmObject *object, const CfClass *declaring,
                         uint16_t index, SmValue value)
{
    if (object == NULL || declaring == NULL ||
        index >= declaring->fields_count) {
        return false;
    }
    for (uint16_t i = 0; i < object->slot_count; i++) {
        SmFieldSlot *slot = &object->slots[i];
        if (slot->declaring == declaring && slot->index == index) {
            slot->value = value;
            return true;
        }
    }
    if (object->slot_count == object->slot_capacity) {
        uint16_t capacity = object->slot_capacity == 0
                                ? 8
                                : (uint16_t)(object->slot_capacity * 2);
        SmFieldSlot *slots = (SmFieldSlot *)realloc(
            object->slots, (size_t)capacity * sizeof(*slots));
        if (slots == NULL) {
            return false;
        }
        object->slots = slots;
        object->slot_capacity = capacity;
    }
    SmFieldSlot *slot = &object->slots[object->slot_count++];
    slot->declaring = declaring;
    slot->index = index;
    slot->value = value;
    return true;
}

SmArray *sm_heap_new_array(SmHeap *heap, SmArrayKind kind, uint32_t length)
{
    if (heap == NULL) {
        return NULL;
    }
    SmArray *arr = (SmArray *)calloc(1, sizeof(*arr));
    if (arr == NULL) {
        return NULL;
    }
    arr->magic = SM_ARRAY_MAGIC;
    arr->element_kind = kind;
    arr->length = length;
    if (length > 0) {
        arr->elements = (SmValue *)calloc((size_t)length, sizeof(SmValue));
        if (arr->elements == NULL) {
            free(arr);
            return NULL;
        }
        SmValue initial = sm_default_for_array_kind(kind);
        for (uint32_t i = 0; i < length; i++) {
            arr->elements[i] = initial;
        }
    }
    arr->next = heap->arrays;
    heap->arrays = arr;
    return arr;
}

static SmArray *new_multiarray(SmHeap *heap, SmArrayKind leaf_kind,
                               const CfClass *leaf_component,
                               const uint32_t *lengths, int length_count,
                               int depth)
{
    if (depth == length_count - 1) {
        SmArray *leaf = sm_heap_new_array(heap, leaf_kind, lengths[depth]);
        if (leaf != NULL && leaf_kind == SM_ARRAY_REF) {
            leaf->component_class = leaf_component;
        }
        return leaf;
    }
    SmArray *outer = sm_heap_new_array(heap, SM_ARRAY_REF, lengths[depth]);
    if (outer == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < lengths[depth]; i++) {
        SmArray *inner = new_multiarray(heap, leaf_kind, leaf_component,
                                        lengths, length_count, depth + 1);
        if (inner == NULL) {
            return NULL;
        }
        outer->elements[i] = sm_value_ref(inner);
    }
    return outer;
}

SmArray *sm_heap_new_multiarray(SmHeap *heap, SmArrayKind leaf_kind,
                                const CfClass *leaf_component,
                                const uint32_t *lengths, int length_count)
{
    if (heap == NULL || lengths == NULL || length_count <= 0) {
        return NULL;
    }
    return new_multiarray(heap, leaf_kind, leaf_component, lengths,
                          length_count, 0);
}

SmClassState *sm_heap_class_state(SmHeap *heap, const CfClass *clazz)
{
    if (heap == NULL || clazz == NULL) {
        return NULL;
    }
    for (SmClassState *state = heap->classes; state != NULL;
         state = state->next) {
        if (state->clazz == clazz) {
            return state;
        }
    }

    SmClassState *state = (SmClassState *)calloc(1, sizeof(*state));
    if (state == NULL) {
        return NULL;
    }
    state->clazz = clazz;
    if (clazz->fields_count > 0) {
        state->statics = (SmValue *)calloc(clazz->fields_count, sizeof(SmValue));
        if (state->statics == NULL) {
            free(state);
            return NULL;
        }
        for (uint16_t i = 0; i < clazz->fields_count; i++) {
            state->statics[i] =
                sm_default_for_field(clazz, &clazz->fields[i]);
        }
    }
    state->next = heap->classes;
    heap->classes = state;
    return state;
}

bool sm_ref_is_object(const void *ref)
{
    return ref != NULL && ((const SmObject *)ref)->magic == SM_OBJECT_MAGIC;
}

bool sm_ref_is_array(const void *ref)
{
    return ref != NULL && ((const SmArray *)ref)->magic == SM_ARRAY_MAGIC;
}
