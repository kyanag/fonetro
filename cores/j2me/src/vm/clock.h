#ifndef J2ME_VM_CLOCK_H
#define J2ME_VM_CLOCK_H

#include "vm/vm.h"

#include <stdint.h>

/* Optional frame-driven clock.
 *
 * Wall mode (the default) preserves the historical host behaviour:
 * System.currentTimeMillis() follows the HAL millisecond clock.  Frame mode
 * makes guest time a pure function of the host frame index, so key scripts and
 * a guest run loop cannot depend on how fast the host happened to paint.
 *
 * The frame driver is enabled only while the host frame loop is running.
 * Before the loop (for example during startApp) sleeps fall back to wall time
 * so a guest cannot deadlock waiting for a frame that will never advance. */
void sm_clock_init(SmVm *vm);
void sm_clock_destroy(SmVm *vm);

void sm_clock_set_frame_mode(SmVm *vm, bool enabled, int fps);
bool sm_clock_is_frame_mode(const SmVm *vm);
bool sm_clock_is_frame_driven(const SmVm *vm);
void sm_clock_set_frame_driven(SmVm *vm, bool driven);
/* While the host is itself executing guest code (keyPressed/paint/
 * callSerially), background sleeps must not wait for a future frame: the pump
 * cannot tick until that call returns.  Nested entries preserve the previous
 * value. */
bool sm_clock_enter_main_guest(SmVm *vm);
void sm_clock_leave_main_guest(SmVm *vm, bool previous);
/* Advance the tiny main-guest wait clock.  Some games busy-wait on
 * System.currentTimeMillis() inside keyPressed(); a frozen frame clock would
 * never let that loop finish.  Each such call (and a main-thread sleep) moves
 * this counter by a fixed amount, making the wait finite and repeatable. */
int64_t sm_clock_advance_main_guest(SmVm *vm, int64_t milliseconds);

/* Publish the logical time for a frame.  The host calls this at the start of
 * frame 0 and after each frame with frame + 1. */
void sm_clock_tick(SmVm *vm, uint32_t frame);

int64_t sm_clock_now_ms(const SmVm *vm);

#endif
