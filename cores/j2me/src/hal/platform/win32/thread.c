#if defined(_WIN32)

#include "hal/thread.h"

#include <windows.h>

#include <stdlib.h>
#include <time.h>

struct SmOsThread {
    HANDLE handle;
    SmOsThreadFn fn;
    void *arg;
};

struct SmOsMutex {
    CRITICAL_SECTION section;
};

struct SmOsCond {
    CONDITION_VARIABLE variable;
};

static DWORD WINAPI thread_trampoline(LPVOID raw)
{
    SmOsThread *thread = (SmOsThread *)raw;
    thread->fn(thread->arg);
    return 0;
}

bool sm_os_thread_create(SmOsThread **out, SmOsThreadFn fn, void *arg,
                         char *errbuf, size_t errcap)
{
    (void)errbuf;
    (void)errcap;
    if (out == NULL || fn == NULL) {
        return false;
    }
    SmOsThread *thread = (SmOsThread *)calloc(1, sizeof(*thread));
    if (thread == NULL) {
        return false;
    }
    thread->fn = fn;
    thread->arg = arg;
    thread->handle = CreateThread(NULL, 0, thread_trampoline, thread, 0,
                                  NULL);
    if (thread->handle == NULL) {
        free(thread);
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
    if (thread->handle != NULL) {
        WaitForSingleObject(thread->handle, INFINITE);
        CloseHandle(thread->handle);
    }
    free(thread);
}

bool sm_os_thread_join_timeout(SmOsThread *thread, uint32_t timeout_ms)
{
    if (thread == NULL) {
        return true;
    }
    if (thread->handle == NULL) {
        return true;
    }
    DWORD result = WaitForSingleObject(thread->handle, timeout_ms);
    if (result == WAIT_OBJECT_0) {
        CloseHandle(thread->handle);
        thread->handle = NULL;
        free(thread);
        return true;
    }
    return false;
}

void sm_os_thread_detach(SmOsThread *thread)
{
    if (thread == NULL) {
        return;
    }
    if (thread->handle != NULL) {
        CloseHandle(thread->handle);
    }
    free(thread);
}

void sm_os_thread_terminate(SmOsThread *thread)
{
    if (thread == NULL) {
        return;
    }
    if (thread->handle != NULL) {
        TerminateThread(thread->handle, 1);
    }
}

SmOsMutex *sm_os_mutex_create(void)
{
    SmOsMutex *mutex = (SmOsMutex *)calloc(1, sizeof(*mutex));
    if (mutex == NULL) {
        return NULL;
    }
    InitializeCriticalSection(&mutex->section);
    return mutex;
}

void sm_os_mutex_destroy(SmOsMutex *mutex)
{
    if (mutex == NULL) {
        return;
    }
    DeleteCriticalSection(&mutex->section);
    free(mutex);
}

void sm_os_mutex_lock(SmOsMutex *mutex)
{
    if (mutex != NULL) {
        EnterCriticalSection(&mutex->section);
    }
}

void sm_os_mutex_unlock(SmOsMutex *mutex)
{
    if (mutex != NULL) {
        LeaveCriticalSection(&mutex->section);
    }
}

SmOsCond *sm_os_cond_create(void)
{
    SmOsCond *cond = (SmOsCond *)calloc(1, sizeof(*cond));
    if (cond == NULL) {
        return NULL;
    }
    InitializeConditionVariable(&cond->variable);
    return cond;
}

void sm_os_cond_destroy(SmOsCond *cond)
{
    free(cond);
}

void sm_os_cond_wait(SmOsCond *cond, SmOsMutex *mutex)
{
    if (cond != NULL && mutex != NULL) {
        SleepConditionVariableCS(&cond->variable, &mutex->section, INFINITE);
    }
}

bool sm_os_cond_timedwait(SmOsCond *cond, SmOsMutex *mutex,
                          uint32_t timeout_ms)
{
    if (cond == NULL || mutex == NULL) {
        return false;
    }
    return SleepConditionVariableCS(&cond->variable, &mutex->section,
                                    timeout_ms) != 0;
}

void sm_os_cond_signal(SmOsCond *cond)
{
    if (cond != NULL) {
        WakeConditionVariable(&cond->variable);
    }
}

void sm_os_cond_broadcast(SmOsCond *cond)
{
    if (cond != NULL) {
        WakeAllConditionVariable(&cond->variable);
    }
}

void sm_os_sleep_ms(uint32_t milliseconds)
{
    Sleep(milliseconds);
}

uint64_t sm_os_now_ms(void)
{
    return (uint64_t)GetTickCount64();
}

uint64_t sm_os_wall_time_ms(void)
{
    /* Match the previous host behaviour (time(NULL) had 1 s resolution) and
     * keep the wall clock independent of the monotonic tick. */
    time_t now = time(NULL);
    return now > 0 ? (uint64_t)now * 1000u : 0u;
}

#endif
