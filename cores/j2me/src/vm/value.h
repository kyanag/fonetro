#ifndef J2ME_VM_VALUE_H
#define J2ME_VM_VALUE_H

#include <stdint.h>
#include <string.h>

/* One JVM value slot.  The C# oracle stores int/float in one 64-bit word and
 * long/double raw bits in the same word; C mirrors that layout so the VM can
 * be ported without reinterpretation.  Category-2 values occupy two frame
 * slots (the second slot is SM_VALUE_VOID). */
typedef enum SmValueTag {
    SM_VALUE_VOID = 0,
    SM_VALUE_INT,
    SM_VALUE_LONG,
    SM_VALUE_FLOAT,
    SM_VALUE_DOUBLE,
    SM_VALUE_REF
} SmValueTag;

typedef struct SmValue {
    SmValueTag tag;
    union {
        int32_t i;
        int64_t j;
        uint32_t f_bits;
        uint64_t d_bits;
        void *ref;
    } as;
} SmValue;

static inline SmValue sm_value_void(void)
{
    SmValue v;
    memset(&v, 0, sizeof(v));
    v.tag = SM_VALUE_VOID;
    return v;
}

static inline SmValue sm_value_int(int32_t value)
{
    SmValue v = sm_value_void();
    v.tag = SM_VALUE_INT;
    v.as.i = value;
    return v;
}

static inline SmValue sm_value_long(int64_t value)
{
    SmValue v = sm_value_void();
    v.tag = SM_VALUE_LONG;
    v.as.j = value;
    return v;
}

static inline SmValue sm_value_float(float value)
{
    SmValue v = sm_value_void();
    v.tag = SM_VALUE_FLOAT;
    memcpy(&v.as.f_bits, &value, sizeof(value));
    return v;
}

static inline SmValue sm_value_double(double value)
{
    SmValue v = sm_value_void();
    v.tag = SM_VALUE_DOUBLE;
    memcpy(&v.as.d_bits, &value, sizeof(value));
    return v;
}

static inline SmValue sm_value_ref(void *value)
{
    SmValue v = sm_value_void();
    v.tag = SM_VALUE_REF;
    v.as.ref = value;
    return v;
}

static inline int32_t sm_value_as_int(SmValue v)
{
    return v.as.i;
}

static inline int64_t sm_value_as_long(SmValue v)
{
    return v.as.j;
}

static inline float sm_value_as_float(SmValue v)
{
    float f = 0.0f;
    memcpy(&f, &v.as.f_bits, sizeof(f));
    return f;
}

static inline double sm_value_as_double(SmValue v)
{
    double d = 0.0;
    memcpy(&d, &v.as.d_bits, sizeof(d));
    return d;
}

static inline void *sm_value_as_ref(SmValue v)
{
    return v.as.ref;
}

static inline int sm_value_is_wide(SmValue v)
{
    return v.tag == SM_VALUE_LONG || v.tag == SM_VALUE_DOUBLE;
}

#endif
