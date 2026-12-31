#include "libretro.h"

#include "common/hash.h"
#include "common/version.h"
#include "shell/libretro/audio_out.h"
#include "shell/libretro/input_map.h"
#include "shell/libretro/session.h"

#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif

#define SM_LR_PATH_MAX 1024
#define SM_LR_MESSAGE_MAX 512

static retro_environment_t environ_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_t audio_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static retro_log_printf_t log_cb;

static SmLibretroSession *g_session;
static SmLibretroAudio g_audio;
static SmLibretroInput g_input;
static SmLibretroOptions g_options = {1, 60, true, 0, false, false, 0, false};
static int g_dpad_mode = SM_LR_DPAD_ARROWS;
static int g_frame;
static bool g_finished = true;
static bool g_shutdown_sent;
#ifdef _WIN32
static bool g_timer_active;
#endif

static char g_game_path[SM_LR_PATH_MAX];
static char g_save_dir[SM_LR_PATH_MAX];
static char g_system_dir[SM_LR_PATH_MAX];
static char g_message[SM_LR_MESSAGE_MAX];

static const struct retro_variable g_variables[] = {
    {"j2me_midlet", "MIDlet index; 1|2|3|4"},
    {"j2me_fps", "Frame rate; 60|50|30"},
    {"j2me_clock", "Guest clock; frame|wall"},
    {"j2me_dpad", "D-pad mapping; arrows|numbers|both"},
    {"j2me_softkeys", "Softkey layout; xy|lr"},
    {"j2me_keyboard", "Keyboard device; disabled|enabled"},
    {"j2me_http", "Network (HTTP/TCP); disabled|enabled"},
    {"j2me_font", "CJK font; embedded|system"},
    {NULL, NULL},
};

static const struct retro_input_descriptor g_descriptors_xy[] = {
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "Up"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "Down"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "Fire"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Confirm (5)"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "Soft left"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "Soft right"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "Star (*)"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "Pound (#)"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Fire"},
    {0, 0, 0, 0, NULL},
};

static const struct retro_input_descriptor g_descriptors_lr[] = {
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "Up"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "Down"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "Fire"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Confirm (5)"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "Star (*)"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "Pound (#)"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "Soft left"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "Soft right"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Fire"},
    {0, 0, 0, 0, NULL},
};

static void lr_log(enum retro_log_level level, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    if (log_cb != NULL) {
        char buffer[1024];
        (void)vsnprintf(buffer, sizeof(buffer), fmt, args);
        log_cb(level, "%s", buffer);
    } else {
        (void)vfprintf(stderr, fmt, args);
    }
    va_end(args);
}

static void input_trace(void *user, int32_t key, bool down, bool keyboard)
{
    (void)user;
    if (getenv("SHARME_LR_TRACE") != NULL) {
        lr_log(RETRO_LOG_INFO,
               "j2me: input frame=%d key=%d down=%d keyboard=%d\n", g_frame,
               key, down ? 1 : 0, keyboard ? 1 : 0);
    }
}

static void lr_notify(const char *message)
{
    if (message == NULL || message[0] == '\0' || environ_cb == NULL) {
        return;
    }
    (void)snprintf(g_message, sizeof(g_message), "%s", message);
    struct retro_message msg;
    msg.msg = g_message;
    msg.frames = 300;
    (void)environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &msg);
}

static void capture_directory(unsigned command, char *out, size_t cap)
{
    const char *directory = NULL;
    if (out == NULL || cap == 0) {
        return;
    }
    out[0] = '\0';
    if (environ_cb != NULL &&
        environ_cb(command, &directory) && directory != NULL) {
        (void)snprintf(out, cap, "%s", directory);
    }
}

static bool read_option(const char *key, char *out, size_t cap)
{
    if (out == NULL || cap == 0 || environ_cb == NULL) {
        return false;
    }
    out[0] = '\0';
    struct retro_variable variable;
    variable.key = key;
    variable.value = NULL;
    if (!environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &variable) ||
        variable.value == NULL) {
        return false;
    }
    (void)snprintf(out, cap, "%s", variable.value);
    return true;
}

