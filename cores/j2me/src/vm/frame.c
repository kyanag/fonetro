#include "vm/frame.h"

#include <stdlib.h>
#include <string.h>

void sm_frame_init(SmFrame *frame)
{
    if (frame == NULL) {
        return;
    }
    memset(frame, 0, sizeof(*frame));
}

bool sm_frame_alloc(SmFrame *frame, int max_stack, int max_locals)
{
    if (frame == NULL || max_stack < 0 || max_locals < 0) {
        return false;
    }
    sm_frame_destroy(frame);

    int stack_cap = max_stack < 8 ? 8 : max_stack;
    int locals_cap = max_locals < 1 ? 1 : max_locals;

    frame->stack = (SmValue *)calloc((size_t)stack_cap, sizeof(SmValue));
    frame->locals = (SmValue *)calloc((size_t)locals_cap, sizeof(SmValue));
    if (frame->stack == NULL || frame->locals == NULL) {
        sm_frame_destroy(frame);
        return false;
    }
    frame->stack_capacity = stack_cap;
    frame->locals_count = locals_cap;
    frame->sp = 0;
    frame->pc = 0;
    return true;
}

void sm_frame_destroy(SmFrame *frame)
{
    if (frame == NULL) {
        return;
    }
    free(frame->stack);
    free(frame->locals);
    memset(frame, 0, sizeof(*frame));
}

void sm_frame_reset(SmFrame *frame)
{
    if (frame == NULL) {
        return;
    }
    if (frame->stack != NULL) {
        memset(frame->stack, 0, (size_t)frame->stack_capacity * sizeof(SmValue));
    }
    if (frame->locals != NULL) {
        memset(frame->locals, 0,
               (size_t)frame->locals_count * sizeof(SmValue));
    }
    frame->sp = 0;
    frame->pc = 0;
}

void sm_frame_clear_stack(SmFrame *frame)
{
    if (frame == NULL) {
        return;
    }
    if (frame->stack != NULL) {
        memset(frame->stack, 0,
               (size_t)frame->stack_capacity * sizeof(SmValue));
    }
    frame->sp = 0;
}

bool sm_frame_push(SmFrame *frame, SmValue value)
{
    if (frame == NULL || frame->stack == NULL ||
        frame->sp >= frame->stack_capacity) {
        return false;
    }
    frame->stack[frame->sp++] = value;
    return true;
}

bool sm_frame_push_wide(SmFrame *frame, SmValue value)
{
    if (frame == NULL || frame->stack == NULL ||
        frame->sp > frame->stack_capacity - 2) {
        return false;
    }
    frame->stack[frame->sp++] = value;
    frame->stack[frame->sp++] = sm_value_void();
    return true;
}

bool sm_frame_pop(SmFrame *frame, SmValue *out)
{
    if (frame == NULL || out == NULL || frame->stack == NULL ||
        frame->sp <= 0) {
        return false;
    }
    *out = frame->stack[--frame->sp];
    return true;
}

bool sm_frame_pop_wide(SmFrame *frame, SmValue *out)
{
    if (frame == NULL || out == NULL || frame->stack == NULL ||
        frame->sp < 2) {
        return false;
    }
    *out = frame->stack[frame->sp - 2];
    frame->sp -= 2;
    return true;
}

bool sm_frame_get_local(SmFrame *frame, int index, SmValue *out)
{
    if (frame == NULL || out == NULL || frame->locals == NULL ||
        index < 0 || index >= frame->locals_count) {
        return false;
    }
    *out = frame->locals[index];
    return true;
}

bool sm_frame_set_local(SmFrame *frame, int index, SmValue value)
{
    if (frame == NULL || frame->locals == NULL ||
        index < 0 || index >= frame->locals_count) {
        return false;
    }
    frame->locals[index] = value;
    return true;
}

bool sm_frame_get_local_wide(SmFrame *frame, int index, SmValue *out)
{
    if (frame == NULL || out == NULL || frame->locals == NULL ||
        index < 0 || index + 1 >= frame->locals_count) {
        return false;
    }
    *out = frame->locals[index];
    return true;
}

bool sm_frame_set_local_wide(SmFrame *frame, int index, SmValue value)
{
    if (frame == NULL || frame->locals == NULL ||
        index < 0 || index + 1 >= frame->locals_count) {
        return false;
    }
    frame->locals[index] = value;
    frame->locals[index + 1] = sm_value_void();
    return true;
}
