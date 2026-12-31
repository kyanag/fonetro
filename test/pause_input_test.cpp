#include "host/CoreThread.hpp"
#include "host/Environment.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

using namespace fonetro;

namespace {

int g_failures = 0;

void check(bool condition, const std::string &message)
{
   if (!condition) {
      std::cerr << "FAIL: " << message << '\n';
      ++g_failures;
   }
}

} // namespace

int main(int argc, char **argv)
{
   const std::filesystem::path probe_core =
       argc > 1 ? argv[1]
                : std::filesystem::path("F:/projects/Fonetro/build/cores/input_probe_libretro.dll");
   const auto temp = std::filesystem::temp_directory_path() / "fonetro_pause_input_test";
   std::error_code ec;
   std::filesystem::create_directories(temp, ec);
   const std::filesystem::path content = temp / "sample.probe";
   {
      std::ofstream out(content, std::ios::binary);
      out << "pause input regression";
   }

   std::mutex mutex;
   unsigned key_events = 0;
   auto &env = HostEnvironment::instance();
   env.set_log_sink([&](enum retro_log_level, const std::string &message) {
      if (message.find("[inputprobe] down=") != std::string::npos) {
         std::lock_guard<std::mutex> lock(mutex);
         ++key_events;
      }
   });

   SessionConfig cfg;
   cfg.core_path = probe_core;
   cfg.content_path = content.string();
   cfg.paths = HostPaths{(temp / "save").string(), (temp / "system").string(),
                         (temp / "assets").string(), ""};
   cfg.core_options["input_probe_frames"] = "0";
   cfg.core_options["input_probe_tick_log"] = "0";
   CoreThread core;
   StartedNotification started{};
   std::string error;
   if (!core.load_and_wait(cfg, started, error)) {
      std::cerr << "FAIL: load_and_wait: " << error << '\n';
      return 1;
   }

   // Pause, push many keys, then resume: none of the paused-period input may
   // be delivered to the core (no burst on resume).
   core.set_paused(true);
   std::this_thread::sleep_for(std::chrono::milliseconds(30));
   {
      std::lock_guard<std::mutex> lock(mutex);
      key_events = 0;
   }
   for (int i = 0; i < 20; ++i) {
      InputEvent ev;
      ev.retro_key = RETROK_5;
      ev.down = (i % 2 == 0);
      core.push_input(ev);
   }
   std::this_thread::sleep_for(std::chrono::milliseconds(80));
   {
      std::lock_guard<std::mutex> lock(mutex);
      check(key_events == 0, "no key events dispatched while paused");
   }

   core.set_paused(false);
   std::this_thread::sleep_for(std::chrono::milliseconds(80));
   {
      std::lock_guard<std::mutex> lock(mutex);
      check(key_events == 0, "no stale input burst on resume");
   }

   // Fresh input after resume is still forwarded normally.
   InputEvent fresh;
   fresh.retro_key = RETROK_5;
   fresh.down = true;
   core.push_input(fresh);
   std::this_thread::sleep_for(std::chrono::milliseconds(50));
   {
      std::lock_guard<std::mutex> lock(mutex);
      check(key_events == 1, "fresh input after resume is delivered");
   }

   core.stop();
   env.set_log_sink(nullptr);
   if (g_failures == 0) {
      std::cout << "PASS: paused input is dropped, no burst on resume\n";
   }
   return g_failures == 0 ? 0 : 1;
}