static void read_options(void)
{
    char value[64];
    g_options.midlet_index = 1;
    g_options.fps = 60;
    g_options.frame_clock = true;
    g_options.frames = 0;
    g_options.keyboard = false;
    g_options.network = false;
    g_options.softkeys = SM_LR_SOFTKEYS_XY;
    g_options.system_font = false;
    g_dpad_mode = SM_LR_DPAD_ARROWS;

    /* Hidden diagnostic bound used by the headless regression host.  It is
     * not a user-facing core option: production sessions stay endless. */
    const char *test_frames = getenv("SHARME_LR_FRAMES");
    if (test_frames != NULL) {
        int frames = atoi(test_frames);
        if (frames > 0) {
            g_options.frames = frames;
        }
    }

    if (read_option("j2me_midlet", value, sizeof(value))) {
        int index = atoi(value);
        if (index >= 1 && index <= 16) {
            g_options.midlet_index = index;
        }
    }
    if (read_option("j2me_fps", value, sizeof(value))) {
        int fps = atoi(value);
        if (fps == 30 || fps == 50 || fps == 60) {
            g_options.fps = fps;
        }
    }
    if (read_option("j2me_clock", value, sizeof(value))) {
        g_options.frame_clock = strcmp(value, "wall") != 0;
    }
    if (read_option("j2me_dpad", value, sizeof(value))) {
        if (strcmp(value, "numbers") == 0) {
            g_dpad_mode = SM_LR_DPAD_NUMBERS;
        } else if (strcmp(value, "both") == 0) {
            g_dpad_mode = SM_LR_DPAD_BOTH;
        }
    }
    if (read_option("j2me_keyboard", value, sizeof(value))) {
        g_options.keyboard = strcmp(value, "enabled") == 0;
    }
    if (read_option("j2me_softkeys", value, sizeof(value))) {
        g_options.softkeys = strcmp(value, "lr") == 0
                                 ? SM_LR_SOFTKEYS_LR
                                 : SM_LR_SOFTKEYS_XY;
    }
    if (read_option("j2me_http", value, sizeof(value))) {
        g_options.network = strcmp(value, "enabled") == 0;
    }
    if (read_option("j2me_font", value, sizeof(value))) {
        g_options.system_font = strcmp(value, "system") == 0;
    }
}

/* Content name for the per-game save directory.  Keep it path-safe even when
 * the jar name contains CJK or shell metacharacters.  A short hash of the raw
 * name keeps different CJK titles from collapsing to the same underscores. */
static void content_name(const char *path, char *out, size_t cap)
{
    const char *base = path;
    for (const char *p = path; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }
    size_t raw_length = strlen(base);
    const char *dot = strrchr(base, '.');
    if (dot != NULL && dot != base) {
        raw_length = (size_t)(dot - base);
    }
    uint32_t hash = sm_fnv1a32(base, raw_length);
    size_t length = raw_length;
    if (length >= cap) {
        length = cap > 0 ? cap - 1 : 0;
    }
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)base[i];
        out[i] = (isalnum(c) || c == '.' || c == '-' || c == '_') ? (char)c
                                                                 : '_';
    }
    if (length == 0 && cap > 0) {
        (void)snprintf(out, cap, "game_%08x", hash);
        return;
    }
    if (cap > 0) {
        if (length + 10u < cap) {
            (void)snprintf(out + length, cap - length, "_%08x", hash);
        } else {
            out[length] = '\0';
        }
    }
}

static bool build_save_root(const char *save_dir, const char *jar_path,
                            char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return false;
    }
    if (save_dir != NULL && save_dir[0] != '\0') {
        char name[128];
        content_name(jar_path, name, sizeof(name));
        int written = snprintf(out, cap, "%s/J2ME/%s", save_dir, name);
        return written > 0 && (size_t)written < cap;
    }
    const char *fallback = getenv("SHARME_RMS_ROOT");
    if (fallback != NULL && fallback[0] != '\0') {
        int written = snprintf(out, cap, "%s", fallback);
        return written > 0 && (size_t)written < cap;
    }
    return false;
}

