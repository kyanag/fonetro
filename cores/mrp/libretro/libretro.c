/*
 * libretro core for the mrp engine.
 *
 * Same core binary/source for Windows and Android (RetroArch).  CPU backend is
 * the portable armcore; no SDL or Unicorn dependency.  Audio is silent for v1.
 *
 * Runtime asset layout (bootstrap from RetroArch system directory):
 *   <system_dir>/mrp/cfunction.ext
 *   <system_dir>/mrp/mythroad/system/gb16.uc2
 * Optional extras copied when present:
 *   mythroad/system/gb12.uc2, mythroad/system/gb12_uc2.adl
 *
 * Each content .mrp gets a persistent writable runtime under:
 *   <save_dir>/mrp/<safe-content-stem>/
 * The core copies/reuses assets and the content there without changing the
 * frontend's process working directory.
 */
#include "libretro.h"
#include "mrp_engine.h"
#include "pal_libretro_internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <unistd.h>
#define MKDIR(p) mkdir((p), 0755)
#endif

#define SCREEN_W 240
#define SCREEN_H 320
#define PATH_BUF 2048
#define FRAME_MS 16

static retro_environment_t env_cb = NULL;
static retro_video_refresh_t video_cb = NULL;
static retro_audio_sample_t audio_cb = NULL;
static retro_audio_sample_batch_t audio_batch_cb = NULL;
static retro_input_poll_t input_poll_cb = NULL;
static retro_input_state_t input_state_cb = NULL;
static struct retro_log_callback log_iface;
static int have_log_iface = 0;

static int g_loaded = 0;
static int g_running = 0;
static char g_content_path[PATH_BUF] = "";
static char g_runtime_dir[PATH_BUF] = "";
static char g_mrp_name[256] = "";

#define PAD_BUTTONS 16
static int g_pad_key[PAD_BUTTONS];

/* ------------------------------------------------------------------ logging */

static void core_log(enum retro_log_level level, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    buf[sizeof(buf) - 1] = '\0';
    if (have_log_iface && log_iface.log) {
        log_iface.log(level, "%s\n", buf);
    } else {
        fprintf(stderr, "[mrp] %s\n", buf);
    }
}

static void pal_log_sink(const char *line) {
    core_log(RETRO_LOG_INFO, "%s", line);
}

/* ----------------------------------------------------------- file utilities */

static int is_sep(char c) {
    return c == '/' || c == '\\';
}

static void join_path(char *out, size_t n, const char *a, const char *b) {
    if (!a || !*a) {
        snprintf(out, n, "%s", b ? b : "");
    } else if (!b || !*b) {
        snprintf(out, n, "%s", a);
    } else {
        size_t len = strlen(a);
        if (is_sep(a[len - 1])) snprintf(out, n, "%s%s", a, b);
        else snprintf(out, n, "%s/%s", a, b);
    }
}

static void dir_of(const char *path, char *out, size_t n) {
    snprintf(out, n, "%s", path ? path : "");
    char *p = out;
    char *last = NULL;
    for (; *p; p++) {
        if (is_sep(*p)) last = p;
    }
    if (last) {
        if (last == out) last[1] = '\0';
        else *last = '\0';
    } else {
        out[0] = '\0';
    }
}

static const char *base_of(const char *path) {
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (is_sep(*p)) base = p + 1;
    }
    return base;
}

static int file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static int mkdir_p(const char *dir) {
    if (!dir || !*dir) return -1;
    char tmp[PATH_BUF];
    snprintf(tmp, sizeof(tmp), "%s", dir);
    size_t len = strlen(tmp);
    while (len > 1 && is_sep(tmp[len - 1])) tmp[--len] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (is_sep(*p)) {
            char saved = *p;
            *p = '\0';
            if (*tmp && MKDIR(tmp) != 0 && errno != EEXIST) return -1;
            *p = saved;
        }
    }
    if (MKDIR(tmp) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int copy_file(const char *src, const char *dst) {
    if (!file_exists(src)) return -1;
    if (strcmp(src, dst) != 0) {
        char parent[PATH_BUF];
        dir_of(dst, parent, sizeof(parent));
        if (parent[0] && mkdir_p(parent) != 0) {
            core_log(RETRO_LOG_ERROR, "cannot create directory %s", parent);
            return -1;
        }
        FILE *in = fopen(src, "rb");
        if (!in) {
            core_log(RETRO_LOG_ERROR, "cannot open %s", src);
            return -1;
        }
        FILE *out = fopen(dst, "wb");
        if (!out) {
            fclose(in);
            core_log(RETRO_LOG_ERROR, "cannot create %s", dst);
            return -1;
        }
        unsigned char buf[65536];
        size_t n;
        int ok = 1;
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
            if (fwrite(buf, 1, n, out) != n) { ok = 0; break; }
        }
        if (ferror(in)) ok = 0;
        fclose(in);
        if (fclose(out) != 0) ok = 0;
        if (!ok) {
            core_log(RETRO_LOG_ERROR, "failed copying %s -> %s", src, dst);
            return -1;
        }
    }
    return 0;
}

