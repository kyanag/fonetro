#include "vm/thread.h"

#include "hal/thread.h"
#include "vm/class_registry.h"
#include "vm/clock.h"
#include "vm/heap.h"
#include "vm/interpreter.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- deterministic guest scheduler ---------------------------------------
 *
 * Guest code is serialised by one token.  The rules are the C port of the
 * oracle's Vm/Scheduler.cs contract (docs/architecture.md 5.1 item 2):
 *
 *   - hand-off points: interpreter yield (fixed 4096-bytecode budget),
 *     blocking (sleep/join/wait/monitor) and leaving guest code;
 *   - the next holder is the runnable thread with the smallest id greater
 *     than the last holder, wrapping to the smallest id -- thread creation
 *     order, never OS wake order;
 *   - guest monitors are FIFO queues with direct ownership hand-off;
 *   - frame-clock alarms (sleep deadlines, timed wait) are driven by the host
 *     clock tick, which marks every due thread runnable as one atomic
 *     scheduler event.
 *
 * Thread.start() registers the new thread as runnable before the OS thread
 * exists, so a starter can never race past a new thread (the oracle's F33
 * fix).  The frame barrier still gives each non-main thread `frame_quanta`
 * quanta per host frame.
 *
 * Wall-clock mode keeps working without promising determinism (the oracle
 * makes the same exception); the frame-clock harness is the deterministic
 * path.
 */

typedef enum SmThreadState {
    SM_TH_DEAD = 0,
    SM_TH_OUTSIDE,  /* host code: between callbacks, or just left guest code */
    SM_TH_PARKED,   /* blocked on an event (monitor/join/wait/sleep/frame gate) */
    SM_TH_RUNNABLE, /* wants the token */
    SM_TH_RUNNING   /* holds the token */
} SmThreadState;

typedef struct SmGuestThread SmGuestThread;

typedef struct SmMonitor {
    const void *key;
    SmGuestThread *owner;
    int depth;
    SmGuestThread *entry_head; /* FIFO: waiting for the monitor */
    SmGuestThread *entry_tail;
    SmGuestThread *wait_head; /* FIFO: Object.wait set */
    SmGuestThread *wait_tail;
    struct SmMonitor *next;
} SmMonitor;

struct SmGuestThread {
    struct SmScheduler *scheduler;
    SmVm *vm;
    SmObject *object; /* java/lang/Thread object; NULL for the host main */
    SmOsThread *os;
    bool alive;
    bool started;
    bool is_main;
    int id;

    SmThreadState state;
    bool granted; /* token mailbox: a hand-off may precede the waiter */
    SmOsCond *gate; /* per-thread wake-up channel for the token */

    /* Park bookkeeping.  park_deadline_ms lives in the clock domain when the
     * frame clock is driven (-1 = no alarm). */
    int64_t park_deadline_ms;
    bool sleep_wall;
    bool sleeping;
    bool joining;
    bool waiting;
    bool monitor_blocked;
    bool wait_notified;
    SmMonitor *wait_monitor;
    int saved_monitor_depth;
    struct SmGuestThread *joiners;    /* threads parked in join(this) */
    struct SmGuestThread *join_next;  /* target's joiner list */
    struct SmGuestThread *queue_next; /* monitor entry/wait FIFO link */

    /* Frame barrier state: acknowledgements and quantum budget per epoch. */
    bool frame_blocked;
    uint32_t frame_ack_epoch;
    int frame_quanta_done;

    struct SmGuestThread *next;
};

struct SmScheduler {
    SmOsMutex *mutex;
    SmOsCond *cond;
    SmGuestThread *threads;
    SmMonitor *monitors;
    SmGuestThread *running;
    SmGuestThread *main_thread;
    int next_id;
    int turn; /* last granted thread id */
    bool stopping;
    bool frame_barrier;
    bool frame_barrier_enabled;
    bool frame_bypass;
    bool main_waiting;
    uint32_t frame_epoch;
    int frame_quanta;
    uint64_t handoffs;
};

static _Thread_local SmGuestThread *g_self;
static _Thread_local int g_depth;
static uint64_t g_grant_timeouts;
static uint64_t g_frame_timeouts;
static uint64_t g_grant_wait_ms;
static uint64_t g_frame_wait_ms;
static uint64_t g_seq_hash = 1469598103934665603ULL;

static bool sched_trace(const char *word)
{
    const char *trace = getenv("SHARME_TRACE");
    return trace != NULL && strstr(trace, word) != NULL;
}

static const CfClass *thread_class(const SmVm *vm)
{
    return sm_class_registry_find_cstr(&vm->classes, "java/lang/Thread");
}

static bool thread_set_int(const SmVm *vm, SmObject *object,
                           const char *name, int32_t value)
{
    const CfClass *clazz = thread_class(vm);
    if (clazz == NULL || object == NULL) {
        return false;
    }
    int field = cf_find_field(clazz, name, "I");
    if (field < 0) {
        return false;
    }
    return sm_object_set_field(object, clazz, (uint16_t)field,
                               sm_value_int(value));
}

static int32_t thread_get_int(const SmVm *vm, const SmGuestThread *thread,
                              const char *name)
{
    const CfClass *clazz = thread_class(vm);
    if (clazz == NULL || thread == NULL || thread->object == NULL) {
        return 0;
    }
    int field = cf_find_field(clazz, name, "I");
    SmValue stored;
    if (field < 0 ||
        !sm_object_get_field(thread->object, clazz, (uint16_t)field,
                             &stored)) {
        return 0;
    }
    return sm_value_as_int(stored);
}

static SmGuestThread *sched_self(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return NULL;
    }
    if (g_self != NULL && g_self->scheduler == vm->scheduler) {
        return g_self;
    }
    return vm->scheduler->main_thread;
}

static SmGuestThread *sched_find_locked(SmScheduler *scheduler,
                                        SmObject *object)
{
    if (scheduler == NULL || object == NULL) {
        return NULL;
    }
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (thread->object == object) {
            return thread;
        }
    }
    return NULL;
}

static SmMonitor *sched_monitor_find_locked(SmScheduler *scheduler,
                                            const void *key)
{
    if (scheduler == NULL || key == NULL) {
        return NULL;
    }
    for (SmMonitor *monitor = scheduler->monitors; monitor != NULL;
         monitor = monitor->next) {
        if (monitor->key == key) {
            return monitor;
        }
    }
    return NULL;
}

static SmMonitor *sched_monitor_get_locked(SmScheduler *scheduler,
                                           const void *key)
{
    SmMonitor *monitor = sched_monitor_find_locked(scheduler, key);
    if (monitor != NULL) {
        return monitor;
    }
    monitor = (SmMonitor *)calloc(1, sizeof(*monitor));
    if (monitor == NULL) {
        return NULL;
    }
    monitor->key = key;
    monitor->next = scheduler->monitors;
    scheduler->monitors = monitor;
    return monitor;
}