static bool request_pixel_format(void)
{
    if (environ_cb == NULL) {
        return true;
    }
    enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
    return environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format);
}

static void stop_session(void)
{
    if (g_session != NULL) {
        sm_lr_session_destroy(g_session);
        g_session = NULL;
    }
    g_finished = true;
}

static bool start_session(const char *path, char *errbuf, size_t errcap)
{
    read_options();
    if (!request_pixel_format()) {
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap,
                           "frontend rejected XRGB8888 pixel format");
        }
        return false;
    }

    char save_root[SM_LR_PATH_MAX];
    bool have_save_root =
        build_save_root(g_save_dir, path, save_root, sizeof(save_root));
    if (!have_save_root) {
        lr_log(RETRO_LOG_WARN,
               "j2me: no save directory; RecordStore persistence is off\n");
    }

    g_session = sm_lr_session_create(path, have_save_root ? save_root : NULL,
                                     &g_options, errbuf, errcap);
    if (g_session == NULL) {
        return false;
    }

    sm_lr_audio_init(&g_audio, g_options.fps);
    sm_lr_input_init(&g_input, g_dpad_mode, g_options.keyboard,
                     g_options.softkeys);
    g_frame = 0;
    g_finished = false;
    g_shutdown_sent = false;
    (void)snprintf(g_game_path, sizeof(g_game_path), "%s", path);

    if (environ_cb != NULL) {
        const struct retro_input_descriptor *descriptors =
            g_options.softkeys == SM_LR_SOFTKEYS_LR ? g_descriptors_lr
                                                    : g_descriptors_xy;
        (void)environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS,
                         (void *)descriptors);
    }
    lr_log(RETRO_LOG_INFO,
           "j2me: loaded %s as %s (%d fps, clock=%s, network=%s)\n", path,
           sm_lr_session_class(g_session), g_options.fps,
           g_options.frame_clock ? "frame" : "wall",
           g_options.network ? "enabled" : "disabled");
    return true;
}

RETRO_API void retro_set_environment(retro_environment_t cb)
{
    environ_cb = cb;
    if (environ_cb != NULL) {
        (void)environ_cb(RETRO_ENVIRONMENT_SET_VARIABLES,
                         (void *)g_variables);
    }
}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb)
{
    video_cb = cb;
}

RETRO_API void retro_set_audio_sample(retro_audio_sample_t cb)
{
    audio_cb = cb;
}

RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb)
{
    audio_batch_cb = cb;
}

RETRO_API void retro_set_input_poll(retro_input_poll_t cb)
{
    input_poll_cb = cb;
}

RETRO_API void retro_set_input_state(retro_input_state_t cb)
{
    input_state_cb = cb;
}

RETRO_API void retro_init(void)
{
#ifdef _WIN32
    if (!g_timer_active) {
        timeBeginPeriod(1);
        g_timer_active = true;
    }
#endif
    stop_session();
    sm_lr_input_set_trace(input_trace, NULL);
    g_options.midlet_index = 1;
    g_options.fps = 60;
    g_options.frame_clock = true;
    g_options.frames = 0;
    g_options.keyboard = false;
    g_options.network = false;
    g_options.softkeys = SM_LR_SOFTKEYS_XY;
    g_options.system_font = false;
    g_dpad_mode = SM_LR_DPAD_ARROWS;
    g_session = NULL;
    g_frame = 0;
    g_finished = true;
    g_shutdown_sent = false;
    g_game_path[0] = '\0';

    if (environ_cb != NULL) {
        struct retro_log_callback callback;
        if (environ_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &callback)) {
            log_cb = callback.log;
        }
    }
}

RETRO_API void retro_deinit(void)
{
    stop_session();
    g_game_path[0] = '\0';
    g_frame = 0;
#ifdef _WIN32
    if (g_timer_active) {
        timeEndPeriod(1);
        g_timer_active = false;
    }
#endif
}

RETRO_API unsigned retro_api_version(void)
{
    return RETRO_API_VERSION;
}

