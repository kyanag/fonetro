#ifndef J2ME_HAL_THREAD_H
#define J2ME_HAL_THREAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Small OS-thread seam.  The VM scheduler owns the guest token; this layer
 * only provides host threads, mutexes and condition variables.
 *
 * v1 thread model (decision A, 2026-12-01): every guest Thread is one OS/RTOS
 * task, serialized by the VM token.  On FreeRTOS that means one task per guest
 * Thread with a 6-8 KB stack; green threads (B) remain a fallback. */
typedef struct SmOsThread SmOsThread;
typedef struct SmOsMutex SmOsMutex;
typedef struct SmOsCond SmOsCond;

typedef void (*SmOsThreadFn)(void *arg);

bool sm_os_thread_create(SmOsThread **out, SmOsThreadFn fn, void *arg,
                         char *errbuf, size_t errcap);
void sm_os_thread_join(SmOsThread *thread);
/* Returns true if the thread exited within timeout_ms; on false the caller
 * still owns the handle and may terminate/join it. */
bool sm_os_thread_join_timeout(SmOsThread *thread, uint32_t timeout_ms);
void sm_os_thread_detach(SmOsThread *thread);
/* Last-resort shutdown after cooperative stop timed out.  POSIX maps this to
 * deferred pthread_cancel (the guest must reach a cancellation point); Win32
 * uses TerminateThread and FreeRTOS deletes the task. */
void sm_os_thread_terminate(SmOsThread *thread);

SmOsMutex *sm_os_mutex_create(void);
void sm_os_mutex_destroy(SmOsMutex *mutex);
void sm_os_mutex_lock(SmOsMutex *mutex);
void sm_os_mutex_unlock(SmOsMutex *mutex);

SmOsCond *sm_os_cond_create(void);
void sm_os_cond_destroy(SmOsCond *cond);
void sm_os_cond_wait(SmOsCond *cond, SmOsMutex *mutex);
bool sm_os_cond_timedwait(SmOsCond *cond, SmOsMutex *mutex,
                          uint32_t timeout_ms);
void sm_os_cond_signal(SmOsCond *cond);
void sm_os_cond_broadcast(SmOsCond *cond);

void sm_os_sleep_ms(uint32_t milliseconds);
/* Monotonic milliseconds since an unspecified origin; never goes backwards. */
uint64_t sm_os_now_ms(void);
/* Wall-clock UNIX epoch milliseconds.  Platforms without an RTC/SNTP may
 * return 0 until time sync; only java.util.Date/Calendar read this, never the
 * deterministic frame clock. */
uint64_t sm_os_wall_time_ms(void);

#endif
