/*
 * PAL for the libretro core (Windows / Android / desktop).
 *
 * The core is self-contained: no SDL, no process-wide chdir(), no blocking
 * sleep.  Time is driven by retro_run() so video/audio sync and scripted tests
 * are deterministic.  Guest-visible files live under a per-game runtime root
 * below RetroArch's save directory.
 */
#include "pal.h"
#include "pal_libretro_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <malloc.h>
#else
#include <unistd.h>
#endif

#define SCREEN_W 240
#define SCREEN_H 320

static uint16_t g_frame[SCREEN_W * SCREEN_H];
static uint64_t g_now_ms = 0;
static char g_cwd[1024] = "";
static pal_log_sink_t g_log_sink = NULL;

void pal_libretro_set_log_sink(pal_log_sink_t sink) {
    g_log_sink = sink;
}

void pal_libretro_reset_frame(void) {
    memset(g_frame, 0, sizeof(g_frame));
}

const uint16_t *pal_libretro_frame(void) {
    return g_frame;
}

uint64_t pal_libretro_get_ms(void) {
    return g_now_ms;
}

void pal_libretro_add_ms(uint64_t ms) {
    g_now_ms += ms;
}

void pal_libretro_reset_clock(void) {
    g_now_ms = 0;
}

const char *pal_libretro_cwd(void) {
    return g_cwd;
}

uint64_t pal_now_ms(void) {
    return g_now_ms;
}

int pal_virtual_datetime(int *year, int *month, int *day,
                         int *hour, int *minute, int *second) {
    /* Deterministic retrogame clock: 2026-01-01 12:00:00 UTC + core time. */
    uint64_t secs = g_now_ms / 1000ull;
    uint64_t total = 12ull * 3600ull + secs;
    if (hour) *hour = (int)((total / 3600ull) % 24ull);
    if (minute) *minute = (int)((total / 60ull) % 60ull);
    if (second) *second = (int)(total % 60ull);
    /* Date is fixed for the first few days; tests run seconds, not days. */
    uint64_t days = total / 86400ull;
    if (year) *year = 2026;
    if (month) *month = 1;
    if (day) *day = 1 + (int)days;
    return 1;
}

void pal_sleep_ms(uint32_t ms) {
    /* Never block the frontend thread; just let guest timers advance. */
    g_now_ms += ms;
}

void *pal_alloc(size_t size, size_t align) {
    if (align < sizeof(void *)) align = sizeof(void *);
#ifdef _WIN32
    return _aligned_malloc(size, align);
#else
    void *p = NULL;
    if (posix_memalign(&p, align, size) != 0) return NULL;
    return p;
#endif
}

void pal_free(void *p) {
#ifdef _WIN32
    _aligned_free(p);
#else
    free(p);
#endif
}

int pal_set_cwd(const char *path) {
    if (!path) return -1;
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof(g_cwd)) return -1;
    memcpy(g_cwd, path, n + 1);
    while (n > 1 && (g_cwd[n - 1] == '/' || g_cwd[n - 1] == '\\')) {
        g_cwd[--n] = '\0';
    }
    return 0;
}

static int path_is_absolute(const char *p) {
    if (!p || !*p) return 0;
    if (p[0] == '/' || p[0] == '\\') return 1;
    if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z'))
        && p[1] == ':') return 1;
    return 0;
}

int pal_path_resolve(const char *path, char *out, size_t out_size) {
    if (!path || !out || out_size == 0) return -1;
    if (path_is_absolute(path) || !g_cwd[0]) {
        size_t n = strlen(path);
        if (n >= out_size) return -1;
        memcpy(out, path, n + 1);
        return 0;
    }
    int n = snprintf(out, out_size, "%s/%s", g_cwd, path);
    if (n < 0 || (size_t)n >= out_size) return -1;
    return 0;
}

void pal_present(const uint16_t *screen_base, int x, int y, int w, int h) {
    if (!screen_base || w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCREEN_W) w = SCREEN_W - x;
    if (y + h > SCREEN_H) h = SCREEN_H - y;
    if (w <= 0 || h <= 0) return;
    for (int row = 0; row < h; row++) {
        memcpy(&g_frame[(y + row) * SCREEN_W + x],
               &screen_base[(y + row) * SCREEN_W + x],
               (size_t)w * sizeof(uint16_t));
    }
}

void pal_log(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (g_log_sink) {
        g_log_sink(buf);
    } else {
        fprintf(stderr, "[mrp] %s\n", buf);
    }
}