static int find_asset(char *out, size_t n, const char *const *roots, int root_count,
                      const char *rel) {
    char cand[PATH_BUF];
    for (int i = 0; i < root_count; i++) {
        if (!roots[i] || !roots[i][0]) continue;
        join_path(cand, sizeof(cand), roots[i], rel);
        if (file_exists(cand)) {
            snprintf(out, n, "%s", cand);
            return 1;
        }
    }
    return 0;
}

static void make_safe_stem(const char *path, char *out, size_t n) {
    const char *base = base_of(path);
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s", base);
    char *dot = strrchr(tmp, '.');
    if (dot && dot != tmp) *dot = '\0';
    size_t o = 0;
    for (size_t i = 0; tmp[i] && o + 1 < n; i++) {
        unsigned char c = (unsigned char)tmp[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.') out[o++] = (char)c;
        else out[o++] = '_';
    }
    while (o > 0 && out[o - 1] == '.') o--;
    out[o] = '\0';
    if (o == 0) snprintf(out, n, "game");
}

/* --------------------------------------------------------- runtime bootstrap */

static int prepare_runtime(const char *content_path, char *err, size_t err_n) {
    const char *sys_dir = NULL;
    const char *save_dir = NULL;
    if (env_cb) {
        env_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &sys_dir);
        env_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &save_dir);
        if (!sys_dir) env_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &sys_dir);
    }

    char content_dir[PATH_BUF];
    char content_parent[PATH_BUF];
    dir_of(content_path, content_dir, sizeof(content_dir));
    dir_of(content_dir, content_parent, sizeof(content_parent));

    char sys_seed[PATH_BUF] = "";
    if (sys_dir && *sys_dir) join_path(sys_seed, sizeof(sys_seed), sys_dir, "mrp");

    const char *roots[6];
    int nr = 0;
    if (sys_seed[0]) roots[nr++] = sys_seed;
    if (sys_dir && *sys_dir) roots[nr++] = sys_dir;
    if (content_dir[0]) roots[nr++] = content_dir;
    if (content_parent[0]) roots[nr++] = content_parent;

    /* Locate cfunction.ext and gb16.uc2; prefer a root containing both. */
    char cfn[PATH_BUF] = "";
    char font[PATH_BUF] = "";
    char seed_root[PATH_BUF] = "";
    for (int i = 0; i < nr; i++) {
        char c1[PATH_BUF], f1[PATH_BUF];
        join_path(c1, sizeof(c1), roots[i], "cfunction.ext");
        join_path(f1, sizeof(f1), roots[i], "mythroad/system/gb16.uc2");
        if (file_exists(c1) && file_exists(f1)) {
            snprintf(cfn, sizeof(cfn), "%s", c1);
            snprintf(font, sizeof(font), "%s", f1);
            snprintf(seed_root, sizeof(seed_root), "%s", roots[i]);
            break;
        }
    }
    if (!cfn[0]) {
        find_asset(cfn, sizeof(cfn), roots, nr, "cfunction.ext");
        find_asset(font, sizeof(font), roots, nr, "mythroad/system/gb16.uc2");
    }
    if (!cfn[0] || !font[0]) {
        snprintf(err, err_n,
                 "missing MRP runtime assets: put cfunction.ext and "
                 "mythroad/system/gb16.uc2 under <system_dir>/mrp/ "
                 "(cfunction.ext=%s gb16.uc2=%s)",
                 cfn[0] ? "ok" : "missing", font[0] ? "ok" : "missing");
        return 0;
    }

    char save_base[PATH_BUF];
    if (save_dir && *save_dir) {
        snprintf(save_base, sizeof(save_base), "%s", save_dir);
    } else if (sys_dir && *sys_dir) {
        snprintf(save_base, sizeof(save_base), "%s", sys_dir);
    } else {
        snprintf(save_base, sizeof(save_base), ".");
    }
    char saves_root[PATH_BUF];
    join_path(saves_root, sizeof(saves_root), save_base, "mrp");
    char stem[128];
    make_safe_stem(content_path, stem, sizeof(stem));
    join_path(g_runtime_dir, sizeof(g_runtime_dir), saves_root, stem);

    char path[PATH_BUF];
    join_path(path, sizeof(path), g_runtime_dir, "mythroad/system");
    if (mkdir_p(path) != 0) {
        snprintf(err, err_n, "cannot create runtime directory %s", path);
        return 0;
    }

    /* Copy seed assets (overwrite cfunction/font so core updates propagate). */
    join_path(path, sizeof(path), g_runtime_dir, "cfunction.ext");
    if (copy_file(cfn, path) != 0) {
        snprintf(err, err_n, "cannot install cfunction.ext into %s", g_runtime_dir);
        return 0;
    }
    join_path(path, sizeof(path), g_runtime_dir, "mythroad/system/gb16.uc2");
    if (copy_file(font, path) != 0) {
        snprintf(err, err_n, "cannot install gb16.uc2 into %s", g_runtime_dir);
        return 0;
    }

    if (seed_root[0]) {
        static const char *extras[] = {
            "mythroad/system/gb12.uc2",
            "mythroad/system/gb12_uc2.adl",
        };
        for (size_t i = 0; i < sizeof(extras) / sizeof(extras[0]); i++) {
            char src[PATH_BUF], dst[PATH_BUF];
            join_path(src, sizeof(src), seed_root, extras[i]);
            if (!file_exists(src)) continue;
            join_path(dst, sizeof(dst), g_runtime_dir, extras[i]);
            copy_file(src, dst);
        }
    }

    /* Install the selected .mrp into mythroad/<name>.mrp (engine prefixes
     * "mythroad/" for the app package). */
    const char *mrp_base = base_of(content_path);
    snprintf(g_mrp_name, sizeof(g_mrp_name), "%s", mrp_base);
    join_path(path, sizeof(path), g_runtime_dir, "mythroad");
    if (mkdir_p(path) != 0) {
        snprintf(err, err_n, "cannot create %s", path);
        return 0;
    }
    char dst[PATH_BUF];
    join_path(dst, sizeof(dst), path, g_mrp_name);
    if (copy_file(content_path, dst) != 0) {
        snprintf(err, err_n, "cannot install content %s", content_path);
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ input */

static int map_retro_key(unsigned keycode) {
    if (keycode >= RETROK_0 && keycode <= RETROK_9)
        return MRP_KEY_0 + (int)(keycode - RETROK_0);
    if (keycode >= RETROK_KP0 && keycode <= RETROK_KP9)
        return MRP_KEY_0 + (int)(keycode - RETROK_KP0);
    switch (keycode) {
        case RETROK_ASTERISK:
        case RETROK_KP_MULTIPLY:
        case RETROK_MINUS:
        case RETROK_KP_MINUS: return MRP_KEY_STAR;
        case RETROK_HASH:
        case RETROK_EQUALS:
        case RETROK_KP_PLUS: return MRP_KEY_POUND;
        case RETROK_UP:
        case RETROK_w: return MRP_KEY_UP;
        case RETROK_DOWN:
        case RETROK_s: return MRP_KEY_DOWN;
        case RETROK_LEFT:
        case RETROK_a: return MRP_KEY_LEFT;
        case RETROK_RIGHT:
        case RETROK_d: return MRP_KEY_RIGHT;
        case RETROK_RETURN:
        case RETROK_KP_ENTER:
        case RETROK_SPACE: return MRP_KEY_SELECT;
        case RETROK_q:
        case RETROK_LEFTBRACKET: return MRP_KEY_SOFTLEFT;
        case RETROK_e:
        case RETROK_RIGHTBRACKET: return MRP_KEY_SOFTRIGHT;
        case RETROK_TAB: return MRP_KEY_SEND;
        case RETROK_ESCAPE: return MRP_KEY_POWER;
        case RETROK_BACKSPACE:
        case RETROK_DELETE: return MRP_KEY_CLEAR;
        case RETROK_z: return MRP_KEY_A;
        case RETROK_x: return MRP_KEY_B;
        case RETROK_c: return MRP_KEY_CAPTURE;
        case RETROK_F1: return MRP_KEY_VOLUME_UP;
        case RETROK_F2: return MRP_KEY_VOLUME_DOWN;
        default: return -1;
    }
}

static void RETRO_CALLCONV keyboard_event(bool down, unsigned keycode,
                                         uint32_t character, uint16_t mod) {
    (void)character;
    (void)mod;
    if (!g_running) return;
    int k = map_retro_key(keycode);
    if (k >= 0) mrp_engine_key(k, down ? 1 : 0);
}

/* Map a RetroPad button to a T9 key.  With L2 held a numeric layer mirrors a
 * phone keypad so pad-only frontends can type digits: dpad 2/4/6/8, A=5,
 * B=0, X=7, Y=9, L=1, R=3, Select=*, Start=#. */
static int map_pad_button(int id, int numeric_layer) {
    if (numeric_layer) {
        switch (id) {
            case RETRO_DEVICE_ID_JOYPAD_UP:    return MRP_KEY_2;
            case RETRO_DEVICE_ID_JOYPAD_DOWN:  return MRP_KEY_8;
            case RETRO_DEVICE_ID_JOYPAD_LEFT:  return MRP_KEY_4;
            case RETRO_DEVICE_ID_JOYPAD_RIGHT: return MRP_KEY_6;
            case RETRO_DEVICE_ID_JOYPAD_A:     return MRP_KEY_5;
            case RETRO_DEVICE_ID_JOYPAD_B:     return MRP_KEY_0;
            case RETRO_DEVICE_ID_JOYPAD_X:     return MRP_KEY_7;
            case RETRO_DEVICE_ID_JOYPAD_Y:     return MRP_KEY_9;
            case RETRO_DEVICE_ID_JOYPAD_L:     return MRP_KEY_1;
            case RETRO_DEVICE_ID_JOYPAD_R:     return MRP_KEY_3;
            case RETRO_DEVICE_ID_JOYPAD_SELECT: return MRP_KEY_STAR;
            case RETRO_DEVICE_ID_JOYPAD_START:  return MRP_KEY_POUND;
            default: return -1;
        }
    }
    switch (id) {
        case RETRO_DEVICE_ID_JOYPAD_UP:     return MRP_KEY_UP;
        case RETRO_DEVICE_ID_JOYPAD_DOWN:   return MRP_KEY_DOWN;
        case RETRO_DEVICE_ID_JOYPAD_LEFT:   return MRP_KEY_LEFT;
        case RETRO_DEVICE_ID_JOYPAD_RIGHT:  return MRP_KEY_RIGHT;
        case RETRO_DEVICE_ID_JOYPAD_A:      return MRP_KEY_SELECT;
        case RETRO_DEVICE_ID_JOYPAD_B:      return MRP_KEY_SOFTRIGHT;
        case RETRO_DEVICE_ID_JOYPAD_X:      return MRP_KEY_SOFTLEFT;
        case RETRO_DEVICE_ID_JOYPAD_Y:      return MRP_KEY_CLEAR;
        case RETRO_DEVICE_ID_JOYPAD_SELECT: return MRP_KEY_STAR;
        case RETRO_DEVICE_ID_JOYPAD_START:  return MRP_KEY_POUND;
        case RETRO_DEVICE_ID_JOYPAD_L:      return MRP_KEY_SEND;
        /* L2 is the numeric modifier; L3/R3/R2 are intentionally unused. */
        default: return -1;
    }
}

static void poll_pad_input(void) {
    if (!input_state_cb) return;
    int bits[PAD_BUTTONS];
    for (int i = 0; i < PAD_BUTTONS; i++) {
        bits[i] = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, i) ? 1 : 0;
    }
    int layer = bits[RETRO_DEVICE_ID_JOYPAD_L2];
    for (int i = 0; i < PAD_BUTTONS; i++) {
        int new_key = bits[i] ? map_pad_button(i, layer) : -1;
        int old_key = g_pad_key[i];
        if (old_key == new_key) continue;
        if (old_key >= 0 && g_running) mrp_engine_key(old_key, 0);
        if (new_key >= 0 && g_running) mrp_engine_key(new_key, 1);
        g_pad_key[i] = new_key;
    }
}

