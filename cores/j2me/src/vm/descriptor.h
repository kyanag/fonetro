#ifndef J2ME_VM_DESCRIPTOR_H
#define J2ME_VM_DESCRIPTOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SM_MAX_PARAMS 256

typedef struct SmMethodDescriptor {
    int param_count;
    int param_slots;
    bool param_wide[SM_MAX_PARAMS];
    bool returns_void;
    bool returns_wide;
} SmMethodDescriptor;

/* JVMS 4.3 method descriptor parser.  long/double parameters occupy two
 * slots; arrays and references occupy one. */
bool sm_descriptor_parse(const uint8_t *descriptor, size_t length,
                         SmMethodDescriptor *out);

#endif
