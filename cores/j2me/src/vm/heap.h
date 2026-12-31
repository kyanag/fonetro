#ifndef J2ME_VM_HEAP_H
#define J2ME_VM_HEAP_H

#include "classfile/classfile.h"
#include "vm/value.h"

#include <stdbool.h>
#include <stdint.h>

#define SM_OBJECT_MAGIC 0x4f424a31u
#define SM_ARRAY_MAGIC 0x41525231u

typedef enum SmArrayKind {
    SM_ARRAY_BOOLEAN = 0,
    SM_ARRAY_BYTE,
    SM_ARRAY_CHAR,
    SM_ARRAY_SHORT,
    SM_ARRAY_INT,
    SM_ARRAY_LONG,
    SM_ARRAY_FLOAT,
    SM_ARRAY_DOUBLE,
    SM_ARRAY_REF
} SmArrayKind;

typedef struct SmFieldSlot {
    const CfClass *declaring;
    uint16_t index;
    SmValue value;
} SmFieldSlot;

typedef struct SmObject {
    uint32_t magic;
    const CfClass *clazz;
    SmFieldSlot *slots; /* keyed by (declaring class, field index) */
    uint16_t slot_count;
    uint16_t slot_capacity;
    struct SmObject *next;
} SmObject;

typedef struct SmArray {
    uint32_t magic;
    SmArrayKind element_kind;
    uint32_t length;
    SmValue *elements; /* one typed value per element */
    const CfClass *component_class; /* reference arrays only; may be NULL */
    struct SmArray *next;
} SmArray;

/* Static storage for one class.  The array is indexed like CfClass.fields. */
typedef struct SmClassState {
    const CfClass *clazz;
    SmValue *statics;
    bool initialized;
    bool initializing;
    struct SmClassState *next;
} SmClassState;

typedef struct SmHeap {
    SmObject *objects;
    SmArray *arrays;
    SmClassState *classes;
} SmHeap;

void sm_heap_init(SmHeap *heap);
void sm_heap_destroy(SmHeap *heap);

SmObject *sm_heap_new_object(SmHeap *heap, const CfClass *clazz);
SmArray *sm_heap_new_array(SmHeap *heap, SmArrayKind kind, uint32_t length);
SmArray *sm_heap_new_multiarray(SmHeap *heap, SmArrayKind leaf_kind,
                                const CfClass *leaf_component,
                                const uint32_t *lengths, int length_count);
SmClassState *sm_heap_class_state(SmHeap *heap, const CfClass *clazz);

bool sm_object_get_field(const SmObject *object, const CfClass *declaring,
                         uint16_t index, SmValue *out);
bool sm_object_set_field(SmObject *object, const CfClass *declaring,
                         uint16_t index, SmValue value);

bool sm_ref_is_object(const void *ref);
bool sm_ref_is_array(const void *ref);

#endif
