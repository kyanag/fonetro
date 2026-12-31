/*
 * Generic libretro API v1 input probe core (no game logic).
 *
 * Records every input the host delivers, across all standard libretro input
 * paths, so input forwarding can be verified independently of any real game:
 *   - T9 / feature-phone keys: RETROK_0..9, ASTERISK, HASH, RETURN, q/e,
 *     UP/DOWN/LEFT/RIGHT, etc.
 *   - ordinary keyboard keys, UTF-32 characters and RETROKMOD_* modifiers via
 *     SET_KEYBOARD_CALLBACK or input_state(RETRO_DEVICE_KEYBOARD)
 *   - RetroPad buttons via input_state(RETRO_DEVICE_JOYPAD)
 *   - touch/pointer press/release via input_state(RETRO_DEVICE_POINTER)
 *
 * Options:
 *   input_probe_mode   = callback | poll | joypad | all  (default callback)
 *   input_probe_frames = 0 (auto-shutdown frame count; 0 = run until closed)
 *
 * Log lines:
 *   [inputprobe] frame=N src=<path> down=<0|1> key=NAME(code) char=U+XXXX mod=0xXXXX
 *   [inputprobe] frame=N tick
 *   [inputprobe] summary down=N up=N chars=N pad=N ptr=N
 */
#include "libretro.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/time.h>
#include <time.h>
#endif