/* RETRO_DEVICE_POINTER exposes touch/mouse coordinates over the game screen
 * as [-0x7fff, 0x7fff].  Follow the same shell-level gesture policy as
 * platforms/esp32/main/touch_ft6336.c:
 *   tap left third   -> SOFTLEFT
 *   tap middle third -> SELECT
 *   tap right third  -> SOFTRIGHT
 *   swipe            -> direction keys
 * Only finger 0 is tracked.  Gestures are emitted on release as a synthetic
 * press/release pair; raw coordinates never enter the engine. */
#define POINTER_SWIPE_THRESHOLD 30 /* logical pixels (12.5% of SCREEN_W) */

typedef struct {
    int active;
    int start_x, start_y;
    int last_x, last_y;
} pointer_gesture_t;
static pointer_gesture_t g_pointer;

static int pointer_axis_to_screen(int16_t v, int size) {
    int px = (int)(((int64_t)((int)v + 0x7fff) * size) / 0xffff);
    if (px < 0) px = 0;
    if (px >= size) px = size - 1;
    return px;
}

static int pointer_tap_key(int x) {
    if (x < SCREEN_W / 3) return MRP_KEY_SOFTLEFT;
    if (x >= (SCREEN_W * 2) / 3) return MRP_KEY_SOFTRIGHT;
    return MRP_KEY_SELECT;
}