RETRO_API void retro_get_system_info(struct retro_system_info *info)
{
    if (info == NULL) {
        return;
    }
    memset(info, 0, sizeof(*info));
    info->library_name = "J2ME";
    info->library_version = J2ME_VERSION;
    info->valid_extensions = "jar";
    info->need_fullpath = true;
    info->block_extract = true;
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info *info)
{
    if (info == NULL) {
        return;
    }
    memset(info, 0, sizeof(*info));
    info->geometry.base_width = 240;
    info->geometry.base_height = 320;
    info->geometry.max_width = 240;
    info->geometry.max_height = 320;
    info->geometry.aspect_ratio = 3.0f / 4.0f;
    info->timing.fps = g_session != NULL ? (double)g_options.fps : 60.0;
    info->timing.sample_rate = 22050.0;
}

RETRO_API void retro_set_controller_port_device(unsigned port, unsigned device)
{
    (void)port;
    (void)device;
}

RETRO_API void retro_reset(void)
{
    if (g_game_path[0] == '\0') {
        return;
    }
    char path[SM_LR_PATH_MAX];
    (void)snprintf(path, sizeof(path), "%s", g_game_path);
    char error[256];
    stop_session();
    if (!start_session(path, error, sizeof(error))) {
        lr_log(RETRO_LOG_ERROR, "j2me: reset failed: %s\n",
               error[0] != '\0' ? error : "unknown error");
        lr_notify(error[0] != '\0' ? error : "J2ME reset failed");
    }
}

RETRO_API void retro_run(void)
{
    if (g_session == NULL) {
        return;
    }

    bool trace = getenv("SHARME_LR_TRACE") != NULL;
    if (trace && g_frame == 0) {
        lr_log(RETRO_LOG_INFO,
               "j2me: callbacks poll=%d state=%d video=%d audio=%d\n",
               input_poll_cb != NULL ? 1 : 0, input_state_cb != NULL ? 1 : 0,
               video_cb != NULL ? 1 : 0, audio_batch_cb != NULL ? 1 : 0);
    }
    if (trace && g_frame % 60 == 0) {
        SmEngineStatus trace_status;
        sm_lr_session_status(g_session, &trace_status);
        lr_log(RETRO_LOG_INFO,
               "j2me: frontend frame=%d engine=%d painted=%d hash=%08x "
               "finished=%d\n",
               g_frame, trace_status.frames_executed,
               trace_status.painted_any ? 1 : 0, trace_status.frame_hash,
               g_finished ? 1 : 0);
    }

    if (input_poll_cb != NULL) {
        input_poll_cb();
    }
    if (trace && input_state_cb != NULL) {
        int16_t pad_x =
            input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X);
        int16_t key_s =
            input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_s);
        int16_t key_a =
            input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_a);
        if (pad_x != 0 || key_s != 0 || key_a != 0) {
            lr_log(RETRO_LOG_INFO,
                   "j2me: raw frame=%d padX=%d key_s=%d key_a=%d\n", g_frame,
                   pad_x, key_s, key_a);
        }
    }
    sm_lr_input_frame(&g_input, input_state_cb,
                      sm_lr_session_engine(g_session));

    if (!g_finished) {
        SmEngineFrame frame_out;
        char error[256];
        error[0] = '\0';
        if (!sm_lr_session_step(g_session, g_frame, &frame_out, error,
                                sizeof(error))) {
            lr_log(RETRO_LOG_ERROR, "j2me: frame %d failed: %s\n", g_frame,
                   error[0] != '\0' ? error : "unknown error");
            lr_notify(error[0] != '\0' ? error : "J2ME frame failed");
            g_finished = true;
            if (!g_shutdown_sent && environ_cb != NULL) {
                (void)environ_cb(RETRO_ENVIRONMENT_SHUTDOWN, NULL);
                g_shutdown_sent = true;
            }
        } else {
            g_frame++;
            if (trace && (g_frame % 60 == 0 || frame_out.destroyed ||
                          frame_out.stopping)) {
                lr_log(RETRO_LOG_INFO,
                       "j2me: step=%d painted=%d need=%d destroyed=%d "
                       "stopping=%d paused=%d\n",
                       g_frame, frame_out.painted ? 1 : 0,
                       frame_out.need_paint ? 1 : 0,
                       frame_out.destroyed ? 1 : 0,
                       frame_out.stopping ? 1 : 0,
                       frame_out.paused ? 1 : 0);
            }
            if (frame_out.destroyed || frame_out.stopping) {
                g_finished = true;
                lr_log(RETRO_LOG_INFO, "j2me: MIDlet finished\n");
                if (!g_shutdown_sent && environ_cb != NULL) {
                    lr_log(RETRO_LOG_INFO, "j2me: requesting shutdown\n");
                    (void)environ_cb(RETRO_ENVIRONMENT_SHUTDOWN, NULL);
                    g_shutdown_sent = true;
                }
            }
        }
    }

    const uint32_t *surface = sm_lr_session_surface(g_session);
    int width = sm_lr_session_width(g_session);
    int height = sm_lr_session_height(g_session);
    if (video_cb != NULL && surface != NULL && width > 0 && height > 0) {
        video_cb(surface, (unsigned)width, (unsigned)height,
                 (size_t)width * sizeof(uint32_t));
    }

    const int16_t *stereo = NULL;
    size_t frames =
        sm_lr_audio_produce(&g_audio, sm_lr_session_mixer(g_session), &stereo);
    if (frames > 0) {
        if (audio_batch_cb != NULL) {
            (void)audio_batch_cb(stereo, frames);
        } else if (audio_cb != NULL) {
            for (size_t i = 0; i < frames; i++) {
                audio_cb(stereo[i * 2], stereo[i * 2 + 1]);
            }
        }
    }
}