static void local_time_str(char *buf, size_t n)
{
#ifdef _WIN32
   SYSTEMTIME st;
   GetLocalTime(&st);
   snprintf(buf, n, "%02u:%02u:%02u.%03u",
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
#else
   struct timeval tv;
   gettimeofday(&tv, NULL);
   struct tm now;
   localtime_r(&tv.tv_sec, &now);
   snprintf(buf, n, "%02d:%02d:%02d.%03ld",
            now.tm_hour, now.tm_min, now.tm_sec,
            (long)(tv.tv_usec / 1000));
#endif
}

static retro_environment_t g_env = NULL;
static retro_video_refresh_t g_video = NULL;
static retro_audio_sample_t g_audio_sample = NULL;
static retro_audio_sample_batch_t g_audio_batch = NULL;
static retro_input_poll_t g_input_poll = NULL;
static retro_input_state_t g_input_state = NULL;
static retro_log_printf_t g_log = NULL;

static unsigned g_frame = 0;
static bool g_loaded = false;
static bool g_init = false;
static bool g_shutdown_sent = false;
static unsigned g_total_frames = 40;
static bool g_mode_callback = true;
static bool g_mode_poll = false;
static bool g_mode_joypad = false;
static bool g_tick_log = false;

static bool g_key_down[RETROK_LAST];
static bool g_pad_down[16];
static bool g_pointer_down = false;

static unsigned g_down_count = 0;
static unsigned g_up_count = 0;
static unsigned g_char_count = 0;
static unsigned g_pad_count = 0;
static unsigned g_pointer_count = 0;
static unsigned g_last_key = 0;
static uint32_t g_last_char = 0;
static uint16_t g_last_mod = 0;

static uint32_t g_pixels[240 * 320];
static int16_t g_audio[256 * 2];

/* On-screen event history (most recent first), plus a minimal 5x7 font. */
#define HISTORY_MAX 14
#define LINE_CHARS 48
static char g_history[HISTORY_MAX][LINE_CHARS];
static unsigned g_history_next = 0;
static unsigned g_history_count = 0;

/* 5x7 bitmap font, indexed by ASCII ' '..'Z'. */
static const uint8_t g_font[59][7] = {
    { 0, 0, 0, 0, 0, 0, 0}, /* ' ' */
    { 4, 4, 4, 4, 4, 0, 4}, /* '!' */
    {10,10,10, 0, 0, 0, 0}, /* '"' */
    {10,10,31,10,31,10,10}, /* '#' */
    { 4,15,20,14, 5,30, 4}, /* '$' */
    {25,25, 2, 4, 8,19,19}, /* '%' */
    {12,18,20, 8,21,18,13}, /* '&' */
    { 4, 4, 8, 0, 0, 0, 0}, /* '\'' */
    { 2, 4, 8, 8, 8, 4, 2}, /* '(' */
    { 8, 4, 2, 2, 2, 4, 8}, /* ')' */
    { 0, 4,21,14,21, 4, 0}, /* '*' */
    { 0, 4, 4,31, 4, 4, 0}, /* '+' */
    { 0, 0, 0, 0, 0, 4, 8}, /* ',' */
    { 0, 0, 0,31, 0, 0, 0}, /* '-' */
    { 0, 0, 0, 0, 0,12,12}, /* '.' */
    { 1, 2, 2, 4, 8, 8,16}, /* '/' */
    {14,17,19,21,25,17,14}, /* '0' */
    { 4,12, 4, 4, 4, 4,14}, /* '1' */
    {14,17, 1, 2, 4, 8,31}, /* '2' */
    {30, 1, 1,14, 1, 1,30}, /* '3' */
    { 2, 6,10,18,31, 2, 2}, /* '4' */
    {31,16,16,30, 1, 1,30}, /* '5' */
    {14,16,16,30,17,17,14}, /* '6' */
    {31, 1, 2, 4, 8, 8, 8}, /* '7' */
    {14,17,17,14,17,17,14}, /* '8' */
    {14,17,17,15, 1, 2,12}, /* '9' */
    { 0, 4, 4, 0, 4, 4, 0}, /* ':' */
    { 0, 4, 4, 0, 4, 4, 8}, /* ';' */
    { 2, 4, 8,16, 8, 4, 2}, /* '<' */
    { 0, 0,31, 0,31, 0, 0}, /* '=' */
    { 8, 4, 2, 1, 2, 4, 8}, /* '>' */
    {14,17, 1, 2, 4, 0, 4}, /* '?' */
    {14,17, 1,21,21,17,14}, /* '@' */
    {14,17,17,31,17,17,17}, /* 'A' */
    {30,17,17,30,17,17,30}, /* 'B' */
    {14,17,16,16,16,17,14}, /* 'C' */
    {30,17,17,17,17,17,30}, /* 'D' */
    {31,16,16,30,16,16,31}, /* 'E' */
    {31,16,16,30,16,16,16}, /* 'F' */
    {14,17,16,23,17,17,14}, /* 'G' */
    {17,17,17,31,17,17,17}, /* 'H' */
    {14, 4, 4, 4, 4, 4,14}, /* 'I' */
    { 7, 2, 2, 2, 2,18,12}, /* 'J' */
    {17,18,20,24,20,18,17}, /* 'K' */
    {16,16,16,16,16,16,31}, /* 'L' */
    {17,27,21,21,17,17,17}, /* 'M' */
    {17,25,21,19,17,17,17}, /* 'N' */
    {14,17,17,17,17,17,14}, /* 'O' */
    {30,17,17,30,16,16,16}, /* 'P' */
    {14,17,17,17,21,18,13}, /* 'Q' */
    {30,17,17,30,20,18,17}, /* 'R' */
    {15,16,16,14, 1, 1,30}, /* 'S' */
    {31, 4, 4, 4, 4, 4, 4}, /* 'T' */
    {17,17,17,17,17,17,14}, /* 'U' */
    {17,17,17,17,17,10, 4}, /* 'V' */
    {17,17,17,21,21,27,17}, /* 'W' */
    {17,17,10, 4,10,17,17}, /* 'X' */
    {17,17,10, 4, 4, 4, 4}, /* 'Y' */
    {31, 1, 2, 4, 8,16,31}, /* 'Z' */
};

static void push_history_line(const char *line)
{
   char ts[16];
   local_time_str(ts, sizeof(ts));
   snprintf(g_history[g_history_next], LINE_CHARS, "%s %s", ts, line);
   g_history_next = (g_history_next + 1) % HISTORY_MAX;
   if (g_history_count < HISTORY_MAX) {
      ++g_history_count;
   }
}

static void draw_text(unsigned x, unsigned y, const char *text, uint32_t color)
{
   for (unsigned i = 0; text[i] != '\0' && i < LINE_CHARS; ++i) {
      const unsigned c = (unsigned)toupper((unsigned char)text[i]);
      if (c < ' ' || c > 'Z') {
         x += 6;
         continue;
      }
      const uint8_t *glyph = g_font[c - ' '];
      for (unsigned row = 0; row < 7; ++row) {
         if (y + row >= 320) break;
         for (unsigned col = 0; col < 5; ++col) {
            if ((glyph[row] & (1u << (4 - col))) != 0 && x + col < 240) {
               g_pixels[(y + row) * 240 + (x + col)] = color;
            }
         }
      }
      x += 6;
   }
}

static void render_screen(void)
{
   const uint32_t bg = 0xFF080B10u;      /* near-black */
   const uint32_t header = 0xFFE8F4FFu;  /* bright white-blue */
   const uint32_t down_color = 0xFF7CFF9Au;
   const uint32_t up_color = 0xFFFFC070u;
   const uint32_t info = 0xFFB8D4F0u;
   for (unsigned i = 0; i < 240 * 320; ++i) {
      g_pixels[i] = bg;
   }

   char now[16];
   local_time_str(now, sizeof(now));
   char header_line[LINE_CHARS];
   snprintf(header_line, sizeof(header_line), "%s  DN=%u UP=%u",
            now, g_down_count, g_up_count);
   draw_text(6, 8, header_line, header);
   draw_text(6, 20, "T9 / KEYBOARD EVENTS (NEWEST FIRST)", info);

   for (unsigned i = 0; i < g_history_count && i < HISTORY_MAX; ++i) {
      const unsigned idx = (g_history_next + HISTORY_MAX - 1 - i) % HISTORY_MAX;
      const char *line = g_history[idx];
      const uint32_t color = (line[0] == 'D') ? down_color : up_color;
      draw_text(6, 38 + i * 12, line, color);
   }
   draw_text(6, 304, "HOST -> CORE LIBRETRO V1", info);
}

#define IPLOG(...)                                                             \
   do {                                                                       \
      if (g_log != NULL) {                                                    \
         g_log(RETRO_LOG_INFO, "[inputprobe] " __VA_ARGS__);                  \
      }                                                                       \
   } while (0)

static const char *key_name(unsigned keycode)
{
   if (keycode >= RETROK_0 && keycode <= RETROK_9) {
      static char buf[2] = {0};
      buf[0] = (char)('0' + (keycode - RETROK_0));
      return buf;
   }
   if (keycode >= RETROK_a && keycode <= RETROK_z) {
      static char buf[2] = {0};
      buf[0] = (char)('a' + (keycode - RETROK_a));
      return buf;
   }
   if (keycode >= RETROK_KP0 && keycode <= RETROK_KP9) {
      static char buf[8];
      snprintf(buf, sizeof(buf), "KP%u", keycode - RETROK_KP0);
      return buf;
   }
   switch (keycode) {
   case RETROK_UNKNOWN: return "UNKNOWN";
   case RETROK_BACKSPACE: return "BACKSPACE";
   case RETROK_TAB: return "TAB";
   case RETROK_RETURN: return "RETURN";
   case RETROK_ESCAPE: return "ESCAPE";
   case RETROK_SPACE: return "SPACE";
   case RETROK_MINUS: return "MINUS";
   case RETROK_EQUALS: return "EQUALS";
   case RETROK_ASTERISK: return "ASTERISK";
   case RETROK_HASH: return "HASH";
   case RETROK_UP: return "UP";
   case RETROK_DOWN: return "DOWN";
   case RETROK_LEFT: return "LEFT";
   case RETROK_RIGHT: return "RIGHT";
   case RETROK_F1: return "F1";
   case RETROK_F2: return "F2";
   default: return "KEY";
   }
}

static void log_key(bool down, unsigned keycode, uint32_t character,
                    uint16_t mod, const char *src)
{
   if (down) {
      ++g_down_count;
   } else {
      ++g_up_count;
   }
   if (character != 0) {
      ++g_char_count;
   }
   g_last_key = keycode;
   g_last_char = character;
   g_last_mod = mod;
   char char_buf[12] = "";
   char mod_buf[10] = "";
   if (character != 0) {
      snprintf(char_buf, sizeof(char_buf), " U+%04X", character);
   }
   if (mod != 0) {
      snprintf(mod_buf, sizeof(mod_buf), " M%04X", mod);
   }
   char line[LINE_CHARS];
   snprintf(line, sizeof(line), "%s %s(%u)%s%s %c",
            down ? "DN" : "UP", key_name(keycode), keycode,
            char_buf, mod_buf, src[0] == 'c' ? 'C' : 'P');
   push_history_line(line);
   char ts[16];
   local_time_str(ts, sizeof(ts));
   IPLOG("down=%d key=%s(%u) char=U+%04X mod=0x%04X src=%s time=%s",
         down ? 1 : 0, key_name(keycode), keycode,
         character, mod, src, ts);
}

static void RETRO_CALLCONV keyboard_cb(bool down, unsigned keycode,
                                      uint32_t character, uint16_t mod)
{
   if (!g_loaded || !g_mode_callback || keycode >= RETROK_LAST) {
      return;
   }
   g_key_down[keycode] = down;
   log_key(down, keycode, character, mod, "callback");
}

RETRO_API unsigned retro_api_version(void)
{
   return RETRO_API_VERSION;
}

RETRO_API void retro_set_environment(retro_environment_t cb)
{
   g_env = cb;
   struct retro_log_callback log_cb = {NULL};
   if (g_env(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log_cb)) {
      g_log = log_cb.log;
   }
   static const struct retro_variable vars[] = {
      {"input_probe_mode", "Input mode; callback|poll|joypad|all"},
      {"input_probe_frames", "Run frames (0=forever); 0|40|80"},
      {"input_probe_tick_log", "Log every frame; 0|1"},
      {NULL, NULL},
   };
   (void)g_env(RETRO_ENVIRONMENT_SET_VARIABLES, (void *)vars);

   enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
   if (!g_env(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt)) {
      IPLOG("ERROR SET_PIXEL_FORMAT(XRGB8888) failed");
   }

   struct retro_keyboard_callback kb = {keyboard_cb};
   if (!g_env(RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK, &kb)) {
      IPLOG("ERROR SET_KEYBOARD_CALLBACK failed");
   }
   IPLOG("set_environment");
}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { g_video = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t cb) { g_audio_sample = cb; }
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { g_audio_batch = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { g_input_poll = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { g_input_state = cb; }

RETRO_API void retro_init(void)
{
   g_init = true;
   g_frame = 0;
   g_loaded = false;
   g_shutdown_sent = false;
   memset(g_key_down, 0, sizeof(g_key_down));
   memset(g_pad_down, 0, sizeof(g_pad_down));
   g_pointer_down = false;
   g_down_count = 0;
   g_up_count = 0;
   g_char_count = 0;
   g_pad_count = 0;
   g_pointer_count = 0;
   g_last_key = 0;
   g_last_char = 0;
   g_last_mod = 0;
   g_history_next = 0;
   g_history_count = 0;
   memset(g_history, 0, sizeof(g_history));
   g_total_frames = 0;
   g_mode_callback = true;
   g_mode_poll = false;
   g_mode_joypad = false;
   g_tick_log = false;
   IPLOG("init");
}

static void read_options(void)
{
   struct retro_variable var = {"input_probe_mode", NULL};
   if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value != NULL) {
      if (strcmp(var.value, "poll") == 0) {
         g_mode_callback = false;
         g_mode_poll = true;
      } else if (strcmp(var.value, "joypad") == 0) {
         g_mode_callback = false;
         g_mode_joypad = true;
      } else if (strcmp(var.value, "all") == 0) {
         g_mode_callback = true;
         g_mode_poll = true;
         g_mode_joypad = true;
      }
   }
   var.key = "input_probe_frames";
   var.value = NULL;
   if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value != NULL) {
      g_total_frames = (unsigned)atoi(var.value);
   }
   var.key = "input_probe_tick_log";
   var.value = NULL;
   if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value != NULL) {
      g_tick_log = (strcmp(var.value, "1") == 0);
   }
}