static void emit_gesture_key(int key) {
    if (!g_running) return;
    mrp_engine_key(key, 1);
    mrp_engine_key(key, 0);
}

static void reset_pointer_gesture(void) {
    memset(&g_pointer, 0, sizeof(g_pointer));
}

static void poll_pointer_input(void) {
    if (!input_state_cb) return;
    int pressed = input_state_cb(0, RETRO_DEVICE_POINTER, 0,
                                 RETRO_DEVICE_ID_POINTER_PRESSED) != 0;
    if (pressed) {
        int x = pointer_axis_to_screen(
            (int16_t)input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_X),
            SCREEN_W);
        int y = pointer_axis_to_screen(
            (int16_t)input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_Y),
            SCREEN_H);
        if (!g_pointer.active) {
            g_pointer.active = 1;
            g_pointer.start_x = g_pointer.last_x = x;
            g_pointer.start_y = g_pointer.last_y = y;
        } else {
            g_pointer.last_x = x;
            g_pointer.last_y = y;
        }
        return;
    }
    if (!g_pointer.active) return;
    g_pointer.active = 0;
    int dx = g_pointer.last_x - g_pointer.start_x;
    int dy = g_pointer.last_y - g_pointer.start_y;
    int adx = dx < 0 ? -dx : dx;
    int ady = dy < 0 ? -dy : dy;
    if (adx > POINTER_SWIPE_THRESHOLD || ady > POINTER_SWIPE_THRESHOLD) {
        if (adx > ady) emit_gesture_key(dx > 0 ? MRP_KEY_RIGHT : MRP_KEY_LEFT);
        else emit_gesture_key(dy > 0 ? MRP_KEY_DOWN : MRP_KEY_UP);
    } else {
        emit_gesture_key(pointer_tap_key(g_pointer.last_x));
    }
}

