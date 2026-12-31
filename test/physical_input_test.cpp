// Regression: one physical key press must not be injected through both the
// keyboard callback and RetroPad (embed_mrp tetris menu moved two rows).
#include "host/CoreThread.hpp"
#include "host/Environment.hpp"
#include "input/KeyboardMap.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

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

struct ProbeLog {
   std::mutex mutex;
   std::condition_variable cv;
   unsigned tick = 0;
   std::vector<std::string> lines;
   std::vector<std::string> input_lines;

   void handle(const std::string &message)
   {
      std::lock_guard<std::mutex> lock(mutex);
      if (message.find("[inputprobe] ") != std::string::npos) {
         const std::string body = message.substr(message.find("[inputprobe] ") + 13);
         lines.push_back(body);
         if (body.rfind("frame=", 0) == 0) {
            const auto tick_pos = body.find(" tick");
            if (tick_pos != std::string::npos) {
               tick = static_cast<unsigned>(std::stoul(body.substr(6, tick_pos - 6)));
            }
         }
      }
      cv.notify_all();
   }

   void handle_input(const std::string &line)
   {
      std::lock_guard<std::mutex> lock(mutex);
      input_lines.push_back(line);
      cv.notify_all();
   }

   bool wait_for_tick(unsigned target)
   {
      std::unique_lock<std::mutex> lock(mutex);
      return cv.wait_for(lock, std::chrono::milliseconds(1000),
                         [&]() { return tick >= target; });
   }
};

} // namespace

int main(int argc, char **argv)
{
   const std::filesystem::path probe_core =
       argc > 1 ? argv[1]
                : std::filesystem::path("F:/projects/Fonetro/build/cores/input_probe_libretro.dll");
   const auto temp = std::filesystem::temp_directory_path() / "fonetro_physical_input_test";
   std::error_code ec;
   std::filesystem::create_directories(temp, ec);
   const std::filesystem::path content = temp / "sample.probe";
   {
      std::ofstream out(content, std::ios::binary);
      out << "physical input content";
   }

   auto &env = HostEnvironment::instance();
   ProbeLog log;
   env.set_log_sink([&](enum retro_log_level, const std::string &message) {
      log.handle(message);
   });
   env.set_input_log_sink([&](const std::string &line) { log.handle_input(line); });

   SessionConfig cfg;
   cfg.core_path = probe_core;
   cfg.content_path = content.string();
   cfg.paths = HostPaths{(temp / "save").string(), (temp / "system").string(),
                         (temp / "assets").string(), ""};

   // "all" observes keyboard callback, keyboard polling and RetroPad at once.
   cfg.core_options["input_probe_mode"] = "all";
   cfg.core_options["input_probe_frames"] = "0";
   cfg.core_options["input_probe_tick_log"] = "1";

   CoreThread core;
   StartedNotification started{};
   std::string error;
   if (!core.load_and_wait(cfg, started, error)) {
      std::cerr << "FAIL: load_and_wait: " << error << '\n';
      return 1;
   }
   check(env.has_keyboard_callback(), "probe core registered SET_KEYBOARD_CALLBACK");

   check(log.wait_for_tick(2), "probe reached frame 2");
   const InputEvent down = make_physical_key_event(
       SDLK_DOWN, true, SDL_KMOD_NUM, env.has_keyboard_callback());
   core.push_input(down);
   check(log.wait_for_tick(4), "probe reached frame 4 after down");
   const InputEvent up = make_physical_key_event(
       SDLK_DOWN, false, SDL_KMOD_NUM, env.has_keyboard_callback());
   core.push_input(up);
   check(log.wait_for_tick(6), "probe reached frame 6 after up");

   {
      std::lock_guard<std::mutex> lock(log.mutex);
      auto count_if = [&](auto pred) {
         return static_cast<unsigned>(
             std::count_if(log.lines.begin(), log.lines.end(), pred));
      };
      check(count_if([](const std::string &s) {
                return s.find("down=1 key=DOWN(274)") != std::string::npos;
            }) == 1,
            "exactly one keyboard DOWN press delivered to core");
      check(count_if([](const std::string &s) {
                return s.find("down=0 key=DOWN(274)") != std::string::npos;
            }) == 1,
            "exactly one keyboard DOWN release delivered to core");
      check(count_if([](const std::string &s) {
                return s.find("src=joypad") != std::string::npos;
            }) == 0,
            "no duplicate RetroPad DOWN from one physical press");
      check(std::any_of(log.input_lines.begin(), log.input_lines.end(),
                        [](const std::string &s) {
                           return s.find("down key=RETROK_DOWN(274)") != std::string::npos &&
                                  s.find("mod=0x0010") != std::string::npos &&
                                  s.find("pad=") == std::string::npos;
                        }),
            "host [input] log reports keyboard-only DOWN with modifiers");
   }

   core.unload();
   env.set_log_sink(nullptr);
   env.set_input_log_sink(nullptr);
   if (g_failures == 0) {
      std::cout << "PASS: physical key uses a single libretro input path\n";
   }
   return g_failures == 0 ? 0 : 1;
}