RETRO_API size_t retro_serialize_size(void)
{
    return 0;
}

RETRO_API bool retro_serialize(void *data, size_t size)
{
    (void)data;
    (void)size;
    return false;
}

RETRO_API bool retro_unserialize(const void *data, size_t size)
{
    (void)data;
    (void)size;
    return false;
}

RETRO_API void retro_cheat_reset(void)
{
}

RETRO_API void retro_cheat_set(unsigned index, bool enabled, const char *code)
{
    (void)index;
    (void)enabled;
    (void)code;
}

RETRO_API bool retro_load_game(const struct retro_game_info *game)
{
    stop_session();
    g_game_path[0] = '\0';
    if (game == NULL || game->path == NULL || game->path[0] == '\0') {
        lr_notify("J2ME requires a .jar path");
        return false;
    }

    capture_directory(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, g_save_dir,
                      sizeof(g_save_dir));
    capture_directory(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, g_system_dir,
                      sizeof(g_system_dir));
    lr_log(RETRO_LOG_INFO, "j2me: save dir '%s'\n",
           g_save_dir[0] != '\0' ? g_save_dir : "(none)");

    char error[256];
    error[0] = '\0';
    if (!start_session(game->path, error, sizeof(error))) {
        lr_log(RETRO_LOG_ERROR, "j2me: load failed: %s\n",
               error[0] != '\0' ? error : "unknown error");
        lr_notify(error[0] != '\0' ? error : "J2ME could not load the jar");
        return false;
    }
    return true;
}

RETRO_API bool retro_load_game_special(unsigned type,
                                       const struct retro_game_info *info,
                                       size_t num_info)
{
    (void)type;
    (void)info;
    (void)num_info;
    return false;
}

RETRO_API void retro_unload_game(void)
{
    if (g_session != NULL) {
        lr_log(RETRO_LOG_INFO, "j2me: unload after %d frontend frames\n",
               g_frame);
    }
    stop_session();
    g_game_path[0] = '\0';
    g_frame = 0;
}

RETRO_API unsigned retro_get_region(void)
{
    return RETRO_REGION_NTSC;
}

RETRO_API void *retro_get_memory_data(unsigned id)
{
    (void)id;
    return NULL;
}

RETRO_API size_t retro_get_memory_size(unsigned id)
{
    (void)id;
    return 0;
}