static void sched_queue_append(SmGuestThread **head, SmGuestThread **tail,
                               SmGuestThread *thread)
{
    thread->queue_next = NULL;
    if (*tail != NULL) {
        (*tail)->queue_next = thread;
    } else {
        *head = thread;
    }
    *tail = thread;
}

static SmGuestThread *sched_queue_pop(SmGuestThread **head,
                                      SmGuestThread **tail)
{
    SmGuestThread *thread = *head;
    if (thread == NULL) {
        return NULL;
    }
    *head = thread->queue_next;
    if (*head == NULL) {
        *tail = NULL;
    }
    thread->queue_next = NULL;
    return thread;
}

static void sched_queue_remove(SmGuestThread **head, SmGuestThread **tail,
                               SmGuestThread *thread)
{
    SmGuestThread **link = head;
    while (*link != NULL) {
        if (*link == thread) {
            *link = thread->queue_next;
            thread->queue_next = NULL;
            if (*tail == thread) {
                *tail = NULL;
                for (SmGuestThread *scan = *head; scan != NULL;
                     scan = scan->queue_next) {
                    *tail = scan;
                }
            }
            return;
        }
        link = &(*link)->queue_next;
    }
}

static void sched_signal_all_locked(SmScheduler *scheduler)
{
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (thread->gate != NULL) {
            sm_os_cond_signal(thread->gate);
        }
    }
    sm_os_cond_broadcast(scheduler->cond);
}

/* Deterministic round-robin: the runnable thread with the smallest id
 * strictly greater than the last holder wins; if none, the smallest id. */
static SmGuestThread *sched_pick_locked(SmScheduler *scheduler)
{
    SmGuestThread *best = NULL;
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (thread->state != SM_TH_RUNNABLE || thread->id <= scheduler->turn) {
            continue;
        }
        if (best == NULL || thread->id < best->id) {
            best = thread;
        }
    }
    if (best != NULL) {
        return best;
    }
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (thread->state != SM_TH_RUNNABLE) {
            continue;
        }
        if (best == NULL || thread->id < best->id) {
            best = thread;
        }
    }
    return best;
}

/* Grant the token to the next runnable thread.  Under the scheduler mutex.
 * The host barrier waiter is always notified: a thread parking at the frame
 * gate can make the barrier ready without granting the token to anyone. */
static void sched_handoff_locked(SmVm *vm)
{
    SmScheduler *scheduler = vm->scheduler;
    if (scheduler == NULL || scheduler->stopping) {
        return;
    }
    if (scheduler->running == NULL) {
        SmGuestThread *pick = sched_pick_locked(scheduler);
        if (pick != NULL) {
            scheduler->handoffs++;
            scheduler->running = pick;
            scheduler->turn = pick->id;
            pick->state = SM_TH_RUNNING;
            pick->granted = true;
            g_seq_hash = (g_seq_hash ^ (uint64_t)(uint32_t)pick->id) *
                         1099511628211ULL;
            /* Start the quantum of the current frame on the first grant. */
            if (scheduler->frame_barrier && !pick->is_main &&
                pick->frame_ack_epoch != scheduler->frame_epoch) {
                pick->frame_ack_epoch = scheduler->frame_epoch;
                pick->frame_quanta_done = 0;
            }
            if (sched_trace("schedlog")) {
                fprintf(stderr, "j2me: trace: sched grant id=%d\n",
                        pick->id);
                fflush(stderr);
            }
            if (pick->gate != NULL) {
                sm_os_cond_signal(pick->gate);
            }
        }
    }
    /* The host barrier waiter re-checks readiness. */
    sm_os_cond_broadcast(scheduler->cond);
}

/* Wait until this thread owns the token again (a hand-off may already have
 * happened).  Under the scheduler mutex. */
static void sched_dump_locked(SmVm *vm, const char *where)
{
    SmScheduler *scheduler = vm->scheduler;
    fprintf(stderr,
            "j2me: trace: sched wait graph (%s) epoch=%u running=%d "
            "turn=%d now=%lld\n",
            where, (unsigned)scheduler->frame_epoch,
            scheduler->running != NULL ? scheduler->running->id : -1,
            scheduler->turn, (long long)sm_clock_now_ms(vm));
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        fprintf(stderr,
                "j2me: trace:   id=%d state=%d ack=%u quanta=%d "
                "gated=%d sleeping=%d join=%d wait=%d mon=%d granted=%d "
                "deadline=%lld\n",
                thread->id, (int)thread->state,
                (unsigned)thread->frame_ack_epoch, thread->frame_quanta_done,
                thread->frame_blocked ? 1 : 0, thread->sleeping ? 1 : 0,
                thread->joining ? 1 : 0, thread->waiting ? 1 : 0,
                thread->monitor_blocked ? 1 : 0, thread->granted ? 1 : 0,
                (long long)thread->park_deadline_ms);
    }
    fflush(stderr);
}

static bool sched_wait_grant_locked(SmVm *vm, SmGuestThread *self)
{
    SmScheduler *scheduler = vm->scheduler;
    int64_t last_dump = (int64_t)sm_os_now_ms();
    while (!scheduler->stopping && !self->granted) {
        if (sched_trace("sched")) {
            const int64_t now = (int64_t)sm_os_now_ms();
            if (now - last_dump >= 1000) {
                last_dump = now;
                sched_dump_locked(vm, "grant-wait");
            }
        }
        const uint64_t wait_start = sm_os_now_ms();
        const bool signaled =
            sm_os_cond_timedwait(self->gate, scheduler->mutex, 300);
        g_grant_wait_ms += sm_os_now_ms() - wait_start;
        if (!signaled) {
            g_grant_timeouts++;
            if (sched_trace("sched") && g_grant_timeouts <= 3) {
                sched_dump_locked(vm, "grant-timeout");
            }
        }
    }
    if (scheduler->stopping) {
        return false;
    }
    self->granted = false;
    self->state = SM_TH_RUNNING;
    return true;
}

/* Release the token and enter `state`.  Under the scheduler mutex. */
static void sched_park_locked(SmVm *vm, SmGuestThread *self,
                              SmThreadState state, int64_t deadline)
{
    SmScheduler *scheduler = vm->scheduler;
    self->state = state;
    self->park_deadline_ms = deadline;
    if (scheduler->running == self) {
        scheduler->running = NULL;
    }
    sched_handoff_locked(vm);
}

static void sched_wake_locked(SmVm *vm, SmGuestThread *thread)
{
    if (thread == NULL || thread->state == SM_TH_DEAD ||
        thread->state == SM_TH_RUNNING) {
        return;
    }
    thread->state = SM_TH_RUNNABLE;
    thread->park_deadline_ms = -1;
    if (thread->gate != NULL) {
        sm_os_cond_signal(thread->gate);
    }
    sched_handoff_locked(vm);
}

