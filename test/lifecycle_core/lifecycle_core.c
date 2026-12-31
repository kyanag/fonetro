/*
 * T2.4 background lifecycle test core.
 *
 * A long-running core with both save models of docs/architecture.md §4.6:
 * - standard in-memory SAVE_RAM (64 bytes; frame counter + "LF" magic)
 * - core-managed save file (written and closed by the core itself into the
 *   directory returned by GET_SAVE_DIRECTORY, like SharpME's RMS files)
 * It renders 240x320 XRGB8888 @ 60 fps, emits 44100 Hz stereo audio through
 * audio_sample_batch and never requests SHUTDOWN, so the host can background
 * it, verify saves are on disk and check that resuming does not catch up.
 */
#include "libretro.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LC_SRAM_SIZE 64
#define LC_AUDIO_FRAMES 735 /* 44100 / 60 */

static retro_environment_t g_env = NULL;
static retro_video_refresh_t g_video = NULL;
static retro_audio_sample_batch_t g_audio_batch = NULL;
static retro_input_poll_t g_input_poll = NULL;
static retro_input_state_t g_input_state = NULL;
static retro_log_printf_t g_log = NULL;

static bool g_init = false;
static bool g_loaded = false;
static unsigned g_frame = 0;
static char g_save_dir[1024];

static uint8_t g_sram[LC_SRAM_SIZE];
static uint32_t g_pixels[240 * 320];
static int16_t g_audio[LC_AUDIO_FRAMES * 2];

#define LLOG(...)                                                                  \
   do {                                                                            \
      if (g_log != NULL) {                                                         \
         g_log(RETRO_LOG_INFO, "[lifecycle] " __VA_ARGS__);                        \
      }                                                                            \
   } while (0)

#define LERR(...)                                                                  \
   do {                                                                            \
      if (g_log != NULL) {                                                         \
         g_log(RETRO_LOG_ERROR, "[lifecycle] ERROR " __VA_ARGS__);                 \
      }                                                                            \
   } while (0)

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
}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { g_video = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t cb) { (void)cb; }
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { g_audio_batch = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { g_input_poll = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { g_input_state = cb; }

RETRO_API void retro_init(void)
{
   g_init = true;
   g_frame = 0;
   LLOG("init");
}

RETRO_API void retro_deinit(void)
{
   g_init = false;
   g_loaded = false;
   LLOG("deinit");
}

RETRO_API void retro_get_system_info(struct retro_system_info *info)
{
   memset(info, 0, sizeof(*info));
   info->library_name = "Lifecycle Test Core";
   info->library_version = "1.0";
   info->valid_extensions = "life";
   info->need_fullpath = true;
   info->block_extract = true;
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
   info->geometry.aspect_ratio = 3.0f / 4.0f;
}

/* Core-managed save: the core writes and closes the file itself (fopen/fclose)
 * into the host-provided save directory, mirroring SharpME's RMS writes. */
static void write_core_save(void)
{
   if (g_save_dir[0] == '\0') {
      return;
   }
   char path[1200];
   snprintf(path, sizeof(path), "%s/core_save.bin", g_save_dir);
   FILE *f = fopen(path, "wb");
   if (f == NULL) {
      return;
   }
   uint8_t buf[8];
   buf[0] = (uint8_t)(g_frame & 0xFF);
   buf[1] = (uint8_t)((g_frame >> 8) & 0xFF);
   buf[2] = 'L';
   buf[3] = 'F';
   buf[4] = buf[5] = buf[6] = buf[7] = 0;
   fwrite(buf, 1, sizeof(buf), f);
   fclose(f);
}

RETRO_API bool retro_load_game(const struct retro_game_info *game)
{
   if (!g_init) {
      LERR("load_game called before init");
      return false;
   }
   if (game == NULL || game->path == NULL || game->path[0] == '\0') {
      LERR("load_game missing real path");
      return false;
   }
   const enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
   if (!g_env(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, (void *)&fmt)) {
      LERR("SET_PIXEL_FORMAT(XRGB8888) rejected");
      return false;
   }
   const char *save_dir = NULL;
   if (!g_env(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &save_dir) || save_dir == NULL) {
      LERR("GET_SAVE_DIRECTORY failed");
      return false;
   }
   snprintf(g_save_dir, sizeof(g_save_dir), "%s", save_dir);
   memset(g_sram, 0, sizeof(g_sram));
   g_frame = 0;
   write_core_save();
   g_loaded = true;
   LLOG("load");
   return true;
}

RETRO_API void retro_unload_game(void)
{
   LLOG("unload frame=%u", g_frame);
   g_loaded = false;
}

RETRO_API void retro_reset(void)
{
   g_frame = 0;
   memset(g_sram, 0, sizeof(g_sram));
}

RETRO_API void retro_run(void)
{
   if (!g_loaded) {
      LERR("run called without loaded game");
      return;
   }
   if (g_input_poll != NULL) {
      g_input_poll();
   }
   ++g_frame;

   /* Standard SAVE_RAM: frame counter + magic, host writes <content>.srm. */
   g_sram[0] = (uint8_t)(g_frame & 0xFF);
   g_sram[1] = (uint8_t)((g_frame >> 8) & 0xFF);
   g_sram[2] = 'L';
   g_sram[3] = 'F';
   write_core_save();

   const uint32_t color = 0x00102030u ^ (g_frame * 257u);
   for (unsigned y = 0; y < 320; ++y) {
      for (unsigned x = 0; x < 240; ++x) {
         g_pixels[y * 240 + x] = color ^ (x + y);
      }
   }
   if (g_video != NULL) {
      g_video(g_pixels, 240, 320, 240 * sizeof(uint32_t));
   }

   for (unsigned i = 0; i < LC_AUDIO_FRAMES; ++i) {
      const int16_t v = (int16_t)((g_frame * 31u + i) & 0x0FFF);
      g_audio[i * 2] = v;
      g_audio[i * 2 + 1] = (int16_t)-v;
   }
   if (g_audio_batch != NULL) {
      g_audio_batch(g_audio, LC_AUDIO_FRAMES);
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

RETRO_API size_t retro_serialize_size(void)
{
   return 0; /* no save states: only SAVE_RAM + core-managed file matter here */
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

RETRO_API void *retro_get_memory_data(unsigned id)
{
   return id == RETRO_MEMORY_SAVE_RAM ? g_sram : NULL;
}

RETRO_API size_t retro_get_memory_size(unsigned id)
{
   return id == RETRO_MEMORY_SAVE_RAM ? LC_SRAM_SIZE : 0;
}
