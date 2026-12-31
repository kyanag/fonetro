# POSIX profile (Linux / macOS)

Desktop POSIX implementation of the `hal/thread.h` seam:

- `thread.c` — pthreads, mutexes, condition variables, monotonic/wall clocks.
- `sm_os_thread_join_timeout()` waits on the thread's own condition variable so
  the caller can keep ownership when the timeout expires.
- `sm_os_thread_detach()` hands the handle to the trampoline, which frees it
  after the callback returns.
- `sm_os_thread_terminate()` uses deferred `pthread_cancel`; callers must run
  the cooperative VM stop first.  The guest thread has to reach a cancellation
  point (condition wait, sleep, I/O), matching the last-resort semantics of
  Win32 `TerminateThread`.
- `sm_os_now_ms()` is `CLOCK_MONOTONIC`; `sm_os_wall_time_ms()` is
  `CLOCK_REALTIME`.

CMake selects this source on `UNIX` and links `Threads::Threads`.  Non-Windows
builds that are not UNIX still use `../stub/thread.c` (single-threaded fallback).