static bool sched_frame_ready_locked(SmVm *vm, SmScheduler *scheduler)
{
    if (scheduler == NULL || !scheduler->frame_barrier) {
        return true;
    }
    const int64_t now = sm_clock_now_ms(vm);
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (!thread->alive || thread->is_main) {
            continue;
        }
        if (thread->state == SM_TH_DEAD || thread->state == SM_TH_OUTSIDE) {
            continue;
        }
        if (thread->state == SM_TH_PARKED) {
            if (thread->frame_blocked) {
                continue; /* parked at the frame gate: quantum done */
            }
            if (thread->sleeping) {
                if (thread->sleep_wall || thread->park_deadline_ms > now) {
                    continue; /* alarm in the future: unavailable */
                }
                return false; /* due alarm: let it run first */
            }
            if (thread->joining || thread->waiting ||
                thread->monitor_blocked) {
                continue; /* blocked on an event: unavailable */
            }
            return false;
        }
        if (thread->frame_ack_epoch != scheduler->frame_epoch) {
            return false;
        }
        if (thread->frame_quanta_done < scheduler->frame_quanta) {
            return false;
        }
    }
    return true;
}

/* Mark every due frame-clock alarm runnable.  The clock can move between the
 * host tick (sm_sched_clock_advance) and a barrier wait because a main-thread
 * callback advanced clock_main_guest_ms, so the barrier re-checks here. */
static void sched_wake_due_locked(SmVm *vm, SmScheduler *scheduler)
{
    const int64_t now = sm_clock_now_ms(vm);
    bool woke = false;
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (thread->state != SM_TH_PARKED || thread->sleep_wall ||
            thread->frame_blocked || thread->joining || thread->waiting ||
            thread->monitor_blocked) {
            continue;
        }
        if (thread->park_deadline_ms >= 0 &&
            thread->park_deadline_ms <= now) {
            thread->state = SM_TH_RUNNABLE;
            if (thread->gate != NULL) {
                sm_os_cond_signal(thread->gate);
            }
            woke = true;
        }
    }
    if (woke) {
        sched_handoff_locked(vm);
    }
}

static bool sched_frame_wait_locked(SmVm *vm, SmScheduler *scheduler)
{
    int64_t last_dump = (int64_t)sm_os_now_ms();
    while (!scheduler->stopping) {
        sched_wake_due_locked(vm, scheduler);
        if (sched_frame_ready_locked(vm, scheduler)) {
            break;
        }
        if (sched_trace("sched")) {
            const int64_t now = (int64_t)sm_os_now_ms();
            if (now - last_dump >= 1000) {
                last_dump = now;
                sched_dump_locked(vm, "frame-block");
            }
        }
        const uint64_t wait_start = sm_os_now_ms();
        const bool signaled =
            sm_os_cond_timedwait(scheduler->cond, scheduler->mutex, 300);
        g_frame_wait_ms += sm_os_now_ms() - wait_start;
        if (!signaled) {
            g_frame_timeouts++;
            if (sched_trace("sched") && g_frame_timeouts <= 3) {
                sched_dump_locked(vm, "frame-timeout");
            }
        }
    }
    return !scheduler->stopping;
}

static void sched_monitor_maybe_free_locked(SmScheduler *scheduler,
                                            SmMonitor *monitor)
{
    if (monitor == NULL || monitor->owner != NULL ||
        monitor->entry_head != NULL || monitor->wait_head != NULL) {
        return;
    }
    /* notify() removes the waiter from wait_head before it has had a chance
     * to run and re-acquire the monitor.  A notifier can exit in that window;
     * freeing the monitor here leaves the woken thread with a dangling
     * pointer, and its monitorexit later reports IllegalMonitorStateException.
     * Keep the monitor until every thread that still references it as
     * wait_monitor has finished re-acquiring. */
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (thread->wait_monitor == monitor) {
            return;
        }
    }
    SmMonitor **link = &scheduler->monitors;
    while (*link != NULL) {
        if (*link == monitor) {
            *link = monitor->next;
            free(monitor);
            return;
        }
        link = &(*link)->next;
    }
}

/* Release every thread parked at the frame gate (a new frame epoch or an
 * explicit host release).  Atomic under the mutex. */
static void sched_release_gates_locked(SmVm *vm, SmScheduler *scheduler)
{
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (thread->frame_blocked) {
            thread->frame_blocked = false;
            thread->state = SM_TH_RUNNABLE;
        }
    }
    sched_signal_all_locked(scheduler);
    sched_handoff_locked(vm);
}

static void sched_frame_bump_locked(SmVm *vm, SmScheduler *scheduler)
{
    scheduler->frame_epoch++;
    if (scheduler->frame_epoch == 0) {
        scheduler->frame_epoch = 1;
    }
    /* Readiness for the new epoch must require each gated thread to run and
     * acknowledge it, not depend on when the OS thread happens to wake. */
    sched_release_gates_locked(vm, scheduler);
}

bool sm_sched_init(SmVm *vm)
{
    if (vm == NULL) {
        return false;
    }
    SmScheduler *scheduler = (SmScheduler *)calloc(1, sizeof(*scheduler));
    if (scheduler == NULL) {
        return false;
    }
    scheduler->mutex = sm_os_mutex_create();
    scheduler->cond = sm_os_cond_create();
    if (scheduler->mutex == NULL || scheduler->cond == NULL) {
        sm_os_mutex_destroy(scheduler->mutex);
        sm_os_cond_destroy(scheduler->cond);
        free(scheduler);
        return false;
    }
    SmGuestThread *main_thread =
        (SmGuestThread *)calloc(1, sizeof(*main_thread));
    if (main_thread == NULL) {
        sm_os_mutex_destroy(scheduler->mutex);
        sm_os_cond_destroy(scheduler->cond);
        free(scheduler);
        return false;
    }
    main_thread->scheduler = scheduler;
    main_thread->vm = vm;
    main_thread->alive = true;
    main_thread->started = true;
    main_thread->is_main = true;
    main_thread->state = SM_TH_OUTSIDE;
    main_thread->park_deadline_ms = -1;
    main_thread->gate = sm_os_cond_create();
    if (main_thread->gate == NULL) {
        free(main_thread);
        sm_os_mutex_destroy(scheduler->mutex);
        sm_os_cond_destroy(scheduler->cond);
        free(scheduler);
        return false;
    }
    main_thread->id = scheduler->next_id++;
    scheduler->main_thread = main_thread;
    scheduler->threads = main_thread;
    scheduler->turn = -1;
    vm->scheduler = scheduler;
    g_self = main_thread;
    g_depth = 0;
    return true;
}

