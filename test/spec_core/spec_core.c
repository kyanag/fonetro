/*
 * T3.3 "second core, zero host changes" verification core.
 *
 * This core is intentionally a different libretro v1 profile from dummy and
 * SharpME:
 * - need_fullpath=false / block_extract=false (host must supply content bytes)
 * - core options v2 (SET_CORE_OPTIONS_V2) with runtime GET_VARIABLE_UPDATE
 * - 0RGB1555 video, 176x220 @ 50 Hz, 44100 Hz audio
 * - audio_sample (single-sample callback) only, never audio_sample_batch
 * - SET_KEYBOARD_CALLBACK + RetroPad + RETRO_DEVICE_POINTER
 * - standard SAVE_RAM (32 bytes) + save states (16 bytes)
 * - runtime SET_SYSTEM_AV_INFO (220x176 @ 60 Hz), dupe frames, SHUTDOWN
 *
 * It only implements the public contract documented in docs/architecture.md
 * and must run on Fonetro with no host source changes.
 */
#include "libretro.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPEC_SRAM_SIZE 32
#define SPEC_STATE_SIZE 16
#define SPEC_STATE_MAGIC 0x53504543u /* "SPEC" */

static retro_environment_t g_env = NULL;
static retro_video_refresh_t g_video = NULL;
static retro_audio_sample_t g_audio_sample = NULL;
static retro_audio_sample_batch_t g_audio_batch = NULL;
static retro_input_poll_t g_input_poll = NULL;
static retro_input_state_t g_input_state = NULL;
static retro_log_printf_t g_log = NULL;

static bool g_init = false;
static bool g_loaded = false;
static bool g_can_dupe = false;
static bool g_shutdown_sent = false;
static unsigned g_frame = 0;

static int g_palette_color = 0;
static int g_speed = 1;
static bool g_seen_system_av = false;

static int g_last_pad_a = -1;
static int g_last_pointer_down = -1;
static int g_last_fast_forward = -1;

static uint8_t g_sram[SPEC_SRAM_SIZE];
static uint16_t g_pixels[320 * 240];
static char g_save_dir[1024];

#define SLOG(...)                                                                  \
   do {                                                                            \
      if (g_log != NULL) {                                                         \
         g_log(RETRO_LOG_INFO, "[spec] " __VA_ARGS__);                             \
      }                                                                            \
   } while (0)

#define SERR(...)                                                                  \
   do {                                                                            \
      if (g_log != NULL) {                                                         \
         g_log(RETRO_LOG_ERROR, "[spec] ERROR " __VA_ARGS__);                      \
      }                                                                            \
   } while (0)

static void RETRO_CALLCONV spec_keyboard_cb(bool down, unsigned keycode,
                                            uint32_t character, uint16_t mod)
{
   SLOG("kb down=%d key=%u ch=%u mod=0x%04X frame=%u",
        down ? 1 : 0, keycode, (unsigned)character, (unsigned)mod, g_frame);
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

   unsigned options_version = 0;
   if (!g_env(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &options_version) ||
       options_version < 2) {
      SERR("core options v2 unavailable (version=%u)", options_version);
   } else {
      SLOG("options_version=%u", options_version);
   }

   static struct retro_core_option_v2_definition defs[] = {
      {
         .key = "spec_palette",
         .desc = "Palette",
         .info = "Mono or color frame encoding",
         .values = {{"mono", "Mono"}, {"color", "Color"}},
         .default_value = "mono",
      },
      {
         .key = "spec_speed",
         .desc = "Speed",
         .info = "Guest speed multiplier",
         .values = {{"1", "1x"}, {"2", "2x"}},
         .default_value = "1",
      },
      {0},
   };
   static struct retro_core_options_v2 options = {NULL, defs};
   if (!g_env(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2, &options)) {
      SERR("SET_CORE_OPTIONS_V2 rejected");
   }

   struct retro_keyboard_callback kb = {spec_keyboard_cb};
   if (!g_env(RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK, &kb)) {
      SERR("SET_KEYBOARD_CALLBACK rejected");
   }

   uint64_t caps = 0;
   if (g_env(RETRO_ENVIRONMENT_GET_INPUT_DEVICE_CAPABILITIES, &caps)) {
      const uint64_t need = (UINT64_C(1) << RETRO_DEVICE_JOYPAD) |
                            (UINT64_C(1) << RETRO_DEVICE_KEYBOARD) |
                            (UINT64_C(1) << RETRO_DEVICE_POINTER);
      SLOG("caps=0x%llX joypad_keyboard_pointer=%d",
           (unsigned long long)caps, (caps & need) == need ? 1 : 0);
   } else {
      SERR("GET_INPUT_DEVICE_CAPABILITIES failed");
   }

   g_env(RETRO_ENVIRONMENT_GET_CAN_DUPE, &g_can_dupe);

   static const struct retro_input_descriptor input_desc[] = {
      {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "Primary"},
      {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Secondary"},
      {0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_X, "Pointer X"},
      {0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_Y, "Pointer Y"},
      {0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED, "Touch"},
      {0, 0, 0, 0, NULL},
   };
   g_env(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void *)input_desc);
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
   g_shutdown_sent = false;
   g_seen_system_av = false;
   SLOG("init");
}

