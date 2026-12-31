/*
 * Minimal libretro API v1 core for Fonetro protocol regression.
 *
 * It exercises the host contract from docs/architecture.md §3.2 and §4:
 * - registers legacy core options inside retro_set_environment
 * - insists on XRGB8888 and a real content path
 * - refuses to report AV info before retro_load_game succeeds
 * - calls input_poll/input_state and video/audio callbacks from retro_run
 * - observes GET_VARIABLE_UPDATE, SET_GEOMETRY, GET_CAN_DUPE, SAVE_RAM
 * - asks for SHUTDOWN after a fixed number of frames
 */
#include "libretro.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
static unsigned long long dummy_thread_id(void)
{
   return (unsigned long long)GetCurrentThreadId();
}
#else
#include <sys/syscall.h>
#include <unistd.h>
static unsigned long long dummy_thread_id(void)
{
   return (unsigned long long)syscall(SYS_gettid);
}
#endif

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
static bool g_can_dupe = false;
static bool g_shutdown_sent = false;
static char g_mode[32] = "normal";

static uint8_t g_pixels[320 * 240 * 4];
static int16_t g_audio[1024 * 2];
static uint8_t g_sram[64];
static uint8_t g_state[32];

#define DLOG(...)                                                                  \
   do {                                                                           \
      if (g_log != NULL) {                                                        \
         g_log(RETRO_LOG_INFO, "[dummy] " __VA_ARGS__);                           \
      }                                                                           \
   } while (0)

#define DERR(...)                                                                  \
   do {                                                                           \
      if (g_log != NULL) {                                                        \
         g_log(RETRO_LOG_ERROR, "[dummy] ERROR " __VA_ARGS__);                    \
      }                                                                           \
   } while (0)

#define DLOG_THREAD() DLOG("thread=%llu", dummy_thread_id())

RETRO_API unsigned retro_api_version(void)
{
   DLOG("api_version=%u", (unsigned)RETRO_API_VERSION);
   return RETRO_API_VERSION;
}

static void RETRO_CALLCONV keyboard_cb(bool down, unsigned keycode,
                                      uint32_t character, uint16_t mod);

RETRO_API void retro_set_environment(retro_environment_t cb)
{
   g_env = cb;

   struct retro_log_callback log_cb = {NULL};
   if (g_env(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log_cb)) {
      g_log = log_cb.log;
   }
   DLOG_THREAD();
   DLOG("set_environment");

   unsigned options_version = 0;
   if (g_env(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &options_version) &&
       options_version >= 2) {
      DLOG("options_version=%u", options_version);
   }

   static const struct retro_variable options[] = {
      {"dummy_mode", "Mode; normal|fast"},
      {NULL, NULL},
   };
   if (!g_env(RETRO_ENVIRONMENT_SET_VARIABLES, (void *)options)) {
      DERR("SET_VARIABLES failed");
   }
   g_env(RETRO_ENVIRONMENT_GET_CAN_DUPE, &g_can_dupe);

   struct retro_keyboard_callback kb = {keyboard_cb};
   if (g_env(RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK, &kb)) {
      DLOG("keyboard_callback");
   }
}

static void RETRO_CALLCONV keyboard_cb(bool down, unsigned keycode,
                                      uint32_t character, uint16_t mod)
{
   (void)character;
   (void)mod;
   DLOG("key=%u down=%d frame=%u", keycode, down ? 1 : 0, g_frame);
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
   DLOG_THREAD();
   DLOG("init");
}

RETRO_API void retro_deinit(void)
{
   DLOG_THREAD();
   DLOG("deinit");
   g_loaded = false;
   g_init = false;
}

RETRO_API void retro_get_system_info(struct retro_system_info *info)
{
   memset(info, 0, sizeof(*info));
   info->library_name = "Dummy Libretro Core";
   info->library_version = "1.0";
   info->valid_extensions = "dummy";
   info->need_fullpath = true;
   info->block_extract = true;
   DLOG("get_system_info need_fullpath=1 block_extract=1");
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info *info)
{
   if (!g_loaded) {
      DERR("get_system_av_info called before successful load_game");
   }
   memset(info, 0, sizeof(*info));
   info->timing.fps = 60.0;
   info->timing.sample_rate = 22050.0;
   info->geometry.base_width = 240;
   info->geometry.base_height = 320;
   info->geometry.max_width = 480;
   info->geometry.max_height = 640;
   info->geometry.aspect_ratio = 3.0f / 4.0f;
   DLOG_THREAD();
   DLOG("get_system_av_info loaded=%d fps=60 sample_rate=22050", g_loaded ? 1 : 0);
}

