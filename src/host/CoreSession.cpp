#include "CoreSession.hpp"
#include "Callbacks.hpp"

#include <cstring>
#include <fstream>

namespace fonetro {

namespace {

std::string to_utf8(const std::filesystem::path &path)
{
   const std::u8string u8 = path.u8string();
   return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
}

std::string absolute_utf8(const std::filesystem::path &path)
{
   return to_utf8(std::filesystem::absolute(path).lexically_normal());
}

std::filesystem::path from_utf8(const std::string &text)
{
   return std::filesystem::path(reinterpret_cast<const char8_t *>(text.data()),
                                reinterpret_cast<const char8_t *>(text.data() + text.size()));
}

} // namespace

CoreSession::~CoreSession()
{
   stop();
}

bool CoreSession::start(const SessionConfig &config, std::string &error)
{
   stop();
   loader_.set_library_path(config.core_path);

   HostEnvironment &env = HostEnvironment::instance();
   HostCallbacks &callbacks = HostCallbacks::instance();

   HostPaths paths = config.paths;
   paths.libretro_path = absolute_utf8(config.core_path);
   for (const std::string &dir : {paths.save_dir, paths.system_dir, paths.assets_dir}) {
      if (!dir.empty()) {
         std::error_code ec;
         std::filesystem::create_directories(from_utf8(dir), ec);
      }
   }

   env.begin_session(paths, config.core_options);
   callbacks.begin_session(RETRO_PIXEL_FORMAT_0RGB1555);

   if (!loader_.load(error)) {
      env.end_session();
      return false;
   }

   const CoreSymbols &sym = loader_.symbols();
   bool initialized = false;
   bool game_loaded = false;

   auto cleanup = [&]() {
      if (game_loaded) {
         save_sram();
         sym.unload_game();
      }
      if (initialized) {
         sym.deinit();
      }
      env.end_session();
      loader_.unload();
      active_ = false;
   };
   auto fail = [&](const std::string &message) {
      cleanup();
      error = message;
      return false;
   };

   // §3.2: callbacks first, then version check, init, system info, load game,
   // and only after a successful load_game, get_system_av_info.
   sym.set_environment(env.callback());
   sym.set_video_refresh(callbacks.video_callback());
   sym.set_audio_sample(callbacks.audio_sample_callback());
   sym.set_audio_sample_batch(callbacks.audio_batch_callback());
   sym.set_input_poll(callbacks.input_poll_callback());
   sym.set_input_state(callbacks.input_state_callback());

   if (sym.api_version() != RETRO_API_VERSION) {
      return fail("unsupported retro_api_version (expected " +
                  std::to_string(RETRO_API_VERSION) + ")");
   }

   sym.init();
   initialized = true;

   sym.get_system_info(&system_info_);
   if (system_info_.library_name == nullptr) {
      return fail("retro_get_system_info returned null library_name");
   }

   const std::string path_str = absolute_utf8(config.content_path);
   struct retro_game_info game_info{};
   if (system_info_.need_fullpath) {
      if (config.content_path.empty()) {
         return fail("core requires need_fullpath=true but no content path was provided");
      }
      game_info.path = path_str.c_str();
      game_info.data = nullptr;
      game_info.size = 0;
   } else {
      if (!config.content_bytes.empty()) {
         content_buffer_ = config.content_bytes;
      } else if (!config.content_path.empty()) {
         std::ifstream file(config.content_path, std::ios::binary);
         if (!file) {
            return fail("cannot open content: " + path_str);
         }
         content_buffer_.assign(std::istreambuf_iterator<char>(file),
                                std::istreambuf_iterator<char>());
      } else {
         return fail("no content provided");
      }
      game_info.path = path_str.empty() ? nullptr : path_str.c_str();
      game_info.data = content_buffer_.empty() ? nullptr : content_buffer_.data();
      game_info.size = content_buffer_.size();
   }

   if (!sym.load_game(&game_info)) {
      return fail("retro_load_game failed");
   }
   game_loaded = true;

   sym.get_system_av_info(&av_info_);
   if (sym.set_controller_port_device != nullptr) {
      sym.set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
   }

   sram_path_ = from_utf8(paths.save_dir) /
                (to_utf8(config.content_path.stem()) + ".srm");
   load_sram();
   callbacks.set_pixel_format(env.pixel_format());

   active_ = true;
   error.clear();
   return true;
}

void CoreSession::run_frame()
{
   if (!active_) {
      return;
   }
   HostCallbacks::instance().begin_frame();
   loader_.symbols().run();
}

void CoreSession::stop()
{
   if (!active_) {
      return;
   }
   const CoreSymbols &sym = loader_.symbols();
   save_sram();
   sym.unload_game();
   sym.deinit();
   HostEnvironment::instance().end_session();
   loader_.unload();
   active_ = false;
}

std::pair<void *, size_t> CoreSession::memory(unsigned id) const
{
   if (!loader_.is_loaded() || loader_.symbols().get_memory_data == nullptr ||
       loader_.symbols().get_memory_size == nullptr) {
      return {nullptr, 0};
   }
   const size_t size = loader_.symbols().get_memory_size(id);
   void *data = size > 0 ? loader_.symbols().get_memory_data(id) : nullptr;
   return {data, data != nullptr ? size : 0};
}

bool CoreSession::load_sram()
{
   auto [data, size] = memory(RETRO_MEMORY_SAVE_RAM);
   if (data == nullptr || size == 0) {
      return true;
   }
   std::ifstream file(sram_path_, std::ios::binary);
   if (!file) {
      return true; // no SRAM file yet
   }
   std::vector<uint8_t> buffer(size, 0);
   file.read(reinterpret_cast<char *>(buffer.data()), static_cast<std::streamsize>(size));
   const auto bytes = static_cast<size_t>(file.gcount());
   std::memcpy(data, buffer.data(), bytes);
   return true;
}

bool CoreSession::save_sram() const
{
   auto [data, size] = memory(RETRO_MEMORY_SAVE_RAM);
   if (data == nullptr || size == 0) {
      return true;
   }
   std::ofstream file(sram_path_, std::ios::binary | std::ios::trunc);
   if (!file) {
      return false;
   }
   file.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
   return static_cast<bool>(file);
}

bool CoreSession::serialize_to(std::vector<uint8_t> &out) const
{
   if (!active_ || loader_.symbols().serialize_size == nullptr ||
       loader_.symbols().serialize == nullptr) {
      return false;
   }
   const size_t size = loader_.symbols().serialize_size();
   if (size == 0) {
      return false;
   }
   out.resize(size);
   return loader_.symbols().serialize(out.data(), out.size());
}

bool CoreSession::unserialize_from(const std::vector<uint8_t> &data) const
{
   if (!active_ || loader_.symbols().unserialize == nullptr || data.empty()) {
      return false;
   }
   return loader_.symbols().unserialize(data.data(), data.size());
}

} // namespace fonetro
