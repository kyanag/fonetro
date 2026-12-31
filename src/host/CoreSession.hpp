#pragma once

#include "Environment.hpp"
#include "core/CoreLoader.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace fonetro {

struct SessionConfig {
   std::filesystem::path core_path;
   std::filesystem::path content_path;
   HostPaths paths;
   // Applied to HostEnvironment before set_environment()/retro_load_game(),
   // replacing any options left over from a previous session.
   std::map<std::string, std::string> core_options;
   // Used when the core declares need_fullpath=false and the host already
   // holds the content bytes (e.g. imported stream); otherwise read content_path.
   std::vector<uint8_t> content_bytes;
};

class CoreSession {
public:
   CoreSession() = default;
   ~CoreSession();

   CoreSession(const CoreSession &) = delete;
   CoreSession &operator=(const CoreSession &) = delete;

   // Implements the standard libretro v1 startup sequence (docs/architecture.md §3.2).
   bool start(const SessionConfig &config, std::string &error);
   // Calls retro_run() exactly once. Check shutdown_requested() afterwards.
   void run_frame();
   // Saves standard SAVE_RAM (if any), then unload_game -> deinit -> unload library.
   void stop();

   bool is_active() const { return active_; }
   bool shutdown_requested() const { return HostEnvironment::instance().shutdown_requested(); }

   const struct retro_system_info &system_info() const { return system_info_; }
   const struct retro_system_av_info &av_info() const { return av_info_; }
   const CoreSymbols &symbols() const { return loader_.symbols(); }

   bool flush_sram() const { return save_sram(); }
   bool serialize_to(std::vector<uint8_t> &out) const;
   bool unserialize_from(const std::vector<uint8_t> &data) const;
   std::pair<void *, size_t> memory(unsigned id) const;

private:
   bool load_sram();
   bool save_sram() const;

   CoreLoader loader_{};
   struct retro_system_info system_info_{};
   struct retro_system_av_info av_info_{};
   std::vector<uint8_t> content_buffer_;
   std::filesystem::path sram_path_;
   bool active_ = false;
};

} // namespace fonetro