void sm_sched_destroy(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    vm->stopping = true;
    sm_os_mutex_lock(scheduler->mutex);
    scheduler->stopping = true;
    sched_signal_all_locked(scheduler);
    sm_os_mutex_unlock(scheduler->mutex);

    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (thread->is_main || thread->os == NULL) {
            continue;
        }
        if (!sm_os_thread_join_timeout(thread->os, 2000)) {
            /* A guest thread stuck in native/blocked code must not keep the
             * host process alive after the VM is stopped.  This is a host
             * shutdown fallback; device scheduling will use FreeRTOS tasks. */
            sm_os_thread_terminate(thread->os);
            sm_os_thread_join(thread->os);
        }
        thread->os = NULL;
    }

    const bool self_in_scheduler =
        g_self != NULL && g_self->scheduler == scheduler;
    SmGuestThread *thread = scheduler->threads;
    while (thread != NULL) {
        SmGuestThread *next = thread->next;
        sm_os_cond_destroy(thread->gate);
        free(thread);
        thread = next;
    }
    SmMonitor *monitor = scheduler->monitors;
    while (monitor != NULL) {
        SmMonitor *next = monitor->next;
        free(monitor);
        monitor = next;
    }
    sm_os_mutex_destroy(scheduler->mutex);
    sm_os_cond_destroy(scheduler->cond);
    if (sched_trace("sched")) {
        fprintf(stderr,
                "j2me: trace: sched stats handoffs=%llu seq=%016llx "
                "grant_timeouts=%llu frame_timeouts=%llu grant_wait_ms=%llu "
                "frame_wait_ms=%llu\n",
                (unsigned long long)scheduler->handoffs,
                (unsigned long long)g_seq_hash,
                (unsigned long long)g_grant_timeouts,
                (unsigned long long)g_frame_timeouts,
                (unsigned long long)g_grant_wait_ms,
                (unsigned long long)g_frame_wait_ms);
        fflush(stderr);
    }
    free(scheduler);
    vm->scheduler = NULL;
    if (self_in_scheduler) {
        g_self = NULL;
    }
    g_depth = 0;
}

void sm_sched_frame_begin(SmVm *vm, int quanta)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    if (quanta < 1) {
        quanta = 1;
    }
    sm_os_mutex_lock(scheduler->mutex);
    scheduler->frame_barrier = true;
    scheduler->frame_barrier_enabled = true;
    scheduler->frame_quanta = quanta;
    sched_frame_bump_locked(vm, scheduler);
    sm_os_mutex_unlock(scheduler->mutex);
}

void sm_sched_frame_wait(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    (void)sched_frame_wait_locked(vm, scheduler);
    sm_os_mutex_unlock(scheduler->mutex);
}

void sm_sched_frame_advance(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    if (!scheduler->frame_barrier) {
        sm_os_mutex_unlock(scheduler->mutex);
        return;
    }
    sched_frame_bump_locked(vm, scheduler);
    (void)sched_frame_wait_locked(vm, scheduler);
    sm_os_mutex_unlock(scheduler->mutex);
}

void sm_sched_frame_suspend(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    scheduler->frame_barrier = false;
    /* Gated threads stay parked: the host round owns the token and only the
     * frame pump (or an explicit host block) releases them. */
    sm_os_mutex_unlock(scheduler->mutex);
}

void sm_sched_frame_resume(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    if (scheduler->frame_barrier_enabled) {
        scheduler->frame_barrier = true;
        sched_signal_all_locked(scheduler);
    }
    sm_os_mutex_unlock(scheduler->mutex);
}

void sm_sched_frame_end(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    scheduler->frame_barrier = false;
    scheduler->frame_barrier_enabled = false;
    sched_signal_all_locked(scheduler);
    sm_os_mutex_unlock(scheduler->mutex);
}

bool sm_sched_enter(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return true;
    }
    if (g_depth > 0) {
        g_depth++;
        return true;
    }
    SmScheduler *scheduler = vm->scheduler;
    SmGuestThread *self = sched_self(vm);
    if (self == NULL) {
        return false;
    }
    g_self = self;
    sm_os_mutex_lock(scheduler->mutex);
    if (self->is_main) {
        scheduler->main_waiting = true;
    }
    self->state = SM_TH_RUNNABLE;
    self->park_deadline_ms = -1;
    sched_handoff_locked(vm);
    const bool ok = sched_wait_grant_locked(vm, self);
    if (self->is_main) {
        scheduler->main_waiting = false;
    }
    if (ok) {
        g_depth = 1;
    }
    sm_os_mutex_unlock(scheduler->mutex);
    return ok;
}

void sm_sched_leave(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL || g_depth == 0) {
        return;
    }
    if (g_depth > 1) {
        g_depth--;
        return;
    }
    g_depth = 0;
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    SmGuestThread *self = g_self;
    if (self != NULL) {
        if (scheduler->running == self) {
            scheduler->running = NULL;
        }
        self->state = SM_TH_OUTSIDE;
        self->granted = false;
        self->park_deadline_ms = -1;
        sched_handoff_locked(vm);
    }
    sm_os_mutex_unlock(scheduler->mutex);
}

int sm_sched_blocking_leave(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return 0;
    }
    const int depth = g_depth;
    for (int i = 0; i < depth; i++) {
        sm_sched_leave(vm);
    }
    return depth;
}

bool sm_sched_blocking_enter(SmVm *vm, int depth)
{
    if (depth <= 0) {
        return true;
    }
    if (!sm_sched_enter(vm)) {
        return false;
    }
    for (int i = 1; i < depth; i++) {
        (void)sm_sched_enter(vm);
    }
    return true;
}

bool sm_sched_stopping(const SmVm *vm)
{
    return vm != NULL && (vm->stopping ||
                          (vm->scheduler != NULL &&
                           vm->scheduler->stopping));
}

bool sm_sched_guest_runnable(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return false;
    }
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    bool runnable = false;
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (!thread->alive || thread->is_main) {
            continue;
        }
        if (thread->state == SM_TH_RUNNABLE ||
            thread->state == SM_TH_RUNNING) {
            runnable = true;
            break;
        }
        if (thread->state == SM_TH_PARKED) {
            if (thread->frame_blocked) {
                /* Parked at the frame gate: the next epoch makes it runnable
                 * again, so the pre-paint quiesce must keep going. */
                runnable = true;
                break;
            }
            if (thread->sleeping || thread->joining || thread->waiting ||
                thread->monitor_blocked) {
                continue;
            }
            runnable = true;
            break;
        }
    }
    sm_os_mutex_unlock(scheduler->mutex);
    return runnable;
}

void sm_sched_frame_quiesce(SmVm *vm, int max_rounds)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    uint64_t start = 0;
    sm_os_mutex_lock(scheduler->mutex);
    start = scheduler->handoffs;
    sm_os_mutex_unlock(scheduler->mutex);
    while (!sm_sched_stopping(vm)) {
        uint64_t used = 0;
        sm_os_mutex_lock(scheduler->mutex);
        used = scheduler->handoffs - start;
        sm_os_mutex_unlock(scheduler->mutex);
        if (used >= (uint64_t)max_rounds) {
            break;
        }
        if (!sm_sched_guest_runnable(vm)) {
            break;
        }
        sm_sched_frame_advance(vm);
    }
}