RETRO_API void retro_deinit(void)
{
   SLOG("deinit");
   g_loaded = false;
   g_init = false;
}

RETRO_API void retro_get_system_info(struct retro_system_info *info)
{
   memset(info, 0, sizeof(*info));
   info->library_name = "Spec Core";
   info->library_version = "1.0";
   info->valid_extensions = "spec";
   info->need_fullpath = false;
   info->block_extract = false;
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info *info)
{
   memset(info, 0, sizeof(*info));
   info->timing.fps = 50.0;
   info->timing.sample_rate = 44100.0;
   info->geometry.base_width = 176;
   info->geometry.base_height = 220;
   info->geometry.max_width = 352;
   info->geometry.max_height = 440;
   info->geometry.aspect_ratio = 176.0f / 220.0f;
   SLOG("get_system_av_info loaded=%d", g_loaded ? 1 : 0);
}

static void read_options(const char *why)
{
   struct retro_variable var = {"spec_palette", NULL};
   if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value != NULL) {
      g_palette_color = strcmp(var.value, "color") == 0 ? 1 : 0;
   }
   var.key = "spec_speed";
   var.value = NULL;
   if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value != NULL) {
      g_speed = atoi(var.value) >= 2 ? 2 : 1;
   }
   SLOG("option[%s] palette=%s speed=%d", why,
        g_palette_color ? "color" : "mono", g_speed);
}

RETRO_API bool retro_load_game(const struct retro_game_info *game)
{
   if (!g_init) {
      SERR("load_game called before init");
      return false;
   }
   if (game == NULL || game->data == NULL || game->size == 0 ||
       game->path == NULL || game->path[0] == '\0') {
      SERR("load_game expected in-memory content with data/size/path");
      return false;
   }

   const enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_0RGB1555;
   if (!g_env(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, (void *)&fmt)) {
      SERR("SET_PIXEL_FORMAT(0RGB1555) rejected");
      return false;
   }

   const char *save_dir = NULL;
   if (!g_env(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &save_dir) || save_dir == NULL) {
      SERR("GET_SAVE_DIRECTORY failed");
      return false;
   }
   snprintf(g_save_dir, sizeof(g_save_dir), "%s", save_dir);

   char marker_path[1200];
   snprintf(marker_path, sizeof(marker_path), "%s/spec_core.marker", save_dir);
   FILE *f = fopen(marker_path, "wb");
   bool marker_ok = false;
   if (f != NULL) {
      fputs("spec core save sandbox", f);
      fclose(f);
      marker_ok = true;
   }

   memset(g_sram, 0, sizeof(g_sram));
   g_frame = 0;
   g_shutdown_sent = false;
   g_seen_system_av = false;
   g_last_pad_a = -1;
   g_last_pointer_down = -1;
   g_last_fast_forward = -1;

   read_options("load");
   g_loaded = true;
   SLOG("load size=%zu path=1 marker=%d can_dupe=%d",
        game->size, marker_ok ? 1 : 0, g_can_dupe ? 1 : 0);
   return true;
}

