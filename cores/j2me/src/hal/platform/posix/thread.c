#if !defined(_WIN32)

/* Strict C11 hides the POSIX declarations on glibc unless a feature-test
 * macro is requested.  Keep this before every system header. */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "hal/thread.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* POSIX host backend: one pthread per guest Thread, serialized by the VM
 * scheduler token.  This is the desktop Linux/macOS replacement for the
 * Win32 seam; the FreeRTOS version stays in hal/platform/esp32/. */
struct SmOsThread {
    pthread_t handle;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool finished;
    bool detached;
    SmOsThreadFn fn;
    void *arg;
};

struct SmOsMutex {
    pthread_mutex_t handle;
};

struct SmOsCond {
    pthread_cond_t handle;
};

static void thread_free(SmOsThread *thread)
{
    pthread_mutex_destroy(&thread->lock);
    pthread_cond_destroy(&thread->cond);
    free(thread);
}

static void *thread_trampoline(void *raw)
{
    SmOsThread *thread = (SmOsThread *)raw;
    thread->fn(thread->arg);

    pthread_mutex_lock(&thread->lock);
    thread->finished = true;
    if (thread->detached) {
        /* detach() handed ownership to the thread; nobody will join. */
        pthread_mutex_unlock(&thread->lock);
        thread_free(thread);
        return NULL;
    }
    pthread_cond_broadcast(&thread->cond);
    pthread_mutex_unlock(&thread->lock);
    return NULL;
}

static void deadline_after_ms(struct timespec *deadline, uint32_t timeout_ms)
{
    (void)clock_gettime(CLOCK_REALTIME, deadline);
    deadline->tv_sec += (time_t)(timeout_ms / 1000u);
    deadline->tv_nsec += (long)(timeout_ms % 1000u) * 1000000L;
    if (deadline->tv_nsec >= 1000000000L) {
        deadline->tv_sec += 1;
        deadline->tv_nsec -= 1000000000L;
    }
}

bool sm_os_thread_create(SmOsThread **out, SmOsThreadFn fn, void *arg,
                         char *errbuf, size_t errcap)
{
    if (out == NULL || fn == NULL) {
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "thread: invalid arguments");
        }
        return false;
    }
    if (errbuf != NULL && errcap > 0) {
        errbuf[0] = '\0';
    }

    SmOsThread *thread = (SmOsThread *)calloc(1, sizeof(*thread));
    if (thread == NULL) {
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "thread: out of memory");
        }
        return false;
    }

    int rc = pthread_mutex_init(&thread->lock, NULL);
    if (rc != 0) {
        free(thread);
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "thread: mutex: %s",
                           strerror(rc));
        }
        return false;
    }
    rc = pthread_cond_init(&thread->cond, NULL);
    if (rc != 0) {
        pthread_mutex_destroy(&thread->lock);
        free(thread);
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "thread: cond: %s", strerror(rc));
        }
        return false;
    }

    thread->fn = fn;
    thread->arg = arg;
    rc = pthread_create(&thread->handle, NULL, thread_trampoline, thread);
    if (rc != 0) {
        pthread_cond_destroy(&thread->cond);
        pthread_mutex_destroy(&thread->lock);
        free(thread);
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "thread: pthread_create: %s",
                           strerror(rc));
        }
        return false;
    }

    *out = thread;
    return true;
}

void sm_os_thread_join(SmOsThread *thread)
{
    if (thread == NULL) {
        return;
    }
    (void)pthread_join(thread->handle, NULL);
    thread_free(thread);
}

bool sm_os_thread_join_timeout(SmOsThread *thread, uint32_t timeout_ms)
{
    if (thread == NULL) {
        return true;
    }

    struct timespec deadline;
    deadline_after_ms(&deadline, timeout_ms);

    bool finished = false;
    pthread_mutex_lock(&thread->lock);
    while (!thread->finished) {
        int rc = pthread_cond_timedwait(&thread->cond, &thread->lock,
                                        &deadline);
        if (rc == ETIMEDOUT) {
            break;
        }
        if (rc != 0) {
            break;
        }
    }
    finished = thread->finished;
    pthread_mutex_unlock(&thread->lock);

    if (!finished) {
        /* The caller still owns the handle and may terminate/join it. */
        return false;
    }
    (void)pthread_join(thread->handle, NULL);
    thread_free(thread);
    return true;
}

void sm_os_thread_detach(SmOsThread *thread)
{
    if (thread == NULL) {
        return;
    }

    pthread_mutex_lock(&thread->lock);
    if (thread->finished) {
        /* The trampoline has already unlocked and will not touch the handle
         * again.  Detach releases the joinable pthread resources. */
        pthread_mutex_unlock(&thread->lock);
        (void)pthread_detach(thread->handle);
        thread_free(thread);
        return;
    }
    thread->detached = true;
    (void)pthread_detach(thread->handle);
    pthread_mutex_unlock(&thread->lock);
    /* thread_trampoline frees the struct when the callback returns. */
}