void sm_sched_yield(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL || g_depth < 1 ||
        g_self == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    SmGuestThread *self = g_self;
    if (scheduler->running != self) {
        sm_os_mutex_unlock(scheduler->mutex);
        return;
    }
    if (vm->clock_main_guest && self->is_main) {
        /* Oracle F34: the pump holds the token for its whole round (input,
         * callSerially, paint), so guest threads cannot interleave into the
         * middle of a host callback.  Blocking natives still release it. */
        sm_os_mutex_unlock(scheduler->mutex);
        return;
    }
    const bool gated = scheduler->frame_barrier && !self->is_main &&
                       !vm->clock_main_guest;
    if (gated) {
        if (self->frame_ack_epoch != scheduler->frame_epoch) {
            self->frame_ack_epoch = scheduler->frame_epoch;
            self->frame_quanta_done = 0;
        }
        self->frame_quanta_done++;
        if (self->frame_quanta_done >= scheduler->frame_quanta) {
            self->frame_blocked = true;
            self->state = SM_TH_PARKED;
            self->park_deadline_ms = -1;
            scheduler->running = NULL;
            sched_handoff_locked(vm);
            while (!scheduler->stopping && self->frame_blocked) {
                sm_os_cond_wait(self->gate, scheduler->mutex);
            }
            self->frame_blocked = false;
            if (scheduler->stopping) {
                sm_os_mutex_unlock(scheduler->mutex);
                return;
            }
            if (self->granted) {
                /* A hand-off arrived while this thread was at the gate. */
                self->granted = false;
                self->state = SM_TH_RUNNING;
                sm_os_mutex_unlock(scheduler->mutex);
                return;
            }
        }
    }
    self->state = SM_TH_RUNNABLE;
    self->park_deadline_ms = -1;
    if (scheduler->running == self) {
        scheduler->running = NULL;
    }
    sched_handoff_locked(vm);
    (void)sched_wait_grant_locked(vm, self);
    sm_os_mutex_unlock(scheduler->mutex);
}

bool sm_sched_sleep(SmVm *vm, int64_t milliseconds)
{
    if (sched_trace("sleep")) {
        fprintf(stderr, "j2me: trace: sleep %lld depth=%d\n",
                (long long)milliseconds, g_depth);
        fflush(stderr);
    }
    if (milliseconds <= 0) {
        sm_sched_yield(vm);
        return !sm_sched_stopping(vm);
    }
    if (vm != NULL && vm->clock_frame_mode &&
        !sm_clock_is_frame_driven(vm)) {
        /* Frame mode before the pump starts (MIDlet <init>/startApp): a wall
         * sleep here would leak host speed into guest timing.  Treat it as a
         * deterministic yield; the frame clock starts at the first tick. */
        sm_sched_yield(vm);
        return !sm_sched_stopping(vm);
    }
    if (vm == NULL || vm->scheduler == NULL) {
        sm_os_sleep_ms((uint32_t)milliseconds);
        return true;
    }
    SmScheduler *scheduler = vm->scheduler;
    if (g_depth < 1 || g_self == NULL) {
        sm_os_sleep_ms((uint32_t)milliseconds);
        return true;
    }
    const bool frame_driven = sm_clock_is_frame_driven(vm);
    if (frame_driven && g_self->is_main) {
        /* The host pump cannot tick while a main-thread callback runs; move
         * the main-guest clock instead of waiting for a future frame. */
        (void)sm_clock_advance_main_guest(vm, milliseconds);
        return !sm_sched_stopping(vm);
    }
    if (frame_driven && (vm->clock_main_guest || scheduler->frame_bypass)) {
        /* Background sleeper while the host is inside a guest callback: the
         * frame clock cannot advance, so yield and let the callback finish. */
        sm_sched_yield(vm);
        return !sm_sched_stopping(vm);
    }
    if (frame_driven) {
        const int64_t deadline = sm_clock_now_ms(vm) + milliseconds;
        sm_os_mutex_lock(scheduler->mutex);
        if (scheduler->stopping) {
            sm_os_mutex_unlock(scheduler->mutex);
            return false;
        }
        g_self->sleeping = true;
        g_self->sleep_wall = false;
        sched_park_locked(vm, g_self, SM_TH_PARKED, deadline);
        bool ok = true;
        for (;;) {
            if (!sched_wait_grant_locked(vm, g_self)) {
                ok = false;
                break;
            }
            if (!sm_clock_is_frame_driven(vm) || vm->clock_main_guest ||
                scheduler->frame_bypass) {
                break;
            }
            if (sm_clock_now_ms(vm) >= deadline) {
                break;
            }
            sched_park_locked(vm, g_self, SM_TH_PARKED, deadline);
        }
        g_self->sleeping = false;
        g_self->sleep_wall = false;
        g_self->park_deadline_ms = -1;
        ok = ok && !scheduler->stopping;
        sm_os_mutex_unlock(scheduler->mutex);
        return ok;
    }

    /* Wall-clock sleep: no determinism promised (the oracle exempts it too). */
    sm_os_mutex_lock(scheduler->mutex);
    if (scheduler->stopping) {
        sm_os_mutex_unlock(scheduler->mutex);
        return false;
    }
    g_self->sleeping = true;
    g_self->sleep_wall = true;
    g_self->park_deadline_ms = -1;
    if (scheduler->running == g_self) {
        scheduler->running = NULL;
    }
    g_self->state = SM_TH_PARKED;
    sched_handoff_locked(vm);
    const uint64_t deadline = sm_os_now_ms() + (uint64_t)milliseconds;
    for (;;) {
        if (scheduler->stopping) {
            break;
        }
        if (g_self->granted) {
            g_self->granted = false;
            g_self->state = SM_TH_RUNNING;
            break;
        }
        const uint64_t now = sm_os_now_ms();
        if (now >= deadline) {
            g_self->state = SM_TH_RUNNABLE;
            sched_handoff_locked(vm);
            (void)sched_wait_grant_locked(vm, g_self);
            break;
        }
        const uint64_t remaining = deadline - now;
        (void)sm_os_cond_timedwait(
            g_self->gate, scheduler->mutex,
            remaining > UINT32_MAX ? UINT32_MAX : (uint32_t)remaining);
    }
    g_self->sleeping = false;
    g_self->sleep_wall = false;
    const bool ok = !scheduler->stopping;
    sm_os_mutex_unlock(scheduler->mutex);
    return ok;
}

bool sm_sched_join(SmVm *vm, SmObject *target_object)
{
    if (vm == NULL || vm->scheduler == NULL || target_object == NULL) {
        return true;
    }
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    SmGuestThread *target = sched_find_locked(scheduler, target_object);
    if (target == NULL || target == g_self || !target->alive) {
        sm_os_mutex_unlock(scheduler->mutex);
        return true;
    }
    const bool previous_bypass = scheduler->frame_bypass;
    if (g_self->is_main && sm_clock_is_frame_driven(vm)) {
        scheduler->frame_bypass = true;
    }
    g_self->joining = true;
    g_self->join_next = target->joiners;
    target->joiners = g_self;
    if (g_self->is_main) {
        /* The host is blocking on a guest: let gated and sleeping threads
         * run so the target can make progress (oracle pump semantics). */
        sched_release_gates_locked(vm, scheduler);
        for (SmGuestThread *thread = scheduler->threads; thread != NULL;
             thread = thread->next) {
            if (thread->state == SM_TH_PARKED &&
                thread->park_deadline_ms >= 0) {
                thread->state = SM_TH_RUNNABLE;
                if (thread->gate != NULL) {
                    sm_os_cond_signal(thread->gate);
                }
            }
        }
    }
    sched_park_locked(vm, g_self, SM_TH_PARKED, -1);
    const bool ok = sched_wait_grant_locked(vm, g_self);
    g_self->joining = false;
    g_self->join_next = NULL;
    scheduler->frame_bypass = previous_bypass;
    sm_os_mutex_unlock(scheduler->mutex);
    return ok;
}