RETRO_API void retro_unload_game(void)
{
   SLOG("unload frame=%u", g_frame);
   g_loaded = false;
}

RETRO_API void retro_reset(void)
{
   g_frame = 0;
   g_shutdown_sent = false;
   SLOG("reset");
}

RETRO_API void retro_run(void)
{
   if (!g_loaded) {
      SERR("run called without loaded game");
      return;
   }

   if (g_frame == 0) {
      SLOG("sram_seed=%u", (unsigned)g_sram[0]);
   }

   if (g_input_poll != NULL) {
      g_input_poll();
   }

   const int pad_a = g_input_state != NULL
                         ? (g_input_state(0, RETRO_DEVICE_JOYPAD, 0,
                                          RETRO_DEVICE_ID_JOYPAD_A) != 0)
                         : 0;
   if (g_input_state != NULL) {
      (void)g_input_state(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B);
      (void)g_input_state(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_a);
   }
   if (pad_a != g_last_pad_a) {
      SLOG("pad A=%d frame=%u", pad_a, g_frame + 1);
      g_last_pad_a = pad_a;
   }

   const int ptr_down = g_input_state != NULL
                            ? (g_input_state(0, RETRO_DEVICE_POINTER, 0,
                                             RETRO_DEVICE_ID_POINTER_PRESSED) != 0)
                            : 0;
   const int ptr_x = g_input_state != NULL
                         ? g_input_state(0, RETRO_DEVICE_POINTER, 0,
                                         RETRO_DEVICE_ID_POINTER_X)
                         : 0;
   const int ptr_y = g_input_state != NULL
                         ? g_input_state(0, RETRO_DEVICE_POINTER, 0,
                                         RETRO_DEVICE_ID_POINTER_Y)
                         : 0;
   if (ptr_down != g_last_pointer_down) {
      SLOG("ptr down=%d x=%d y=%d frame=%u", ptr_down, ptr_x, ptr_y, g_frame + 1);
      g_last_pointer_down = ptr_down;
   }

   bool updated = false;
   if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
      read_options("update");
   }

   bool ff = false;
   if (g_env(RETRO_ENVIRONMENT_GET_FASTFORWARDING, &ff)) {
      const int ff_i = ff ? 1 : 0;
      if (ff_i != g_last_fast_forward) {
         SLOG("ff=%d frame=%u", ff_i, g_frame + 1);
         g_last_fast_forward = ff_i;
      }
   }

   ++g_frame;

   /* Standard SAVE_RAM: host persists these bytes as <content>.srm. */
   g_sram[0] = (uint8_t)(g_frame & 0xFF);
   g_sram[1] = (uint8_t)((g_frame >> 8) & 0xFF);
   g_sram[2] = (uint8_t)(g_palette_color ? 0xC0 : 0x80);
   g_sram[3] = 0x5A;

   unsigned width = 176;
   unsigned height = 220;
   unsigned fps = 50;
   unsigned sample_rate = 44100;

   /* Runtime AV change via SET_SYSTEM_AV_INFO on frame 5. */
   if (g_frame == 5) {
      struct retro_system_av_info av;
      memset(&av, 0, sizeof(av));
      av.timing.fps = 60.0;
      av.timing.sample_rate = 44100.0;
      av.geometry.base_width = 220;
      av.geometry.base_height = 176;
      av.geometry.max_width = 440;
      av.geometry.max_height = 352;
      av.geometry.aspect_ratio = 220.0f / 176.0f;
      if (!g_env(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &av)) {
         SERR("SET_SYSTEM_AV_INFO rejected");
      } else {
         g_seen_system_av = true;
         SLOG("av=220x176 fps=60 sample_rate=44100");
      }
   }
   if (g_seen_system_av) {
      width = 220;
      height = 176;
      fps = 60;
   }

   const bool dupe = g_can_dupe && (g_frame % 6 == 0);
   if (g_video != NULL) {
      if (dupe) {
         g_video(NULL, width, height, (size_t)width * 2);
      } else {
         const uint16_t base = g_palette_color ? 0x7C00u : 0x4200u;
         const uint16_t seed = (uint16_t)(base ^ (g_frame * 257u) ^ (g_speed << 12));
         for (unsigned y = 0; y < height; ++y) {
            for (unsigned x = 0; x < width; ++x) {
               g_pixels[y * width + x] = (uint16_t)(seed ^ (x * 3u + y * 5u));
            }
         }
         g_video(g_pixels, width, height, (size_t)width * 2);
      }
   }

   /* Single-sample audio path only: audio_sample_batch stays unused. */
   const unsigned samples = sample_rate / fps;
   if (g_frame == 1) {
      SLOG("audio samples_per_frame=%u", samples);
   }
   if (g_audio_sample != NULL) {
      for (unsigned i = 0; i < samples; ++i) {
         const int16_t v = (int16_t)((int)(g_frame * 37u + i * 3u) & 0x3FFF);
         g_audio_sample(v, (int16_t)(-v));
      }
   } else {
      SERR("audio_sample callback missing");
   }

   if (g_frame == 10 && !g_shutdown_sent) {
      static const struct retro_message msg = {"Spec core finished", 3};
      g_env(RETRO_ENVIRONMENT_SET_MESSAGE, (void *)&msg);
      g_env(RETRO_ENVIRONMENT_SHUTDOWN, NULL);
      g_shutdown_sent = true;
      SLOG("shutdown");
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
   return g_loaded ? SPEC_STATE_SIZE : 0;
}

