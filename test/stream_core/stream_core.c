/*
 * Quiet streaming core for T4.1 zero-per-frame-allocation regression.
 * XRGB8888 240x320 @ 60 Hz / 22050 Hz, in-memory content, v2 core option
 * "stream_audio" (batch|single) to exercise both libretro audio callback paths.
 * It performs the normal per-frame contract traffic (input_poll/input_state,
 * GET_VARIABLE_UPDATE, GET_FASTFORWARDING, video + audio) without logging or
 * allocating on the core side, so any heap allocation observed while it runs
 * belongs to the host's per-frame path.
 */
#include "libretro.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static retro_environment_t g_env = NULL;
static retro_video_refresh_t g_video = NULL;
static retro_audio_sample_t g_audio_sample = NULL;
static retro_audio_sample_batch_t g_audio_batch = NULL;
static retro_input_poll_t g_input_poll = NULL;
static retro_input_state_t g_input_state = NULL;
static retro_log_printf_t g_log = NULL;

static bool g_loaded = false;
static bool g_single_audio = false;
static unsigned g_frame = 0;
static uint32_t g_pixels[240 * 320];
static int16_t g_audio[368 * 2];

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
   static struct retro_core_option_v2_definition defs[] = {
      {
         .key = "stream_audio",
         .desc = "Audio path",
         .info = "libretro audio callback used by the streaming core",
         .values = {{"batch", "Batch"}, {"single", "Single sample"}},
         .default_value = "batch",
      },
      {0},
   };
   static struct retro_core_options_v2 options = {NULL, defs};
   if (!g_env(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2, &options)) {
      if (g_log != NULL) {
         g_log(RETRO_LOG_ERROR, "[stream] ERROR SET_CORE_OPTIONS_V2 rejected");
      }
   }
}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { g_video = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t cb) { g_audio_sample = cb; }
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { g_audio_batch = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { g_input_poll = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { g_input_state = cb; }

RETRO_API void retro_init(void)
{
   g_frame = 0;
   g_loaded = false;
}

RETRO_API void retro_deinit(void)
{
   g_loaded = false;
}

RETRO_API void retro_get_system_info(struct retro_system_info *info)
{
   memset(info, 0, sizeof(*info));
   info->library_name = "Stream Core";
   info->library_version = "1.0";
   info->valid_extensions = "stream";
   info->need_fullpath = false;
   info->block_extract = false;
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info *info)
{
   memset(info, 0, sizeof(*info));
   info->timing.fps = 60.0;
   info->timing.sample_rate = 22050.0;
   info->geometry.base_width = 240;
   info->geometry.base_height = 320;
   info->geometry.max_width = 240;
   info->geometry.max_height = 320;
   info->geometry.aspect_ratio = 3.0f / 4.0f;
}

RETRO_API bool retro_load_game(const struct retro_game_info *game)
{
   if (game == NULL || game->data == NULL || game->size == 0) {
      return false;
   }
   const enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
   if (!g_env(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, (void *)&fmt)) {
      return false;
   }
   struct retro_variable var = {"stream_audio", NULL};
   g_single_audio = false;
   if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value != NULL) {
      g_single_audio = strcmp(var.value, "single") == 0;
   }
   g_frame = 0;
   g_loaded = true;
   if (g_log != NULL) {
      g_log(RETRO_LOG_INFO, "[stream] load audio=%s", g_single_audio ? "single" : "batch");
   }
   return true;
}

RETRO_API void retro_unload_game(void)
{
   g_loaded = false;
}

RETRO_API void retro_reset(void)
{
   g_frame = 0;
}

RETRO_API void retro_run(void)
{
   if (!g_loaded) {
      return;
   }

   if (g_input_poll != NULL) {
      g_input_poll();
   }
   if (g_input_state != NULL) {
      (void)g_input_state(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A);
      (void)g_input_state(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START);
      (void)g_input_state(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_a);
      (void)g_input_state(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_X);
      (void)g_input_state(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED);
   }

   bool updated = false;
   (void)g_env(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated);
   bool ff = false;
   (void)g_env(RETRO_ENVIRONMENT_GET_FASTFORWARDING, &ff);

   ++g_frame;
   const uint32_t color = 0x00112233u ^ (g_frame * 257u);
   for (unsigned i = 0; i < 240u * 320u; ++i) {
      g_pixels[i] = color ^ i;
   }
   if (g_video != NULL) {
      g_video(g_pixels, 240, 320, 240u * 4u);
   }

   const unsigned samples = (g_frame % 2u == 0u) ? 368u : 367u;
   for (unsigned i = 0; i < samples; ++i) {
      const int16_t v = (int16_t)((g_frame * 13u + i) & 0x1FFFu);
      g_audio[i * 2] = v;
      g_audio[i * 2 + 1] = (int16_t)(-v);
   }
   if (g_single_audio) {
      if (g_audio_sample != NULL) {
         for (unsigned i = 0; i < samples; ++i) {
            g_audio_sample(g_audio[i * 2], g_audio[i * 2 + 1]);
         }
      }
   } else if (g_audio_batch != NULL) {
      (void)g_audio_batch(g_audio, samples);
   }
}

RETRO_API void retro_cheat_reset(void) {}
RETRO_API void retro_cheat_set(unsigned index, bool enabled, const char *code)
{
   (void)index;
   (void)enabled;
   (void)code;
}

RETRO_API bool retro_load_game_special(unsigned game_type,
                                       const struct retro_game_info *info,
                                       size_t num_info)
{
   (void)game_type;
   (void)info;
   (void)num_info;
   return false;
}

RETRO_API void retro_set_controller_port_device(unsigned port, unsigned device)
{
   (void)port;
   (void)device;
}

RETRO_API size_t retro_serialize_size(void) { return 0; }
RETRO_API bool retro_serialize(void *data, size_t size) { (void)data; (void)size; return false; }
RETRO_API bool retro_unserialize(const void *data, size_t size) { (void)data; (void)size; return false; }
RETRO_API void *retro_get_memory_data(unsigned id) { (void)id; return NULL; }
RETRO_API size_t retro_get_memory_size(unsigned id) { (void)id; return 0; }