void sm_sched_debug_counts(SmVm *vm, int *monitors, int *threads,
                           unsigned long long *handoffs)
{
    if (monitors != NULL) {
        *monitors = 0;
    }
    if (threads != NULL) {
        *threads = 0;
    }
    if (handoffs != NULL) {
        *handoffs = 0;
    }
    if (vm == NULL || vm->scheduler == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    if (monitors != NULL) {
        for (SmMonitor *m = scheduler->monitors; m != NULL; m = m->next) {
            (*monitors)++;
        }
    }
    if (threads != NULL) {
        for (SmGuestThread *t = scheduler->threads; t != NULL; t = t->next) {
            if (t->alive) {
                (*threads)++;
            }
        }
    }
    if (handoffs != NULL) {
        *handoffs = (unsigned long long)scheduler->handoffs;
    }
    sm_os_mutex_unlock(scheduler->mutex);
}

void sm_sched_broadcast(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (thread->state == SM_TH_PARKED &&
            thread->park_deadline_ms >= 0) {
            thread->state = SM_TH_RUNNABLE;
            if (thread->gate != NULL) {
                sm_os_cond_signal(thread->gate);
            }
        }
    }
    sched_handoff_locked(vm);
    sm_os_cond_broadcast(scheduler->cond);
    sm_os_mutex_unlock(scheduler->mutex);
}

void sm_sched_clock_advance(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    const int64_t now = sm_clock_now_ms(vm);
    /* One atomic event: every due alarm becomes runnable before the frame
     * advance.  Do NOT hand the token out here: the host is between the clock
     * tick and sm_sched_frame_advance, and a guest running there would race
     * with the host's own bookkeeping.  The advance's bump releases them
     * under the barrier, in thread-id order. */
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (thread->state == SM_TH_PARKED &&
            thread->park_deadline_ms >= 0 &&
            thread->park_deadline_ms <= now) {
            thread->state = SM_TH_RUNNABLE;
        }
    }
    sm_os_mutex_unlock(scheduler->mutex);
}

void sm_sched_interrupt(SmVm *vm, SmObject *target)
{
    if (vm == NULL || vm->scheduler == NULL || target == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    (void)thread_set_int(vm, target, "interrupted", 1);
    sm_os_mutex_lock(scheduler->mutex);
    SmGuestThread *thread = sched_find_locked(scheduler, target);
    if (thread != NULL && thread->state == SM_TH_PARKED &&
        thread->waiting) {
        /* Object.wait is interruptible; wake it so it can re-enter the
         * monitor and throw InterruptedException. */
        thread->state = SM_TH_RUNNABLE;
        if (thread->gate != NULL) {
            sm_os_cond_signal(thread->gate);
        }
    }
    sched_handoff_locked(vm);
    sm_os_cond_broadcast(scheduler->cond);
    sm_os_mutex_unlock(scheduler->mutex);
}

int sm_sched_active_count(const SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return 0;
    }
    SmScheduler *scheduler = vm->scheduler;
    int count = 0;
    sm_os_mutex_lock(scheduler->mutex);
    for (SmGuestThread *thread = scheduler->threads; thread != NULL;
         thread = thread->next) {
        if (thread->alive) {
            count++;
        }
    }
    sm_os_mutex_unlock(scheduler->mutex);
    return count;
}

bool sm_sched_is_main_thread(SmVm *vm)
{
    SmGuestThread *self = sched_self(vm);
    return self != NULL && self->is_main;
}

SmObject *sm_sched_current_object(SmVm *vm)
{
    if (vm == NULL || vm->scheduler == NULL) {
        return NULL;
    }
    SmGuestThread *self = sched_self(vm);
    if (self == NULL) {
        return NULL;
    }
    if (self->object != NULL) {
        return self->object;
    }
    const CfClass *clazz = thread_class(vm);
    if (clazz == NULL) {
        return NULL;
    }
    SmObject *object = sm_heap_new_object(&vm->heap, clazz);
    if (object == NULL) {
        return NULL;
    }
    self->object = object;
    (void)thread_set_int(vm, object, "alive", 1);
    (void)thread_set_int(vm, object, "started", 1);
    (void)thread_set_int(vm, object, "priority", 5);
    return object;
}

/* ---- monitors (FIFO, deterministic under the token) -------------------- */

bool sm_sched_monitor_enter(SmVm *vm, void *key)
{
    if (vm == NULL || vm->scheduler == NULL || key == NULL) {
        return true;
    }
    SmScheduler *scheduler = vm->scheduler;
    SmGuestThread *self = sched_self(vm);
    if (self == NULL) {
        return true;
    }
    sm_os_mutex_lock(scheduler->mutex);
    SmMonitor *monitor = sched_monitor_get_locked(scheduler, key);
    if (monitor == NULL) {
        sm_os_mutex_unlock(scheduler->mutex);
        return false;
    }
    if (monitor->owner == self) {
        monitor->depth++;
        sm_os_mutex_unlock(scheduler->mutex);
        return true;
    }
    if (monitor->owner == NULL && monitor->entry_head == NULL) {
        monitor->owner = self;
        monitor->depth = 1;
        sm_os_mutex_unlock(scheduler->mutex);
        return true;
    }
    /* FIFO queue; the exiting owner hands the monitor over directly. */
    sched_queue_append(&monitor->entry_head, &monitor->entry_tail, self);
    self->monitor_blocked = true;
    if (sched_trace("monitor")) {
        fprintf(stderr,
                "j2me: trace: monitor block key=%p owner=%d\n", key,
                monitor->owner != NULL ? monitor->owner->id : -1);
        fflush(stderr);
    }
    sched_park_locked(vm, self, SM_TH_PARKED, -1);
    if (self->is_main) {
        /* The host is blocking on a monitor: release gated guests so the
         * owner can run to monitorexit. */
        sched_release_gates_locked(vm, scheduler);
    }
    const bool ok = sched_wait_grant_locked(vm, self);
    self->monitor_blocked = false;
    if (!ok) {
        sm_os_mutex_unlock(scheduler->mutex);
        return false;
    }
    /* Ownership was transferred by the previous owner's monitorexit. */
    if (sched_trace("monitor")) {
        fprintf(stderr, "j2me: trace: monitor acquired key=%p\n", key);
        fflush(stderr);
    }
    sm_os_mutex_unlock(scheduler->mutex);
    return true;
}

