#include "vm/clock.h"

#include "hal/thread.h"
#include "vm/thread.h"
#include "vm/vm.h"

#include <stddef.h>

/* Fixed epoch for frame mode.  It is deliberately not the host build date so
 * the same class can be replayed on another day and still see the same
 * java.util.Date values. */
#define SM_CLOCK_FRAME_EPOCH_MS ((int64_t)1700000000000LL)

static int64_t wall_now_ms(const SmVm *vm)
{
    return vm->clock_epoch_offset_ms + (int64_t)sm_os_now_ms();
}

void sm_clock_init(SmVm *vm)
{
    if (vm == NULL) {
        return;
    }
    vm->clock_mutex = sm_os_mutex_create();
    vm->clock_fps = 30;
    vm->clock_frame = 0;
    vm->clock_epoch_offset_ms =
        (int64_t)sm_os_wall_time_ms() - (int64_t)sm_os_now_ms();
    vm->clock_ms = wall_now_ms(vm);
}

void sm_clock_destroy(SmVm *vm)
{
    if (vm == NULL) {
        return;
    }
    if (vm->clock_mutex != NULL) {
        sm_os_mutex_destroy(vm->clock_mutex);
        vm->clock_mutex = NULL;
    }
}

void sm_clock_set_frame_mode(SmVm *vm, bool enabled, int fps)
{
    if (vm == NULL) {
        return;
    }
    if (fps < 1) {
        fps = 1;
    }
    sm_os_mutex_lock(vm->clock_mutex);
    vm->clock_frame_mode = enabled;
    vm->clock_fps = fps;
    vm->clock_frame = 0;
    vm->clock_main_guest_ms = 0;
    vm->clock_ms = enabled ? SM_CLOCK_FRAME_EPOCH_MS : wall_now_ms(vm);
    sm_os_mutex_unlock(vm->clock_mutex);
}

bool sm_clock_is_frame_mode(const SmVm *vm)
{
    return vm != NULL && vm->clock_frame_mode;
}

bool sm_clock_is_frame_driven(const SmVm *vm)
{
    return vm != NULL && vm->clock_frame_mode && vm->clock_frame_driven;
}

bool sm_clock_enter_main_guest(SmVm *vm)
{
    if (vm == NULL) {
        return false;
    }
    sm_os_mutex_lock(vm->clock_mutex);
    bool previous = vm->clock_main_guest;
    if (!previous) {
        vm->clock_main_guest_ms = 0;
    }
    vm->clock_main_guest = true;
    sm_os_mutex_unlock(vm->clock_mutex);
    /* The pump owns the token for its round: gated guest threads stay parked
     * until the quiesce/frame advance or an explicit host block.  Only the
     * frame barrier state changes here. */
    if (!previous) {
        sm_sched_frame_suspend(vm);
    }
    return previous;
}

void sm_clock_leave_main_guest(SmVm *vm, bool previous)
{
    if (vm == NULL) {
        return;
    }
    sm_os_mutex_lock(vm->clock_mutex);
    vm->clock_main_guest = previous;
    sm_os_mutex_unlock(vm->clock_mutex);
    if (!previous) {
        sm_sched_frame_resume(vm);
    }
}

int64_t sm_clock_advance_main_guest(SmVm *vm, int64_t milliseconds)
{
    if (vm == NULL) {
        return 0;
    }
    if (milliseconds < 1) {
        milliseconds = 1;
    }
    sm_os_mutex_lock(vm->clock_mutex);
    vm->clock_main_guest_ms += milliseconds;
    int64_t now = vm->clock_ms + vm->clock_main_guest_ms;
    sm_os_mutex_unlock(vm->clock_mutex);
    return now;
}

void sm_clock_set_frame_driven(SmVm *vm, bool driven)
{
    if (vm == NULL) {
        return;
    }
    sm_os_mutex_lock(vm->clock_mutex);
    vm->clock_frame_driven = driven;
    sm_os_mutex_unlock(vm->clock_mutex);
    /* Wake sleepers so they can re-check the stopped/frame state. */
    sm_sched_broadcast(vm);
}

void sm_clock_tick(SmVm *vm, uint32_t frame)
{
    if (vm == NULL) {
        return;
    }
    sm_os_mutex_lock(vm->clock_mutex);
    vm->clock_frame = frame;
    if (vm->clock_frame_mode) {
        int fps = vm->clock_fps > 0 ? vm->clock_fps : 1;
        vm->clock_ms =
            SM_CLOCK_FRAME_EPOCH_MS + (int64_t)frame * 1000 / (int64_t)fps;
        if (!vm->clock_main_guest) {
            vm->clock_main_guest_ms = 0;
        }
    } else {
        vm->clock_ms = wall_now_ms(vm);
    }
    sm_os_mutex_unlock(vm->clock_mutex);
    /* Thread.sleep()/Object.wait(ms) alarms are marked runnable by the
     * scheduler as one atomic event (deterministic wake order). */
    sm_sched_clock_advance(vm);
}

int64_t sm_clock_now_ms(const SmVm *vm)
{
    if (vm == NULL) {
        return 0;
    }
    if (!vm->clock_frame_mode) {
        return wall_now_ms(vm);
    }
    sm_os_mutex_lock(vm->clock_mutex);
    int64_t now = vm->clock_ms + vm->clock_main_guest_ms;
    sm_os_mutex_unlock(vm->clock_mutex);
    return now;
}
