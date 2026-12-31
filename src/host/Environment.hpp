#pragma once

#include "libretro.h"

#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace fonetro {

struct HostPaths {
   std::string save_dir;
   std::string system_dir;
   std::string assets_dir;
   std::string libretro_path;
};

struct CoreOptionDef {
   std::string key;
   std::string desc;
   std::string default_value;
   std::vector<std::string> values;
};

// libretro's retro_environment_t has no userdata pointer, so a single
// HostEnvironment instance owns the active core session at any point in time.
class HostEnvironment {
public:
   using LogSink = std::function<void(enum retro_log_level, const std::string &)>;
   using MessageSink = std::function<void(const std::string &)>;
   using KeyboardEventProbe =
       std::function<void(bool, unsigned, uint32_t, uint16_t)>;
   using InputLogSink = std::function<void(const std::string &)>;

   static HostEnvironment &instance();

   retro_environment_t callback() const { return &HostEnvironment::dispatch; }

   void begin_session(HostPaths paths,
                      std::map<std::string, std::string> overrides = {});
   void end_session();

   // Frontend-side option changes; sets the flag observed by GET_VARIABLE_UPDATE.
   void set_option(const std::string &key, const std::string &value);
   std::string get_option(const std::string &key) const;
   // Legacy SET_VARIABLES (v0) cores such as SharpME read options only during
   // retro_load_game() and never poll GET_VARIABLE_UPDATE, so option changes
   // take effect only after reloading the session.
   bool options_need_reload() const;
   const std::vector<CoreOptionDef> &option_definitions() const { return definitions_; }
   std::vector<struct retro_input_descriptor> input_descriptors() const
   {
      std::lock_guard<std::mutex> lock(mutex_);
      return input_descriptors_;
   }

   retro_pixel_format pixel_format() const { return pixel_format_; }
   const struct retro_system_av_info &av_info() const { return av_info_; }
   const struct retro_game_geometry &geometry() const { return geometry_; }
   bool geometry_changed() const { return geometry_dirty_; }
   void clear_geometry_changed() { geometry_dirty_ = false; }
   bool av_info_changed() const { return av_info_dirty_; }
   void clear_av_info_changed() { av_info_dirty_ = false; }

   bool shutdown_requested() const { return shutdown_requested_; }
   std::string take_shutdown_message();

   void set_fast_forward(bool enabled);
   bool fast_forward() const { return fast_forward_; }

   bool has_keyboard_callback() const;
   void dispatch_keyboard_event(bool down, unsigned keycode, uint32_t character, uint16_t key_modifiers);

   void set_log_sink(LogSink sink);
   void set_message_sink(MessageSink sink);
   // Optional diagnostic hook invoked on the core thread when a keyboard event
   // is dispatched (used for input latency regression testing).
   void set_keyboard_event_probe(KeyboardEventProbe probe);
   void set_input_log_sink(InputLogSink sink);
   void log_input_event(const std::string &message);

private:
   HostEnvironment() = default;
   static bool dispatch(unsigned cmd, void *data);
   static void log_thunk(enum retro_log_level level, const char *fmt, ...);
   bool handle(unsigned cmd, void *data);

   void register_v0_options(const struct retro_variable *defs);
   void register_v1_options(const struct retro_core_option_definition *defs);
   void register_v2_options(const struct retro_core_options_v2 *opts);

   mutable std::mutex mutex_;
   HostPaths paths_;
   enum retro_pixel_format pixel_format_ = RETRO_PIXEL_FORMAT_0RGB1555;
   struct retro_game_geometry geometry_{};
   struct retro_system_av_info av_info_{};
   bool geometry_dirty_ = false;
   bool av_info_dirty_ = false;
   bool shutdown_requested_ = false;
   bool fast_forward_ = false;
   bool options_dirty_ = false;
   bool options_v0_ = false;

   std::vector<CoreOptionDef> definitions_;
   std::vector<struct retro_input_descriptor> input_descriptors_;
   std::map<std::string, std::string> defaults_;
   std::map<std::string, std::string> overrides_; // node-based: references stay stable
   std::string shutdown_message_;

   struct retro_keyboard_callback keyboard_callback_{};
   struct retro_log_callback log_callback_{};
   LogSink log_sink_;
   MessageSink message_sink_;
   KeyboardEventProbe keyboard_probe_;
   InputLogSink input_log_sink_;
};

} // namespace fonetro