void sm_os_thread_terminate(SmOsThread *thread)
{
    if (thread == NULL) {
        return;
    }
    /* Deferred cancellation: the guest thread must reach a cancellation
     * point (condition wait, sleep, I/O).  sm_sched_destroy() first signals
     * the VM stop flag, so this is only the last-resort shutdown path.
     * The caller still owns the handle and must join it afterwards. */
#if defined(__ANDROID__)
    /* Bionic does not provide pthread_cancel(); the cooperative VM stop flag
     * signalled by sm_sched_destroy() is the shutdown mechanism on Android. */
    (void)thread;
#else
    (void)pthread_cancel(thread->handle);
#endif
}

SmOsMutex *sm_os_mutex_create(void)
{
    SmOsMutex *mutex = (SmOsMutex *)calloc(1, sizeof(*mutex));
    if (mutex == NULL) {
        return NULL;
    }
    int rc = pthread_mutex_init(&mutex->handle, NULL);
    if (rc != 0) {
        free(mutex);
        return NULL;
    }
    return mutex;
}

void sm_os_mutex_destroy(SmOsMutex *mutex)
{
    if (mutex == NULL) {
        return;
    }
    (void)pthread_mutex_destroy(&mutex->handle);
    free(mutex);
}

void sm_os_mutex_lock(SmOsMutex *mutex)
{
    if (mutex != NULL) {
        (void)pthread_mutex_lock(&mutex->handle);
    }
}

void sm_os_mutex_unlock(SmOsMutex *mutex)
{
    if (mutex != NULL) {
        (void)pthread_mutex_unlock(&mutex->handle);
    }
}

SmOsCond *sm_os_cond_create(void)
{
    SmOsCond *cond = (SmOsCond *)calloc(1, sizeof(*cond));
    if (cond == NULL) {
        return NULL;
    }
    int rc = pthread_cond_init(&cond->handle, NULL);
    if (rc != 0) {
        free(cond);
        return NULL;
    }
    return cond;
}

void sm_os_cond_destroy(SmOsCond *cond)
{
    if (cond == NULL) {
        return;
    }
    (void)pthread_cond_destroy(&cond->handle);
    free(cond);
}

/* pthread_cond_wait() reacquires the mutex before running cancellation
 * cleanup handlers.  sm_os_thread_terminate() is the last-resort shutdown
 * path, so release the scheduler mutex if the guest is cancelled here;
 * otherwise a terminated thread would leave the VM token locked. */
static void cond_unlock_cleanup(void *arg)
{
    SmOsMutex *mutex = (SmOsMutex *)arg;
    if (mutex != NULL) {
        (void)pthread_mutex_unlock(&mutex->handle);
    }
}

void sm_os_cond_wait(SmOsCond *cond, SmOsMutex *mutex)
{
    if (cond != NULL && mutex != NULL) {
        pthread_cleanup_push(cond_unlock_cleanup, mutex);
        (void)pthread_cond_wait(&cond->handle, &mutex->handle);
        pthread_cleanup_pop(0);
    }
}

bool sm_os_cond_timedwait(SmOsCond *cond, SmOsMutex *mutex,
                          uint32_t timeout_ms)
{
    if (cond == NULL || mutex == NULL) {
        return false;
    }
    struct timespec deadline;
    deadline_after_ms(&deadline, timeout_ms);
    int rc = 0;
    pthread_cleanup_push(cond_unlock_cleanup, mutex);
    rc = pthread_cond_timedwait(&cond->handle, &mutex->handle, &deadline);
    pthread_cleanup_pop(0);
    return rc == 0;
}

void sm_os_cond_signal(SmOsCond *cond)
{
    if (cond != NULL) {
        (void)pthread_cond_signal(&cond->handle);
    }
}

void sm_os_cond_broadcast(SmOsCond *cond)
{
    if (cond != NULL) {
        (void)pthread_cond_broadcast(&cond->handle);
    }
}

void sm_os_sleep_ms(uint32_t milliseconds)
{
    if (milliseconds == 0) {
        (void)sched_yield();
        return;
    }
    struct timespec request;
    request.tv_sec = (time_t)(milliseconds / 1000u);
    request.tv_nsec = (long)(milliseconds % 1000u) * 1000000L;
    while (nanosleep(&request, &request) != 0 && errno == EINTR) {
    }
}

uint64_t sm_os_now_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0;
    }
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

uint64_t sm_os_wall_time_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_REALTIME, &now) != 0) {
        return 0;
    }
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

#endif
