#include "host/Callbacks.hpp"
#include "host/CoreSession.hpp"
#include "host/Environment.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace fonetro;

namespace {

std::vector<std::string> g_logs;
int g_failures = 0;

void check(bool condition, const std::string &message)
{
   if (!condition) {
      std::cerr << "FAIL: " << message << '\n';
      ++g_failures;
   }
}

std::string::size_type find_log(const std::string &needle,
                                std::string::size_type from = 0,
                                std::string::size_type to = std::string::npos)
{
   to = std::min(to, g_logs.size());
   for (std::string::size_type i = from; i < to; ++i) {
      if (g_logs[i].find(needle) != std::string::npos) {
         return i;
      }
   }
   return std::string::npos;
}

} // namespace

int main(int argc, char **argv)
{
#ifdef _WIN32
   const char *default_core = "cores/dummy_libretro.dll";
#else
   const char *default_core = "cores/dummy_libretro.so";
#endif
   const std::filesystem::path core_path = argc > 1 ? argv[1]
                                                    : std::filesystem::path(default_core);
   const std::filesystem::path temp = std::filesystem::temp_directory_path() / "fonetro_headless_test";
   std::error_code ec;
   std::filesystem::remove_all(temp, ec);
   std::filesystem::create_directories(temp, ec);

   const std::filesystem::path content = temp / "test.dummy";
   const std::filesystem::path save_dir = temp / "saves";
   const std::filesystem::path system_dir = temp / "system";
   const std::filesystem::path assets_dir = temp / "assets";
   {
      std::ofstream out(content, std::ios::binary);
      out << "dummy content";
   }
   std::filesystem::create_directories(save_dir, ec);
   {
      std::ofstream out(save_dir / "test.srm", std::ios::binary);
      const std::vector<uint8_t> seed(64, 0xA5);
      out.write(reinterpret_cast<const char *>(seed.data()), static_cast<std::streamsize>(seed.size()));
   }

   HostEnvironment &env = HostEnvironment::instance();
   HostCallbacks &callbacks = HostCallbacks::instance();
   env.set_log_sink([](enum retro_log_level, const std::string &message) {
      g_logs.push_back(message);
      std::cout << message << '\n';
   });
   callbacks.set_audio_sink([](const int16_t *, size_t frames) { return frames; });
   callbacks.set_input_state_sink([](unsigned, unsigned, unsigned, unsigned) { return int16_t{0}; });

   SessionConfig config;
   config.core_path = core_path;
   config.content_path = content;
   config.paths = HostPaths{save_dir.string(), system_dir.string(), assets_dir.string()};

   CoreSession session;
   std::string error;
   const bool started = session.start(config, error);
   check(started, "CoreSession::start failed: " + error);
   check(session.is_active(), "session active after start");
   check(env.pixel_format() == RETRO_PIXEL_FORMAT_XRGB8888, "XRGB8888 accepted");
   check(session.system_info().need_fullpath, "need_fullpath=true reported");
   check(session.av_info().timing.fps == 60.0, "av_info fps==60 after load");
   check(session.av_info().geometry.base_width == 240, "av_info base_width==240");
   check(session.memory(RETRO_MEMORY_SAVE_RAM).second == 64, "SAVE_RAM exposed");

   const auto mem_before_first_frame = session.memory(RETRO_MEMORY_SAVE_RAM);
   check(mem_before_first_frame.first != nullptr &&
         static_cast<uint8_t *>(mem_before_first_frame.first)[0] == 0xA5,
         "SAVE_RAM loaded from .srm before first frame");

   env.set_option("dummy_mode", "fast");

   unsigned frames = 0;
   while (!session.shutdown_requested() && frames < 200) {
      session.run_frame();
      ++frames;
   }
   check(frames == 30, "30 frames until SHUTDOWN");
   check(session.shutdown_requested(), "SHUTDOWN observed");
   check(callbacks.saw_input_poll(), "input_poll called by core during retro_run");
   check(callbacks.video_frames() >= 30, "video frames received");
   check(callbacks.audio_frames() > 0, "audio frames received");
   check(env.geometry().base_width == 320, "SET_GEOMETRY applied");

   std::vector<uint8_t> state;
   check(session.serialize_to(state) && state.size() == 32, "serialize_to works");

   const auto logs_before_stop = g_logs.size();
   session.stop();
   check(!session.is_active(), "session inactive after stop");

   const auto set_env = find_log("set_environment");
   const auto api = find_log("api_version=1");
   const auto init = find_log("init");
   const auto sysinfo = find_log("get_system_info");
   const auto load = find_log("load_game");
   const auto av = find_log("get_system_av_info");
   const auto frame1 = find_log("frame=1");
   const auto option = find_log("option dummy_mode=fast");
   const auto shutdown = find_log("shutdown");
   const auto unload = find_log("unload_game");
   const auto deinit = find_log("deinit");

   check(set_env != std::string::npos, "set_environment log");
   check(api != std::string::npos, "api_version log");
   check(init != std::string::npos, "init log");
   check(sysinfo != std::string::npos, "get_system_info log");
   check(load != std::string::npos, "load_game log");
   check(av != std::string::npos, "get_system_av_info log");
   check(frame1 != std::string::npos, "frame=1 log");
   check(option != std::string::npos, "GET_VARIABLE_UPDATE delivered new option");
   check(shutdown != std::string::npos, "shutdown log");
   check(unload != std::string::npos, "unload_game log");
   check(deinit != std::string::npos, "deinit log");
   check(find_log("ERROR") == std::string::npos, "no protocol errors logged");

   check(set_env < init && init < sysinfo && sysinfo < load && load < av && av < frame1,
         "standard startup order");
   check(frame1 < shutdown && option < shutdown && shutdown < unload && unload < deinit,
         "runtime and shutdown order");
   check(unload >= logs_before_stop && deinit >= logs_before_stop,
         "SHUTDOWN deferred until after retro_run returns");

   {
      std::ifstream in(save_dir / "test.srm", std::ios::binary);
      std::vector<uint8_t> sram(64, 0);
      in.read(reinterpret_cast<char *>(sram.data()), static_cast<std::streamsize>(sram.size()));
      check(static_cast<bool>(in) && sram[0] == 0xA5 && sram[63] == 30,
            "SAVE_RAM written back to .srm on stop");
   }

   if (g_failures == 0) {
      std::cout << "PASS: headless libretro v1 protocol regression\n";
   }
   return g_failures == 0 ? 0 : 1;
}