/* ------------------------------------------------------------ engine start */

static int start_engine(void) {
    pal_libretro_reset_frame();
    pal_libretro_reset_clock();
    for (int i = 0; i < PAD_BUTTONS; i++) g_pad_key[i] = -1;
    reset_pointer_gesture();

    mrp_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.runtime_dir = g_runtime_dir;
    cfg.mrp_path = g_mrp_name;
    cfg.entry = "start.mr";
    if (mrp_engine_init(&cfg) != 0) {
        core_log(RETRO_LOG_ERROR, "mrp_engine_init failed for %s", g_mrp_name);
        return 0;
    }
    g_running = 1;
    g_loaded = 1;
    core_log(RETRO_LOG_INFO, "loaded %s (runtime=%s)", g_mrp_name, g_runtime_dir);
    return 1;
}

/* --------------------------------------------------------------- libretro */

RETRO_API void retro_set_environment(retro_environment_t cb) {
    env_cb = cb;
    if (cb) {
        if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log_iface) && log_iface.log)
            have_log_iface = 1;
    }
    pal_libretro_set_log_sink(pal_log_sink);
}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t cb) { audio_cb = cb; }
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) {
    audio_batch_cb = cb;
}
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }

RETRO_API void retro_init(void) {
    (void)audio_cb;
    (void)audio_batch_cb;
    g_loaded = 0;
    g_running = 0;
    g_runtime_dir[0] = '\0';
    g_mrp_name[0] = '\0';
    g_content_path[0] = '\0';
    for (int i = 0; i < PAD_BUTTONS; i++) g_pad_key[i] = -1;
    reset_pointer_gesture();
}

RETRO_API void retro_deinit(void) {
    if (g_loaded) {
        mrp_engine_shutdown();
        g_loaded = 0;
        g_running = 0;
    }
}

