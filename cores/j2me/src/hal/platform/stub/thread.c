#if !defined(_WIN32)

#include "hal/thread.h"

#include <stdlib.h>
#include <time.h>

/* Fallback for builds with neither Win32 nor POSIX threads (for example a
 * bare-metal port before its RTOS seam exists).  Linux/macOS use
 * hal/platform/posix/thread.c; ESP-IDF uses thread_freertos.c. */
struct SmOsThread {
    int unused;
};
struct SmOsMutex {
    int unused;
};
struct SmOsCond {
    int unused;
};

bool sm_os_thread_create(SmOsThread **out, SmOsThreadFn fn, void *arg,
                         char *errbuf, size_t errcap)
{
    (void)out;
    (void)fn;
    (void)arg;
    if (errbuf != NULL && errcap > 0) {
        (void)errbuf;
    }
    return false;
}

void sm_os_thread_join(SmOsThread *thread) { free(thread); }
bool sm_os_thread_join_timeout(SmOsThread *thread, uint32_t timeout_ms)
{
    (void)timeout_ms;
    free(thread);
    return true;
}
void sm_os_thread_detach(SmOsThread *thread) { free(thread); }
void sm_os_thread_terminate(SmOsThread *thread) { (void)thread; }

SmOsMutex *sm_os_mutex_create(void)
{
    return (SmOsMutex *)calloc(1, sizeof(SmOsMutex));
}
void sm_os_mutex_destroy(SmOsMutex *mutex) { free(mutex); }
void sm_os_mutex_lock(SmOsMutex *mutex) { (void)mutex; }
void sm_os_mutex_unlock(SmOsMutex *mutex) { (void)mutex; }

SmOsCond *sm_os_cond_create(void)
{
    return (SmOsCond *)calloc(1, sizeof(SmOsCond));
}
void sm_os_cond_destroy(SmOsCond *cond) { free(cond); }
void sm_os_cond_wait(SmOsCond *cond, SmOsMutex *mutex)
{
    (void)cond;
    (void)mutex;
}
bool sm_os_cond_timedwait(SmOsCond *cond, SmOsMutex *mutex,
                          uint32_t timeout_ms)
{
    (void)cond;
    (void)mutex;
    (void)timeout_ms;
    return false;
}
void sm_os_cond_signal(SmOsCond *cond) { (void)cond; }
void sm_os_cond_broadcast(SmOsCond *cond) { (void)cond; }
void sm_os_sleep_ms(uint32_t milliseconds) { (void)milliseconds; }
uint64_t sm_os_now_ms(void) { return 0; }
uint64_t sm_os_wall_time_ms(void)
{
    time_t now = time(NULL);
    return now > 0 ? (uint64_t)now * 1000u : 0u;
}

#endif