bool sm_sched_monitor_exit(SmVm *vm, void *key)
{
    if (vm == NULL || vm->scheduler == NULL || key == NULL) {
        return true;
    }
    SmScheduler *scheduler = vm->scheduler;
    SmGuestThread *self = sched_self(vm);
    if (self == NULL) {
        return true;
    }
    sm_os_mutex_lock(scheduler->mutex);
    SmMonitor *monitor = sched_monitor_find_locked(scheduler, key);
    if (monitor == NULL || monitor->owner != self ||
        monitor->depth <= 0) {
        sm_os_mutex_unlock(scheduler->mutex);
        return false;
    }
    monitor->depth--;
    if (monitor->depth == 0) {
        monitor->owner = NULL;
        SmGuestThread *next =
            sched_queue_pop(&monitor->entry_head, &monitor->entry_tail);
        if (next != NULL) {
            monitor->owner = next;
            monitor->depth = 1;
            next->monitor_blocked = false;
            sched_wake_locked(vm, next);
        } else {
            /* No owner and no waiters: drop it so a long session does not
             * accumulate one entry per synchronised object ever seen. */
            sched_monitor_maybe_free_locked(scheduler, monitor);
        }
    }
    sm_os_mutex_unlock(scheduler->mutex);
    return true;
}

bool sm_sched_monitor_holds(SmVm *vm, void *key)
{
    if (vm == NULL || vm->scheduler == NULL || key == NULL) {
        return false;
    }
    SmScheduler *scheduler = vm->scheduler;
    SmGuestThread *self = sched_self(vm);
    if (self == NULL) {
        return false;
    }
    sm_os_mutex_lock(scheduler->mutex);
    SmMonitor *monitor = sched_monitor_find_locked(scheduler, key);
    const bool held = monitor != NULL && monitor->owner == self;
    sm_os_mutex_unlock(scheduler->mutex);
    return held;
}

bool sm_sched_wait(SmVm *vm, void *key, int64_t milliseconds,
                   bool *interrupted)
{
    if (interrupted != NULL) {
        *interrupted = false;
    }
    if (vm == NULL || vm->scheduler == NULL || key == NULL) {
        return true;
    }
    SmScheduler *scheduler = vm->scheduler;
    SmGuestThread *self = sched_self(vm);
    if (self == NULL) {
        return true;
    }
    sm_os_mutex_lock(scheduler->mutex);
    SmMonitor *monitor = sched_monitor_find_locked(scheduler, key);
    if (monitor == NULL || monitor->owner != self) {
        sm_os_mutex_unlock(scheduler->mutex);
        return false;
    }
    if (thread_get_int(vm, self, "interrupted") != 0) {
        /* wait() on an interrupted thread throws without parking; consume
         * the flag per Object.wait. */
        (void)thread_set_int(vm, self->object, "interrupted", 0);
        if (interrupted != NULL) {
            *interrupted = true;
        }
        sm_os_mutex_unlock(scheduler->mutex);
        return true;
    }
    const int saved_depth = monitor->depth;
    monitor->owner = NULL;
    monitor->depth = 0;
    /* Release the monitor and hand it to the FIFO head, if any. */
    SmGuestThread *next =
        sched_queue_pop(&monitor->entry_head, &monitor->entry_tail);
    if (next != NULL) {
        monitor->owner = next;
        monitor->depth = 1;
        next->monitor_blocked = false;
        sched_wake_locked(vm, next);
    }
    sched_queue_append(&monitor->wait_head, &monitor->wait_tail, self);
    self->wait_monitor = monitor;
    self->waiting = true;
    self->wait_notified = false;
    self->saved_monitor_depth = saved_depth;
    const bool frame = sm_clock_is_frame_driven(vm);
    const int64_t deadline =
        milliseconds > 0
            ? (frame ? sm_clock_now_ms(vm) + milliseconds
                     : (int64_t)sm_os_now_ms() + milliseconds)
            : -1;
    if (sched_trace("monitor")) {
        fprintf(stderr, "j2me: trace: wait key=%p ms=%lld\n", key,
                (long long)milliseconds);
        fflush(stderr);
    }
    bool done = false;
    bool ok = true;
    while (!done) {
        if (scheduler->stopping) {
            ok = false;
            break;
        }
        if (self->wait_notified) {
            done = true;
            break;
        }
        if (thread_get_int(vm, self, "interrupted") != 0) {
            done = true;
            break;
        }
        if (deadline >= 0) {
            const int64_t now =
                frame ? sm_clock_now_ms(vm) : (int64_t)sm_os_now_ms();
            if (now >= deadline) {
                done = true;
                break;
            }
        }
        sched_park_locked(vm, self, SM_TH_PARKED,
                          frame ? deadline : -1);
        if (self->is_main) {
            /* The host is blocking in Object.wait: let gated guests run so a
             * notifier can reach the monitor. */
            sched_release_gates_locked(vm, scheduler);
        }
        if (frame) {
            if (!sched_wait_grant_locked(vm, self)) {
                ok = false;
                break;
            }
        } else {
            bool got = false;
            for (;;) {
                if (scheduler->stopping) {
                    break;
                }
                if (self->granted) {
                    self->granted = false;
                    self->state = SM_TH_RUNNING;
                    got = true;
                    break;
                }
                if (self->wait_notified ||
                    thread_get_int(vm, self, "interrupted") != 0) {
                    break;
                }
                if (deadline >= 0) {
                    const int64_t now = (int64_t)sm_os_now_ms();
                    if (now >= deadline) {
                        break;
                    }
                    const int64_t remaining = deadline - now;
                    (void)sm_os_cond_timedwait(
                        self->gate, scheduler->mutex,
                        remaining > (int64_t)UINT32_MAX
                            ? UINT32_MAX
                            : (uint32_t)remaining);
                } else {
                    sm_os_cond_wait(self->gate, scheduler->mutex);
                }
            }
            if (!got) {
                self->state = SM_TH_RUNNABLE;
                sched_handoff_locked(vm);
                if (!sched_wait_grant_locked(vm, self)) {
                    ok = false;
                    break;
                }
            }
        }
    }
    sched_queue_remove(&monitor->wait_head, &monitor->wait_tail, self);
    self->wait_monitor = NULL;
    self->waiting = false;
    self->wait_notified = false;
    self->park_deadline_ms = -1;
    if (!ok) {
        sm_os_mutex_unlock(scheduler->mutex);
        return false;
    }
    /* Re-acquire the monitor before returning (JVM Object.wait contract). */
    if (monitor->owner == NULL && monitor->entry_head == NULL) {
        monitor->owner = self;
        monitor->depth = saved_depth;
    } else {
        sched_queue_append(&monitor->entry_head, &monitor->entry_tail, self);
        self->monitor_blocked = true;
        sched_park_locked(vm, self, SM_TH_PARKED, -1);
        if (self->is_main) {
            sched_release_gates_locked(vm, scheduler);
        }
        if (!sched_wait_grant_locked(vm, self)) {
            self->monitor_blocked = false;
            sm_os_mutex_unlock(scheduler->mutex);
            return false;
        }
        self->monitor_blocked = false;
        monitor->depth = saved_depth;
    }
    if (interrupted != NULL &&
        thread_get_int(vm, self, "interrupted") != 0) {
        *interrupted = true;
        (void)thread_set_int(vm, self->object, "interrupted", 0);
    }
    sm_os_mutex_unlock(scheduler->mutex);
    return true;
}

