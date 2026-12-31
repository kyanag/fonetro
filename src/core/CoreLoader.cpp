#include "CoreLoader.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fonetro {

CoreLoader::CoreLoader(std::filesystem::path library_path)
   : path_(std::move(library_path))
{
}

CoreLoader::~CoreLoader()
{
   unload();
}

void *CoreLoader::raw_symbol(const char *name) const
{
   if (handle_ == nullptr) {
      return nullptr;
   }
#ifdef _WIN32
   return reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(handle_), name));
#else
   return dlsym(handle_, name);
#endif
}

template <typename T>
bool CoreLoader::resolve(const char *name, T &out, std::string &error)
{
   void *symbol = raw_symbol(name);
   if (symbol == nullptr) {
      error = "missing required libretro symbol: ";
      error += name;
      return false;
   }
   out = reinterpret_cast<T>(symbol);
   return true;
}

bool CoreLoader::load(std::string &error)
{
   error.clear();
   unload();

#ifdef _WIN32
   handle_ = static_cast<void *>(LoadLibraryW(path_.wstring().c_str()));
   if (handle_ == nullptr) {
      error = "LoadLibraryW failed for '" + path_.string() + "' (Win32 error " +
              std::to_string(GetLastError()) + ")";
      return false;
   }
#else
   handle_ = dlopen(path_.string().c_str(), RTLD_NOW | RTLD_LOCAL);
   if (handle_ == nullptr) {
      const char *dlerr = dlerror();
      error = "dlopen failed for '" + path_.string() + "': " + (dlerr != nullptr ? dlerr : "unknown error");
      return false;
   }
#endif

#define LR_REQUIRED(field, name)                                                   \
   do {                                                                            \
      if (!resolve(name, symbols_.field, error)) {                                 \
         unload();                                                                 \
         return false;                                                             \
      }                                                                            \
   } while (false)

#define LR_OPTIONAL(field, name)                                                   \
   do {                                                                            \
      void *sym = raw_symbol(name);                                                \
      if (sym != nullptr) {                                                        \
         symbols_.field = reinterpret_cast<decltype(symbols_.field)>(sym);         \
      }                                                                            \
   } while (false)

   // Required libretro API v1 entry points.
   LR_REQUIRED(api_version, "retro_api_version");
   LR_REQUIRED(init, "retro_init");
   LR_REQUIRED(deinit, "retro_deinit");
   LR_REQUIRED(get_system_info, "retro_get_system_info");
   LR_REQUIRED(get_system_av_info, "retro_get_system_av_info");
   LR_REQUIRED(set_environment, "retro_set_environment");
   LR_REQUIRED(set_video_refresh, "retro_set_video_refresh");
   LR_REQUIRED(set_audio_sample, "retro_set_audio_sample");
   LR_REQUIRED(set_audio_sample_batch, "retro_set_audio_sample_batch");
   LR_REQUIRED(set_input_poll, "retro_set_input_poll");
   LR_REQUIRED(set_input_state, "retro_set_input_state");
   LR_REQUIRED(load_game, "retro_load_game");
   LR_REQUIRED(unload_game, "retro_unload_game");
   LR_REQUIRED(run, "retro_run");

   // Optional entry points, used only when present.
   LR_OPTIONAL(reset, "retro_reset");
   LR_OPTIONAL(serialize_size, "retro_serialize_size");
   LR_OPTIONAL(serialize, "retro_serialize");
   LR_OPTIONAL(unserialize, "retro_unserialize");
   LR_OPTIONAL(get_memory_size, "retro_get_memory_size");
   LR_OPTIONAL(get_memory_data, "retro_get_memory_data");
   LR_OPTIONAL(set_controller_port_device, "retro_set_controller_port_device");

#undef LR_REQUIRED
#undef LR_OPTIONAL

   return true;
}

void CoreLoader::unload()
{
   symbols_ = CoreSymbols{};
   if (handle_ != nullptr) {
#ifdef _WIN32
      FreeLibrary(static_cast<HMODULE>(handle_));
#else
      dlclose(handle_);
#endif
      handle_ = nullptr;
   }
}

} // namespace fonetro
