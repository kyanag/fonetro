#pragma once

#include "libretro.h"

#include <filesystem>
#include <string>
#include <utility>

namespace fonetro {

typedef void (*retro_init_t)(void);
typedef void (*retro_deinit_t)(void);
typedef unsigned (*retro_api_version_t)(void);
typedef void (*retro_get_system_info_t)(struct retro_system_info *);
typedef void (*retro_get_system_av_info_t)(struct retro_system_av_info *);
typedef void (*retro_set_environment_t)(retro_environment_t);
typedef void (*retro_set_video_refresh_t)(retro_video_refresh_t);
typedef void (*retro_set_audio_sample_t)(retro_audio_sample_t);
typedef void (*retro_set_audio_sample_batch_t)(retro_audio_sample_batch_t);
typedef void (*retro_set_input_poll_t)(retro_input_poll_t);
typedef void (*retro_set_input_state_t)(retro_input_state_t);
typedef bool (*retro_load_game_t)(const struct retro_game_info *);
typedef void (*retro_unload_game_t)(void);
typedef void (*retro_run_t)(void);
typedef void (*retro_reset_t)(void);
typedef size_t (*retro_serialize_size_t)(void);
typedef bool (*retro_serialize_t)(void *, size_t);
typedef bool (*retro_unserialize_t)(const void *, size_t);
typedef size_t (*retro_get_memory_size_t)(unsigned);
typedef void *(*retro_get_memory_data_t)(unsigned);
typedef void (*retro_set_controller_port_device_t)(unsigned, unsigned);

struct CoreSymbols {
   retro_api_version_t api_version = nullptr;
   retro_init_t init = nullptr;
   retro_deinit_t deinit = nullptr;
   retro_get_system_info_t get_system_info = nullptr;
   retro_get_system_av_info_t get_system_av_info = nullptr;
   retro_set_environment_t set_environment = nullptr;
   retro_set_video_refresh_t set_video_refresh = nullptr;
   retro_set_audio_sample_t set_audio_sample = nullptr;
   retro_set_audio_sample_batch_t set_audio_sample_batch = nullptr;
   retro_set_input_poll_t set_input_poll = nullptr;
   retro_set_input_state_t set_input_state = nullptr;
   retro_load_game_t load_game = nullptr;
   retro_unload_game_t unload_game = nullptr;
   retro_run_t run = nullptr;

   // Optional symbols, resolved independently.
   retro_reset_t reset = nullptr;
   retro_serialize_size_t serialize_size = nullptr;
   retro_serialize_t serialize = nullptr;
   retro_unserialize_t unserialize = nullptr;
   retro_get_memory_size_t get_memory_size = nullptr;
   retro_get_memory_data_t get_memory_data = nullptr;
   retro_set_controller_port_device_t set_controller_port_device = nullptr;
};

class CoreLoader {
public:
   CoreLoader() = default;
   explicit CoreLoader(std::filesystem::path library_path);
   ~CoreLoader();

   CoreLoader(const CoreLoader &) = delete;
   CoreLoader &operator=(const CoreLoader &) = delete;

   // Loads the library and resolves all required libretro symbols.
   // On failure, unloads the library and fills `error`.
   bool load(std::string &error);
   void unload();
   void set_library_path(std::filesystem::path path) { path_ = std::move(path); }

   const CoreSymbols &symbols() const { return symbols_; }
   const std::filesystem::path &path() const { return path_; }
   bool is_loaded() const { return handle_ != nullptr; }

private:
   template <typename T> bool resolve(const char *name, T &out, std::string &error);
   void *raw_symbol(const char *name) const;

   std::filesystem::path path_;
   void *handle_ = nullptr;
   CoreSymbols symbols_{};
};

} // namespace fonetro