RETRO_API bool retro_load_game(const struct retro_game_info *game)
{
   if (!g_init) {
      DERR("load_game called before init");
      return false;
   }
   if (game == NULL || game->path == NULL || game->path[0] == '\0') {
      DERR("load_game missing real path");
      return false;
   }

   const enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
   if (!g_env(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, (void *)&fmt)) {
      DERR("SET_PIXEL_FORMAT(XRGB8888) rejected");
      return false;
   }

   const char *save_dir = NULL;
   if (!g_env(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &save_dir) || save_dir == NULL) {
      DERR("GET_SAVE_DIRECTORY failed");
      return false;
   }

   static const struct retro_input_descriptor desc[] = {
      {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "Fire"},
      {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "5"},
      {0, 0, 0, 0, NULL},
   };
   g_env(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void *)desc);

   struct retro_variable var = {"dummy_mode", NULL};
   if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value != NULL) {
      snprintf(g_mode, sizeof(g_mode), "%s", var.value);
   }
   DLOG_THREAD();
   DLOG("load_game mode=%s", g_mode);

   g_loaded = true;
   return true;
}

RETRO_API void retro_unload_game(void)
{
   DLOG_THREAD();
   DLOG("unload_game frame=%u", g_frame);
   g_loaded = false;
}

RETRO_API void retro_run(void)
{
   if (!g_loaded) {
      DERR("run called without loaded game");
      return;
   }

   if (g_input_poll != NULL) {
      g_input_poll();
   }
   if (g_input_state != NULL) {
      (void)g_input_state(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A);
   }

   bool variable_updated = false;
   if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &variable_updated) && variable_updated) {
      struct retro_variable var = {"dummy_mode", NULL};
      if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value != NULL) {
         snprintf(g_mode, sizeof(g_mode), "%s", var.value);
         DLOG("option dummy_mode=%s", g_mode);
      }
   }

   ++g_frame;
   g_sram[63] = (uint8_t)g_frame;
   if (g_frame == 1 || g_frame == 30) {
      DLOG_THREAD();
   }
   DLOG("frame=%u mode=%s poll=%d", g_frame, g_mode, g_input_poll != NULL ? 1 : 0);

   if (g_frame == 10) {
      struct retro_game_geometry geo = {
         320, 240, 640, 480, 4.0f / 3.0f,
      };
      if (!g_env(RETRO_ENVIRONMENT_SET_GEOMETRY, &geo)) {
         DERR("SET_GEOMETRY failed");
      } else {
         DLOG("set_geometry 320x240");
      }
   }

   // Periodically duplicate the last frame, only after confirming GET_CAN_DUPE.
   const bool dupe = g_can_dupe && (g_frame % 10 == 0);
   if (g_video != NULL) {
      if (!dupe) {
         const uint32_t color = (uint32_t)(0x00FF0000u ^ (g_frame * 257u));
         for (unsigned y = 0; y < 240; ++y) {
            for (unsigned x = 0; x < 240; ++x) {
               ((uint32_t *)g_pixels)[y * 240 + x] = color ^ (x + y);
            }
         }
         g_video(g_pixels, 240, 320, 240 * 4);
      } else {
         g_video(NULL, 240, 320, 240 * 4);
      }
   }

   const unsigned samples = (g_frame % 2 == 0) ? 368 : 367;
   for (unsigned i = 0; i < samples; ++i) {
      const int16_t value = (int16_t)((g_frame * 100 + i) & 0x1FFF);
      g_audio[i * 2] = value;
      g_audio[i * 2 + 1] = value;
   }
   if (g_audio_batch != NULL) {
      (void)g_audio_batch(g_audio, samples);
   } else if (g_audio_sample != NULL) {
      for (unsigned i = 0; i < samples; ++i) {
         g_audio_sample(g_audio[i * 2], g_audio[i * 2 + 1]);
      }
   }

   if (g_frame == 30 && !g_shutdown_sent) {
      static const struct retro_message msg = {"Dummy shutdown", 3};
      g_env(RETRO_ENVIRONMENT_SET_MESSAGE, (void *)&msg);
      DLOG("shutdown");
      g_env(RETRO_ENVIRONMENT_SHUTDOWN, NULL);
      g_shutdown_sent = true;
   }
}

RETRO_API void retro_reset(void)
{
   DLOG("reset");
   g_frame = 0;
}

RETRO_API size_t retro_serialize_size(void) { return sizeof(g_state); }

RETRO_API bool retro_serialize(void *data, size_t size)
{
   if (size < sizeof(g_state)) {
      return false;
   }
   memset(g_state, (int)(g_frame & 0xFF), sizeof(g_state));
   memcpy(data, g_state, sizeof(g_state));
   return true;
}

RETRO_API bool retro_unserialize(const void *data, size_t size)
{
   if (size < sizeof(g_state)) {
      return false;
   }
   memcpy(g_state, data, sizeof(g_state));
   return true;
}

RETRO_API void *retro_get_memory_data(unsigned id)
{
   if (id == RETRO_MEMORY_SAVE_RAM) {
      return g_sram;
   }
   return NULL;
}

RETRO_API size_t retro_get_memory_size(unsigned id)
{
   if (id == RETRO_MEMORY_SAVE_RAM) {
      return sizeof(g_sram);
   }
   return 0;
}

RETRO_API void retro_set_controller_port_device(unsigned port, unsigned device)
{
   if (port == 0 && device == RETRO_DEVICE_JOYPAD) {
      DLOG("controller_port_0=joypad");
   }
}