void sm_sched_notify(SmVm *vm, void *key, bool all)
{
    if (vm == NULL || vm->scheduler == NULL || key == NULL) {
        return;
    }
    SmScheduler *scheduler = vm->scheduler;
    SmGuestThread *self = sched_self(vm);
    if (self == NULL) {
        return;
    }
    sm_os_mutex_lock(scheduler->mutex);
    SmMonitor *monitor = sched_monitor_find_locked(scheduler, key);
    if (monitor != NULL && monitor->owner == self) {
        int woken = 0;
        for (;;) {
            SmGuestThread *waiter =
                sched_queue_pop(&monitor->wait_head, &monitor->wait_tail);
            if (waiter == NULL) {
                break;
            }
            waiter->wait_notified = true;
            sched_wake_locked(vm, waiter);
            woken++;
            if (!all) {
                break;
            }
        }
        if (sched_trace("monitor")) {
            fprintf(stderr, "j2me: trace: notify key=%p all=%d woken=%d\n",
                    key, all ? 1 : 0, woken);
            fflush(stderr);
        }
        sm_os_cond_broadcast(scheduler->cond);
    }
    sm_os_mutex_unlock(scheduler->mutex);
}

/* ---- thread lifecycle --------------------------------------------------- */

static void guest_thread_entry(void *arg)
{
    SmGuestThread *thread = (SmGuestThread *)arg;
    g_self = thread;
    g_depth = 0;
    SmVm *vm = thread->vm;
    const bool entered = sm_sched_enter(vm);
    if (entered) {
        const CfClass *declaring = NULL;
        uint16_t method = 0;
        if (thread->object != NULL &&
            sm_resolve_method(&vm->classes, thread->object->clazz, "run",
                              "()V", &declaring, &method)) {
            SmValue receiver = sm_value_ref(thread->object);
            SmInterpResult result =
                sm_interpret(vm, declaring, method, &receiver, 1);
            if (result.status != SM_INTERP_OK && sched_trace("thread")) {
                char exception_name[128] = "?";
                if (result.status == SM_INTERP_EXCEPTION &&
                    result.value.tag == SM_VALUE_REF &&
                    result.value.as.ref != NULL &&
                    sm_ref_is_object(result.value.as.ref)) {
                    const SmObject *exception =
                        (const SmObject *)result.value.as.ref;
                    uint16_t name_length = 0;
                    const uint8_t *name = cf_class_name(
                        exception->clazz, exception->clazz->this_class,
                        &name_length);
                    (void)snprintf(exception_name, sizeof(exception_name),
                                   "%.*s", (int)name_length,
                                   name != NULL ? (const char *)name : "?");
                }
                fprintf(stderr,
                        "j2me: trace: thread id=%d run %s: %s exception=%s\n",
                        thread->id, sm_interp_status_name(result.status),
                        result.message, exception_name);
                fflush(stderr);
            }
        }
        sm_sched_leave(vm);
    }
    SmScheduler *scheduler = thread->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    thread->alive = false;
    thread->state = SM_TH_DEAD;
    (void)thread_set_int(vm, thread->object, "alive", 0);
    if (scheduler->running == thread) {
        scheduler->running = NULL;
    }
    for (SmGuestThread *joiner = thread->joiners; joiner != NULL;
         joiner = joiner->join_next) {
        if (joiner->state == SM_TH_PARKED) {
            joiner->state = SM_TH_RUNNABLE;
            joiner->park_deadline_ms = -1;
        }
    }
    thread->joiners = NULL;
    if (sched_trace("thread")) {
        fprintf(stderr, "j2me: trace: thread exit id=%d\n", thread->id);
        fflush(stderr);
    }
    sched_handoff_locked(vm);
    sm_os_cond_broadcast(scheduler->cond);
    sm_os_mutex_unlock(scheduler->mutex);
}

bool sm_sched_start(SmVm *vm, SmObject *target)
{
    if (vm == NULL || vm->scheduler == NULL || target == NULL) {
        return false;
    }
    SmScheduler *scheduler = vm->scheduler;
    sm_os_mutex_lock(scheduler->mutex);
    SmGuestThread *existing = sched_find_locked(scheduler, target);
    if (existing != NULL && existing->started) {
        sm_os_mutex_unlock(scheduler->mutex);
        return false;
    }
    SmGuestThread *thread = existing;
    if (thread == NULL) {
        thread = (SmGuestThread *)calloc(1, sizeof(*thread));
        if (thread == NULL) {
            sm_os_mutex_unlock(scheduler->mutex);
            return false;
        }
        thread->gate = sm_os_cond_create();
        if (thread->gate == NULL) {
            free(thread);
            sm_os_mutex_unlock(scheduler->mutex);
            return false;
        }
        thread->id = scheduler->next_id++;
        thread->scheduler = scheduler;
        thread->vm = vm;
        thread->object = target;
        thread->park_deadline_ms = -1;
        thread->next = scheduler->threads;
        scheduler->threads = thread;
    }
    thread->started = true;
    thread->alive = true;
    /* Register as runnable before the OS thread exists (F33): the starter
     * finishes its quantum before the new thread can be elected, and the
     * election order is thread id, not OS wake order. */
    thread->state = SM_TH_RUNNABLE;
    sched_handoff_locked(vm);
    sm_os_mutex_unlock(scheduler->mutex);

    (void)thread_set_int(vm, target, "started", 1);
    (void)thread_set_int(vm, target, "alive", 1);
    (void)thread_set_int(vm, target, "interrupted", 0);

    char error[128];
    if (!sm_os_thread_create(&thread->os, guest_thread_entry, thread, error,
                             sizeof(error))) {
        sm_os_mutex_lock(scheduler->mutex);
        thread->alive = false;
        thread->started = false;
        thread->state = SM_TH_DEAD;
        (void)thread_set_int(vm, target, "started", 0);
        (void)thread_set_int(vm, target, "alive", 0);
        sched_handoff_locked(vm);
        sm_os_cond_broadcast(scheduler->cond);
        sm_os_mutex_unlock(scheduler->mutex);
        return false;
    }
    if (sched_trace("thread")) {
        uint16_t length = 0;
        const uint8_t *name =
            cf_class_name(target->clazz, target->clazz->this_class,
                          &length);
        fprintf(stderr, "j2me: trace: thread start id=%d class=%.*s\n",
                thread->id, (int)length,
                name != NULL ? (const char *)name : "?");
        fflush(stderr);
    }
    return true;
}
