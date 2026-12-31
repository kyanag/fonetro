#include "Environment.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <utility>

namespace fonetro {

namespace {

std::string trim(const std::string &s)
{
   const auto first = s.find_first_not_of(" \t\r\n");
   if (first == std::string::npos) {
      return {};
   }
   const auto last = s.find_last_not_of(" \t\r\n");
   return s.substr(first, last - first + 1);
}

void register_definition(std::vector<CoreOptionDef> &definitions,
                         std::map<std::string, std::string> &defaults,
                         CoreOptionDef def)
{
   if (def.key.empty()) {
      return;
   }
   if (def.default_value.empty() && !def.values.empty()) {
      def.default_value = def.values.front();
   }
   defaults[def.key] = def.default_value;
   definitions.push_back(std::move(def));
}

} // namespace

HostEnvironment &HostEnvironment::instance()
{
   static HostEnvironment env;
   return env;
}

void HostEnvironment::log_thunk(enum retro_log_level level, const char *fmt, ...)
{
   char buffer[2048];
   va_list args;
   va_start(args, fmt);
   std::vsnprintf(buffer, sizeof(buffer), fmt, args);
   va_end(args);

   HostEnvironment &env = instance();
   LogSink sink;
   {
      std::lock_guard<std::mutex> lock(env.mutex_);
      sink = env.log_sink_;
   }
   if (sink) {
      sink(level, buffer);
   } else {
      std::fprintf(stderr, "[libretro:%u] %s\n", static_cast<unsigned>(level), buffer);
   }
}

void HostEnvironment::set_log_sink(LogSink sink)
{
   std::lock_guard<std::mutex> lock(mutex_);
   log_sink_ = std::move(sink);
}

void HostEnvironment::set_message_sink(MessageSink sink)
{
   std::lock_guard<std::mutex> lock(mutex_);
   message_sink_ = std::move(sink);
}

bool HostEnvironment::dispatch(unsigned cmd, void *data)
{
   return instance().handle(cmd, data);
}

void HostEnvironment::begin_session(HostPaths paths,
                                    std::map<std::string, std::string> overrides)
{
   std::lock_guard<std::mutex> lock(mutex_);
   paths_ = std::move(paths);
   pixel_format_ = RETRO_PIXEL_FORMAT_0RGB1555;
   geometry_ = {};
   av_info_ = {};
   geometry_dirty_ = false;
   av_info_dirty_ = false;
   shutdown_requested_ = false;
   shutdown_message_.clear();
   fast_forward_ = false;
   options_dirty_ = false;
   options_v0_ = false;
   definitions_.clear();
   defaults_.clear();
   input_descriptors_.clear();
   keyboard_callback_ = {};
   log_callback_ = {};
   // Session options are installed before set_environment()/retro_load_game()
   // so cores that read options only during load (e.g. SharpME) see them, and
   // options from a previous game never leak into this session.
   overrides_ = std::move(overrides);
}

void HostEnvironment::end_session()
{
   std::lock_guard<std::mutex> lock(mutex_);
   definitions_.clear();
   defaults_.clear();
   input_descriptors_.clear();
   keyboard_callback_ = {};
   shutdown_requested_ = false;
   geometry_dirty_ = false;
   av_info_dirty_ = false;
}

void HostEnvironment::set_option(const std::string &key, const std::string &value)
{
   std::lock_guard<std::mutex> lock(mutex_);
   const auto current = overrides_.find(key);
   const std::string effective = current != overrides_.end() ? current->second : defaults_[key];
   if (effective == value) {
      return;
   }
   overrides_[key] = value;
   options_dirty_ = true;
}

std::string HostEnvironment::get_option(const std::string &key) const
{
   std::lock_guard<std::mutex> lock(mutex_);
   const auto override = overrides_.find(key);
   if (override != overrides_.end()) {
      return override->second;
   }
   const auto def = defaults_.find(key);
   return def != defaults_.end() ? def->second : std::string{};
}

bool HostEnvironment::options_need_reload() const
{
   std::lock_guard<std::mutex> lock(mutex_);
   return options_v0_;
}

void HostEnvironment::set_fast_forward(bool enabled)
{
   std::lock_guard<std::mutex> lock(mutex_);
   fast_forward_ = enabled;
}

std::string HostEnvironment::take_shutdown_message()
{
   std::lock_guard<std::mutex> lock(mutex_);
   std::string message = std::move(shutdown_message_);
   shutdown_message_.clear();
   return message;
}

bool HostEnvironment::has_keyboard_callback() const
{
   std::lock_guard<std::mutex> lock(mutex_);
   return keyboard_callback_.callback != nullptr;
}

void HostEnvironment::dispatch_keyboard_event(bool down, unsigned keycode,
                                              uint32_t character, uint16_t key_modifiers)
{
   retro_keyboard_callback cb{};
   {
      std::lock_guard<std::mutex> lock(mutex_);
      cb = keyboard_callback_;
   }
   if (cb.callback != nullptr) {
      cb.callback(down, keycode, character, key_modifiers);
   }
   KeyboardEventProbe probe;
   {
      std::lock_guard<std::mutex> lock(mutex_);
      probe = keyboard_probe_;
   }
   if (probe) {
      probe(down, keycode, character, key_modifiers);
   }
}

void HostEnvironment::set_keyboard_event_probe(KeyboardEventProbe probe)
{
   std::lock_guard<std::mutex> lock(mutex_);
   keyboard_probe_ = std::move(probe);
}

void HostEnvironment::set_input_log_sink(InputLogSink sink)
{
   std::lock_guard<std::mutex> lock(mutex_);
   input_log_sink_ = std::move(sink);
}

void HostEnvironment::log_input_event(const std::string &message)
{
   InputLogSink sink;
   {
      std::lock_guard<std::mutex> lock(mutex_);
      sink = input_log_sink_;
   }
   if (sink) {
      sink(message);
   }
}

void HostEnvironment::register_v0_options(const struct retro_variable *defs)
{
   definitions_.clear();
   defaults_.clear();
   options_v0_ = true;
   if (defs == nullptr) {
      return;
   }
   for (const retro_variable *it = defs; it->key != nullptr; ++it) {
      const std::string raw = it->value != nullptr ? it->value : "";
      const auto semi = raw.find(';');
      const std::string desc_part = semi == std::string::npos ? raw : raw.substr(0, semi);
      const std::string values_part = semi != std::string::npos ? raw.substr(semi + 1) : raw;
      CoreOptionDef def;
      def.key = it->key;
      def.desc = trim(desc_part);
      size_t start = 0;
      while (start <= values_part.size()) {
         const auto bar = values_part.find('|', start);
         const std::string part = trim(values_part.substr(start, bar == std::string::npos
                                                                     ? std::string::npos
                                                                     : bar - start));
         if (!part.empty()) {
            def.values.push_back(part);
         }
         if (bar == std::string::npos) {
            break;
         }
         start = bar + 1;
      }
      register_definition(definitions_, defaults_, std::move(def));
   }
}

void HostEnvironment::register_v1_options(const struct retro_core_option_definition *defs)
{
   definitions_.clear();
   defaults_.clear();
   if (defs == nullptr) {
      return;
   }
   for (const retro_core_option_definition *it = defs; it->key != nullptr; ++it) {
      CoreOptionDef def;
      def.key = it->key;
      def.desc = it->desc != nullptr ? it->desc : "";
      def.default_value = it->default_value != nullptr ? it->default_value : "";
      for (unsigned i = 0; i < RETRO_NUM_CORE_OPTION_VALUES_MAX && it->values[i].value != nullptr; ++i) {
         def.values.emplace_back(it->values[i].value);
      }
      register_definition(definitions_, defaults_, std::move(def));
   }
}

void HostEnvironment::register_v2_options(const struct retro_core_options_v2 *opts)
{
   definitions_.clear();
   defaults_.clear();
   if (opts == nullptr || opts->definitions == nullptr) {
      return;
   }
   for (const retro_core_option_v2_definition *it = opts->definitions; it->key != nullptr; ++it) {
      CoreOptionDef def;
      def.key = it->key;
      def.desc = it->desc != nullptr ? it->desc : "";
      def.default_value = it->default_value != nullptr ? it->default_value : "";
      for (unsigned i = 0; i < RETRO_NUM_CORE_OPTION_VALUES_MAX && it->values[i].value != nullptr; ++i) {
         def.values.emplace_back(it->values[i].value);
      }
      register_definition(definitions_, defaults_, std::move(def));
   }
}

bool HostEnvironment::handle(unsigned cmd, void *data)
{
   std::unique_lock<std::mutex> lock(mutex_);

   switch (cmd) {
   case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
      if (data == nullptr) {
         return false;
      }
      const auto fmt = *static_cast<const enum retro_pixel_format *>(data);
      if (fmt != RETRO_PIXEL_FORMAT_0RGB1555 &&
          fmt != RETRO_PIXEL_FORMAT_RGB565 &&
          fmt != RETRO_PIXEL_FORMAT_XRGB8888) {
         return false;
      }
      pixel_format_ = fmt;
      return true;
   }

   case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
      if (data == nullptr) return false;
      *static_cast<const char **>(data) = paths_.save_dir.c_str();
      return true;

   case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
      if (data == nullptr) return false;
      *static_cast<const char **>(data) = paths_.system_dir.c_str();
      return true;

   case RETRO_ENVIRONMENT_GET_CORE_ASSETS_DIRECTORY:
      if (data == nullptr) return false;
      *static_cast<const char **>(data) = paths_.assets_dir.c_str();
      return true;

   case RETRO_ENVIRONMENT_GET_LIBRETRO_PATH:
      if (data == nullptr) return false;
      *static_cast<const char **>(data) = paths_.libretro_path.c_str();
      return true;

   case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
      if (data == nullptr) return false;
      static_cast<struct retro_log_callback *>(data)->log = &HostEnvironment::log_thunk;
      log_callback_.log = &HostEnvironment::log_thunk;
      return true;

   case RETRO_ENVIRONMENT_GET_LANGUAGE:
      if (data == nullptr) return false;
      *static_cast<enum retro_language *>(data) = RETRO_LANGUAGE_ENGLISH;
      return true;

   case RETRO_ENVIRONMENT_SET_MESSAGE: {
      if (data == nullptr) return false;
      const auto *msg = static_cast<const struct retro_message *>(data);
      if (msg->msg != nullptr) {
         shutdown_message_ = msg->msg;
      }
      MessageSink sink = message_sink_;
      std::string text = msg->msg != nullptr ? msg->msg : "";
      lock.unlock();
      if (sink) {
         sink(text);
      }
      return true;
   }

   case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS: {
      if (data == nullptr) {
         return false;
      }
      const auto *desc = static_cast<const struct retro_input_descriptor *>(data);
      input_descriptors_.clear();
      for (const auto *it = desc; it->description != nullptr; ++it) {
         input_descriptors_.push_back(*it);
      }
      return true;
   }

   case RETRO_ENVIRONMENT_SHUTDOWN:
      shutdown_requested_ = true;
      return true;

   // Core options v0 (legacy, used by SharpME).
   case RETRO_ENVIRONMENT_SET_VARIABLES:
      register_v0_options(static_cast<const struct retro_variable *>(data));
      return true;

   // Core options v1.
   case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
      register_v1_options(static_cast<const struct retro_core_option_definition *>(data));
      return true;

   case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_INTL: {
      const auto *opts = static_cast<const struct retro_core_options_intl *>(data);
      const auto *defs = opts != nullptr ? (opts->us != nullptr ? opts->us : opts->local) : nullptr;
      register_v1_options(defs);
      return opts != nullptr && defs != nullptr;
   }

   // Core options v2.
   case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
      if (data == nullptr) return false;
      *static_cast<unsigned *>(data) = 2;
      return true;

   case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
      register_v2_options(static_cast<const struct retro_core_options_v2 *>(data));
      return data != nullptr;

   case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL: {
      const auto *opts = static_cast<const struct retro_core_options_v2_intl *>(data);
      const auto *set = opts != nullptr ? (opts->us != nullptr ? opts->us : opts->local) : nullptr;
      register_v2_options(set);
      return set != nullptr;
   }

   case RETRO_ENVIRONMENT_GET_VARIABLE: {
      if (data == nullptr) return false;
      auto *var = static_cast<struct retro_variable *>(data);
      const auto override = overrides_.find(var->key != nullptr ? var->key : "");
      if (override != overrides_.end()) {
         var->value = override->second.c_str();
      } else {
         const auto def = defaults_.find(var->key != nullptr ? var->key : "");
         var->value = def != defaults_.end() ? def->second.c_str() : nullptr;
      }
      return true;
   }

   case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
      if (data == nullptr) return false;
      *static_cast<bool *>(data) = options_dirty_;
      options_dirty_ = false;
      return true;

   case RETRO_ENVIRONMENT_SET_VARIABLE: {
      // libretro.h:2449 - NULL data means "is this call available?" -> true.
      if (data == nullptr) return true;
      const auto *var = static_cast<const struct retro_variable *>(data);
      if (var->key == nullptr || var->value == nullptr || var->value[0] == '\0' ||
          defaults_.find(var->key) == defaults_.end()) {
         return false;
      }
      overrides_[var->key] = var->value;
      return true;
   }

   // Geometry / video.
   case RETRO_ENVIRONMENT_GET_CAN_DUPE:
      if (data == nullptr) return false;
      *static_cast<bool *>(data) = true;
      return true;

   case RETRO_ENVIRONMENT_SET_GEOMETRY:
      if (data == nullptr) return false;
      geometry_ = *static_cast<const struct retro_game_geometry *>(data);
      geometry_dirty_ = true;
      return true;

   case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
      if (data == nullptr) return false;
      av_info_ = *static_cast<const struct retro_system_av_info *>(data);
      av_info_dirty_ = true;
      geometry_ = av_info_.geometry;
      geometry_dirty_ = true;
      return true;

   // Input.
   case RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK:
      if (data == nullptr) return false;
      keyboard_callback_ = *static_cast<const struct retro_keyboard_callback *>(data);
      return true;

   case RETRO_ENVIRONMENT_GET_INPUT_DEVICE_CAPABILITIES:
      if (data == nullptr) return false;
      *static_cast<uint64_t *>(data) =
          (UINT64_C(1) << RETRO_DEVICE_JOYPAD) |
          (UINT64_C(1) << RETRO_DEVICE_KEYBOARD) |
          (UINT64_C(1) << RETRO_DEVICE_POINTER);
      return true;

   case RETRO_ENVIRONMENT_GET_FASTFORWARDING:
      if (data == nullptr) return false;
      *static_cast<bool *>(data) = fast_forward_;
      return true;

   // Optional commands intentionally not implemented in v1:
   // core degrades gracefully when these return false.
   case RETRO_ENVIRONMENT_GET_MESSAGE_INTERFACE_VERSION:
   case RETRO_ENVIRONMENT_SET_MESSAGE_EXT:
   case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
   case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL:
   case RETRO_ENVIRONMENT_SET_ROTATION:
   case RETRO_ENVIRONMENT_SET_HW_RENDER:
   case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER:
   case RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE:
   case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
   case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
   case RETRO_ENVIRONMENT_SET_SUBSYSTEM_INFO:
   case RETRO_ENVIRONMENT_SET_CONTENT_INFO_OVERRIDE:
   case RETRO_ENVIRONMENT_GET_GAME_INFO_EXT:
   case RETRO_ENVIRONMENT_SET_FASTFORWARDING_OVERRIDE:
   case RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS:
   case RETRO_ENVIRONMENT_GET_SAVESTATE_CONTEXT:
   case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
   case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE:
   case RETRO_ENVIRONMENT_SET_AUDIO_CALLBACK:
   case RETRO_ENVIRONMENT_SET_FRAME_TIME_CALLBACK:
   case RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK:
   case RETRO_ENVIRONMENT_SET_MINIMUM_AUDIO_LATENCY:
   case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
   case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK:
   default:
      return false;
   }
}

} // namespace fonetro