RETRO_API bool retro_serialize(void *data, size_t size)
{
   if (!g_loaded || data == NULL || size < SPEC_STATE_SIZE) {
      return false;
   }
   uint8_t *out = (uint8_t *)data;
   out[0] = (uint8_t)(SPEC_STATE_MAGIC & 0xFF);
   out[1] = (uint8_t)((SPEC_STATE_MAGIC >> 8) & 0xFF);
   out[2] = (uint8_t)((SPEC_STATE_MAGIC >> 16) & 0xFF);
   out[3] = (uint8_t)((SPEC_STATE_MAGIC >> 24) & 0xFF);
   out[4] = (uint8_t)(g_frame & 0xFF);
   out[5] = (uint8_t)((g_frame >> 8) & 0xFF);
   out[6] = (uint8_t)(g_palette_color ? 1 : 0);
   out[7] = 0x5A;
   memcpy(out + 8, g_sram, 8);
   SLOG("serialize frame=%u", g_frame);
   return true;
}

RETRO_API bool retro_unserialize(const void *data, size_t size)
{
   if (!g_loaded || data == NULL || size != SPEC_STATE_SIZE) {
      return false;
   }
   const uint8_t *in = (const uint8_t *)data;
   const uint32_t magic = (uint32_t)in[0] | ((uint32_t)in[1] << 8) |
                          ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 24);
   if (magic != SPEC_STATE_MAGIC) {
      return false;
   }
   g_frame = (unsigned)in[4] | ((unsigned)in[5] << 8);
   g_palette_color = in[6] != 0 ? 1 : 0;
   memcpy(g_sram, in + 8, 8);
   SLOG("unserialize frame=%u", g_frame);
   return true;
}

RETRO_API void *retro_get_memory_data(unsigned id)
{
   return id == RETRO_MEMORY_SAVE_RAM ? g_sram : NULL;
}

RETRO_API size_t retro_get_memory_size(unsigned id)
{
   return id == RETRO_MEMORY_SAVE_RAM ? SPEC_SRAM_SIZE : 0;
}