RETRO_API bool retro_load_game(const struct retro_game_info *info)
{
   if (!g_init || info == NULL || info->path == NULL) {
      return false;
   }
   read_options();
   g_loaded = true;
   g_frame = 0;
   IPLOG("load_game mode=%s frames=%u",
         g_mode_callback ? "callback" : (g_mode_poll ? "poll" : "joypad"),
         g_total_frames);
   return true;
}

RETRO_API void retro_unload_game(void)
{
   IPLOG("summary down=%u up=%u chars=%u pad=%u ptr=%u",
         g_down_count, g_up_count, g_char_count, g_pad_count, g_pointer_count);
   g_loaded = false;
}

RETRO_API void retro_deinit(void)
{
   g_init = false;
   IPLOG("deinit");
}

RETRO_API void retro_get_system_info(struct retro_system_info *info)
{
   memset(info, 0, sizeof(*info));
   info->library_name = "Fonetro Input Probe";
   info->library_version = "1.0";
   info->need_fullpath = true;
   info->block_extract = true;
   info->valid_extensions = "probe";
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info *info)
{
   memset(info, 0, sizeof(*info));
   info->timing.fps = 60.0;
   info->timing.sample_rate = 44100.0;
   info->geometry.base_width = 240;
   info->geometry.base_height = 320;
   info->geometry.max_width = 240;
   info->geometry.max_height = 320;
   info->geometry.aspect_ratio = 0.0f;
}

