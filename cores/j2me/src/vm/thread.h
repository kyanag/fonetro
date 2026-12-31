#ifndef J2ME_VM_THREAD_H
#define J2ME_VM_THREAD_H

#include "vm/vm.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct SmScheduler SmScheduler;

/* The scheduler owns one deterministic guest token.  Every outermost
 * sm_interpret() call acquires it; native Thread.sleep/join/yield release it
 * so another guest thread can run. */
bool sm_sched_init(SmVm *vm);
void sm_sched_destroy(SmVm *vm);

bool sm_sched_enter(SmVm *vm);
void sm_sched_leave(SmVm *vm);
/* Release every nested guest-entry level for blocking host I/O, then restore
 * the same nesting when the call returns.  A plain leave() only decrements
 * one level; native calls inside a nested sm_interpret() would otherwise keep
 * the token and stall the frame pump while the host blocks. */
int sm_sched_blocking_leave(SmVm *vm);
bool sm_sched_blocking_enter(SmVm *vm, int depth);
bool sm_sched_stopping(const SmVm *vm);
/* Let runnable background guest threads run (in frame-barrier quanta) before
 * the host enters paint: the oracle's frame pump waits for the guest world to
 * go quiet first (F34).  Bounded by max_rounds so a spinning thread cannot
 * starve the host. */
void sm_sched_frame_quiesce(SmVm *vm, int max_rounds);
bool sm_sched_guest_runnable(SmVm *vm);

void sm_sched_yield(SmVm *vm);
bool sm_sched_sleep(SmVm *vm, int64_t milliseconds);
bool sm_sched_join(SmVm *vm, SmObject *target);
void sm_sched_interrupt(SmVm *vm, SmObject *target);

/* Monitors and java.lang.Object.wait/notify.  Monitors are keyed by the raw
 * reference (objects and arrays are both legal Java monitors).  enter/exit
 * return false when the VM is stopping (enter) or when the current thread
 * does not own the monitor (exit).  wait returns false only when the VM
 * stops; *interrupted reports whether the thread was interrupted (the flag
 * is consumed, matching Object.wait). */
bool sm_sched_monitor_enter(SmVm *vm, void *monitor);
bool sm_sched_monitor_exit(SmVm *vm, void *monitor);
bool sm_sched_monitor_holds(SmVm *vm, void *monitor);
bool sm_sched_wait(SmVm *vm, void *monitor, int64_t milliseconds,
                   bool *interrupted);
void sm_sched_notify(SmVm *vm, void *monitor, bool all);
/* Wake all guest threads waiting on scheduler sleep/join conditions.  Used
 * when the clock mode changes; the per-frame path uses
 * sm_sched_clock_advance() instead. */
void sm_sched_broadcast(SmVm *vm);
/* Diagnostic counts for hang/leak triage (SHARME_TRACE=main). */
void sm_sched_debug_counts(SmVm *vm, int *monitors, int *threads,
                           unsigned long long *handoffs);
/* Frame-clock advance: mark every due sleep/timeout alarm runnable as one
 * atomic scheduler event (deterministic wake order).  The frame advance then
 * releases them under the barrier in thread-id order.  Called from
 * sm_clock_tick(). */
void sm_sched_clock_advance(SmVm *vm);

/* Optional frame barrier used by --clock frame --no-sleep.  Each non-main
 * guest thread gets `quanta` scheduler quanta (4096 bytecodes each) per host
 * frame, or parks immediately if it sleeps/joins.  The host advances the
 * epoch and waits for every thread to acknowledge it before starting the next
 * frame; this keeps a fast, non-sleeping host from racing ahead of guest
 * threads. */
void sm_sched_frame_begin(SmVm *vm, int quanta);
void sm_sched_frame_wait(SmVm *vm);
void sm_sched_frame_advance(SmVm *vm);
/* Temporarily let guest threads run without the per-frame quantum gate while a
 * host-driven guest callback (keyPressed/paint/callSerially) is executing. */
void sm_sched_frame_suspend(SmVm *vm);
void sm_sched_frame_resume(SmVm *vm);
void sm_sched_frame_end(SmVm *vm);
int sm_sched_active_count(const SmVm *vm);

/* Guest identity for Thread.currentThread().  Creates a Thread object lazily
 * for the host thread that first enters guest code. */
SmObject *sm_sched_current_object(SmVm *vm);
bool sm_sched_is_main_thread(SmVm *vm);
bool sm_sched_start(SmVm *vm, SmObject *target);

#endif