RETRO_API unsigned retro_api_version(void) {
    return RETRO_API_VERSION;
}

RETRO_API void retro_get_system_info(struct retro_system_info *info) {
    if (!info) return;
    memset(info, 0, sizeof(*info));
    info->library_name = "mrp";
    info->library_version = "0.1";
    info->valid_extensions = "mrp|MRP";
    info->need_fullpath = true;
    info->block_extract = true;
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info *info) {
    if (!info) return;
    memset(info, 0, sizeof(*info));
    info->geometry.base_width = SCREEN_W;
    info->geometry.base_height = SCREEN_H;
    info->geometry.max_width = SCREEN_W;
    info->geometry.max_height = SCREEN_H;
    info->geometry.aspect_ratio = (float)SCREEN_W / (float)SCREEN_H;
    info->timing.fps = 60.0;
    info->timing.sample_rate = 44100.0;
}

RETRO_API void retro_set_controller_port_device(unsigned port, unsigned device) {
    (void)port;
    (void)device;
}

RETRO_API bool retro_load_game(const struct retro_game_info *game) {
    if (g_loaded) retro_unload_game();
    if (!game || !game->path || !game->path[0]) {
        core_log(RETRO_LOG_ERROR, "content path is empty");
        return false;
    }

    if (env_cb) {
        enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_RGB565;
        if (!env_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt)) {
            core_log(RETRO_LOG_ERROR, "frontend rejected RGB565 pixel format");
            return false;
        }
    }

    snprintf(g_content_path, sizeof(g_content_path), "%s", game->path);
    char err[512] = "";
    if (!prepare_runtime(game->path, err, sizeof(err))) {
        core_log(RETRO_LOG_ERROR, "%s", err);
        return false;
    }

    if (!start_engine()) return false;

    if (env_cb) {
        struct retro_keyboard_callback kb;
        kb.callback = keyboard_event;
        env_cb(RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK, &kb);
    }
    return true;
}

RETRO_API bool retro_load_game_special(unsigned game_type,
                                       const struct retro_game_info *info,
                                       size_t num_info) {
    (void)game_type;
    (void)info;
    (void)num_info;
    return false;
}

RETRO_API void retro_unload_game(void) {
    if (g_loaded) {
        mrp_engine_shutdown();
        g_loaded = 0;
        g_running = 0;
        core_log(RETRO_LOG_INFO, "unloaded");
    }
}

RETRO_API void retro_reset(void) {
    if (!g_loaded) return;
    mrp_engine_shutdown();
    g_loaded = 0;
    g_running = 0;
    if (!start_engine()) {
        core_log(RETRO_LOG_ERROR, "reset failed");
    }
}

RETRO_API void retro_run(void) {
    if (!g_loaded || !g_running) return;

    if (input_poll_cb) input_poll_cb();
    poll_pad_input();
    poll_pointer_input();

    pal_libretro_add_ms(FRAME_MS);

    int r = MRP_TICK_IDLE;
    for (int guard = 0; guard < 64; guard++) {
        r = mrp_engine_tick();
        if (r == MRP_TICK_EXIT || r == MRP_TICK_ERROR) break;
        if (mrp_engine_pending_input()) continue;
        uint32_t to = mrp_engine_next_timeout_ms();
        if (to == 0) continue; /* due timer within this frame */
        break;
    }
    if (r == MRP_TICK_EXIT) {
        core_log(RETRO_LOG_INFO, "MRP requested exit");
        g_running = 0;
    } else if (r == MRP_TICK_ERROR) {
        core_log(RETRO_LOG_ERROR, "MRP engine error");
        g_running = 0;
    }

    if (video_cb) {
        video_cb(pal_libretro_frame(), SCREEN_W, SCREEN_H, SCREEN_W * 2);
    }
}

RETRO_API size_t retro_serialize_size(void) { return 0; }
RETRO_API bool retro_serialize(void *data, size_t len) {
    (void)data;
    (void)len;
    return false;
}
RETRO_API bool retro_unserialize(const void *data, size_t len) {
    (void)data;
    (void)len;
    return false;
}
RETRO_API void retro_cheat_reset(void) {}
RETRO_API void retro_cheat_set(unsigned index, bool enabled, const char *code) {
    (void)index;
    (void)enabled;
    (void)code;
}
RETRO_API unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }
RETRO_API void *retro_get_memory_data(unsigned id) {
    (void)id;
    return NULL;
}
RETRO_API size_t retro_get_memory_size(unsigned id) {
    (void)id;
    return 0;
}
