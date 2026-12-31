#ifndef J2ME_VM_FRAME_H
#define J2ME_VM_FRAME_H

#include "vm/value.h"

#include <stdbool.h>

/* Activation record: locals + operand stack.  Long/double values occupy two
 * slots on both arrays, matching JVMS category-2 semantics. */
typedef struct SmFrame {
    SmValue *locals;
    int locals_count;

    SmValue *stack;
    int stack_capacity;
    int sp;

    int pc;
} SmFrame;

void sm_frame_init(SmFrame *frame);
bool sm_frame_alloc(SmFrame *frame, int max_stack, int max_locals);
void sm_frame_destroy(SmFrame *frame);
void sm_frame_reset(SmFrame *frame);
void sm_frame_clear_stack(SmFrame *frame);

bool sm_frame_push(SmFrame *frame, SmValue value);
bool sm_frame_push_wide(SmFrame *frame, SmValue value);
bool sm_frame_pop(SmFrame *frame, SmValue *out);
bool sm_frame_pop_wide(SmFrame *frame, SmValue *out);

bool sm_frame_get_local(SmFrame *frame, int index, SmValue *out);
bool sm_frame_set_local(SmFrame *frame, int index, SmValue value);
bool sm_frame_get_local_wide(SmFrame *frame, int index, SmValue *out);
bool sm_frame_set_local_wide(SmFrame *frame, int index, SmValue value);

#endif