RETRO_API void retro_set_controller_port_device(unsigned port, unsigned device)
{
   (void)port;
   (void)device;
}

RETRO_API void retro_reset(void)
{
   g_frame = 0;
   IPLOG("reset");
}

RETRO_API size_t retro_serialize_size(void) { return 32; }

RETRO_API bool retro_serialize(void *data, size_t size)
{
   if (size < 32) return false;
   uint32_t *out = (uint32_t *)data;
   out[0] = g_frame;
   out[1] = g_down_count;
   out[2] = g_up_count;
   out[3] = g_char_count;
   out[4] = g_pad_count;
   out[5] = g_pointer_count;
   out[6] = g_last_key;
   out[7] = g_last_char;
   return true;
}

RETRO_API bool retro_unserialize(const void *data, size_t size)
{
   if (size < 32) return false;
   const uint32_t *in = (const uint32_t *)data;
   g_frame = in[0];
   g_down_count = in[1];
   g_up_count = in[2];
   g_char_count = in[3];
   g_pad_count = in[4];
   g_pointer_count = in[5];
   g_last_key = in[6];
   g_last_char = in[7];
   return true;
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

static void poll_keyboard(void)
{
   if (g_input_state == NULL) return;
   for (unsigned k = 1; k < RETROK_LAST; ++k) {
      const bool down = g_input_state(0, RETRO_DEVICE_KEYBOARD, 0, k) != 0;
      if (down != g_key_down[k]) {
         g_key_down[k] = down;
         log_key(down, k, 0, 0, "poll");
      }
   }
}

static void poll_joypad(void)
{
   if (g_input_state == NULL) return;
   static const char *names[16] = {
       "B", "Y", "SELECT", "START", "UP", "DOWN", "LEFT", "RIGHT",
       "A", "X", "L", "R", "L2", "R2", "L3", "R3",
   };
   for (unsigned id = 0; id < 16; ++id) {
      const bool down = g_input_state(0, RETRO_DEVICE_JOYPAD, 0, id) != 0;
      if (down != g_pad_down[id]) {
         g_pad_down[id] = down;
         ++g_pad_count;
         char line[LINE_CHARS];
         snprintf(line, sizeof(line), "%s PAD %s(%u)", down ? "DN" : "UP",
                  names[id], id);
         push_history_line(line);
         IPLOG("down=%d pad=%s(%u) src=joypad", down ? 1 : 0, names[id], id);
      }
   }
}

static void poll_pointer(void)
{
   if (g_input_state == NULL) return;
   const bool down =
       g_input_state(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED) != 0;
   if (down != g_pointer_down) {
      g_pointer_down = down;
      ++g_pointer_count;
      const int16_t x = g_input_state(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_X);
      const int16_t y = g_input_state(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_Y);
      char line[LINE_CHARS];
      snprintf(line, sizeof(line), "%s PTR X=%d Y=%d", down ? "DN" : "UP", x, y);
      push_history_line(line);
      IPLOG("down=%d pointer x=%d y=%d src=pointer", down ? 1 : 0, x, y);
   }
}

RETRO_API void retro_run(void)
{
   if (!g_loaded) {
      return;
   }
   ++g_frame;
   if (g_input_poll != NULL) {
      g_input_poll();
   }
   if (g_mode_poll) {
      poll_keyboard();
   }
   if (g_mode_joypad) {
      poll_joypad();
   }
   poll_pointer();
   if (g_tick_log) {
      IPLOG("frame=%u tick", g_frame);
   }

   render_screen();
   if (g_video != NULL) {
      g_video(g_pixels, 240, 320, 240 * 4);
   }
   if (g_audio_batch != NULL) {
      (void)g_audio_batch(g_audio, 256);
   } else if (g_audio_sample != NULL) {
      for (unsigned i = 0; i < 256; ++i) {
         g_audio_sample(0, 0);
      }
   }

   if (!g_shutdown_sent && g_total_frames > 0 && g_frame >= g_total_frames) {
      g_shutdown_sent = true;
      g_env(RETRO_ENVIRONMENT_SHUTDOWN, NULL);
   }
}
