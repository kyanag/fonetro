#include "host/CoreThread.hpp"
#include "host/Environment.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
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

struct KeyLog {
   bool down = false;
   unsigned keycode = 0;
   unsigned frame = 0;
};

} // namespace

int main(int argc, char **argv)
{
   const std::filesystem::path dummy_core =
       argc > 1 ? argv[1]
                : std::filesystem::path("F:/projects/Fonetro/build/cores/dummy_libretro.dll");

   std::mutex mutex;
   std::condition_variable cv;
   bool probe_fired = false;
   std::vector<KeyLog> key_logs;
   std::vector<std::string> input_lines;
   std::chrono::steady_clock::time_point last_frame_time{};

   auto &env = HostEnvironment::instance();
   env.set_log_sink([&](enum retro_log_level, const std::string &message) {
      std::lock_guard<std::mutex> lock(mutex);
      if (message.find("[dummy] frame=") != std::string::npos) {
         last_frame_time = std::chrono::steady_clock::now();
         cv.notify_all();
      } else if (message.find("[dummy] key=") != std::string::npos) {
         // "[dummy] key=53 down=1 frame=7"
         const auto key_pos = message.find("key=");
         const auto down_pos = message.find("down=");
         const auto frame_pos = message.find("frame=");
         if (key_pos != std::string::npos && down_pos != std::string::npos &&
             frame_pos != std::string::npos) {
            key_logs.push_back({message.find("down=1", down_pos) != std::string::npos,
                                static_cast<unsigned>(std::stoul(message.substr(key_pos + 4))),
                                static_cast<unsigned>(std::stoul(message.substr(frame_pos + 6)))});
            cv.notify_all();
         }
      }
   });
   env.set_input_log_sink([&](const std::string &line) {
      std::lock_guard<std::mutex> lock(mutex);
      input_lines.push_back(line);
      cv.notify_all();
   });
   env.set_keyboard_event_probe(
       [&](bool, unsigned, uint32_t, uint16_t) {
          std::lock_guard<std::mutex> lock(mutex);
          probe_fired = true;
          cv.notify_all();
       });

   CoreThread core;
   SessionConfig cfg;
   cfg.core_path = dummy_core;
   cfg.content_path = "dummy-content";
   const auto temp = std::filesystem::temp_directory_path() / "fonetro_input_latency";
   cfg.paths = HostPaths{(temp / "save").string(), (temp / "system").string(),
                         (temp / "assets").string(), ""};
   StartedNotification started{};
   std::string error;
   if (!core.load_and_wait(cfg, started, error)) {
      std::cerr << "FAIL: load_and_wait: " << error << '\n';
      return 1;
   }

   const double frame_ms = 1000.0 / (started.av_info.timing.fps > 0.0
                                         ? started.av_info.timing.fps
                                         : 60.0);
   auto align_to_pacing_window = [&]() {
      std::chrono::steady_clock::time_point frame_start;
      {
         std::unique_lock<std::mutex> lock(mutex);
         if (last_frame_time.time_since_epoch().count() == 0) {
            return;
         }
         const auto base = last_frame_time;
         cv.wait_for(lock, std::chrono::milliseconds(200),
                     [&]() { return last_frame_time != base; });
         frame_start = last_frame_time;
      }
      const auto target = frame_start + std::chrono::milliseconds(4);
      const auto now = std::chrono::steady_clock::now();
      if (now < target) {
         std::this_thread::sleep_for(target - now);
      }
   };

   // 1) Input inside a frame interval must reach the core immediately.
   align_to_pacing_window();
   InputEvent down;
   down.retro_key = RETROK_5;
   down.down = true;
   {
      std::lock_guard<std::mutex> lock(mutex);
      probe_fired = false;
   }
   const auto t0 = std::chrono::steady_clock::now();
   core.push_input(down);
   {
      std::unique_lock<std::mutex> lock(mutex);
      const bool ok = cv.wait_for(lock, std::chrono::milliseconds(500),
                                  [&]() { return probe_fired; });
      const double latency_ms =
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
              .count();
      check(ok, "keyboard event dispatched");
      check(latency_ms < frame_ms * 0.75,
            "input dispatched on core thread without waiting for next retro_run()");
      std::cout << "input latency=" << latency_ms << "ms (frame=" << frame_ms << "ms)\n";
   }

   // 2) Host forwards down/up verbatim in arrival order, without rewriting timing.
   {
      std::lock_guard<std::mutex> lock(mutex);
      key_logs.clear();
   }
   align_to_pacing_window();
   InputEvent up = down;
   up.down = false;
   core.push_input(down);
   core.push_input(up);
   std::vector<KeyLog> pair;
   {
      std::unique_lock<std::mutex> lock(mutex);
      const bool ok = cv.wait_for(lock, std::chrono::milliseconds(500),
                                  [&]() { return key_logs.size() >= 2; });
      check(ok, "down/up pair forwarded to core without loss");
      if (ok) pair = key_logs;
   }
   if (pair.size() >= 2) {
      check(pair[0].down && !pair[1].down, "forwarded order down -> up");
      check(pair[0].keycode == RETROK_5 && pair[1].keycode == RETROK_5,
            "forwarded keycode preserved");
   }
   {
      std::unique_lock<std::mutex> lock(mutex);
      const bool logged = cv.wait_for(lock, std::chrono::milliseconds(200), [&]() {
         const bool has_down =
             std::any_of(input_lines.begin(), input_lines.end(), [](const std::string &s) {
                return s.find("down key=RETROK_5(") != std::string::npos;
             });
         const bool has_up =
             std::any_of(input_lines.begin(), input_lines.end(), [](const std::string &s) {
                return s.find("up key=RETROK_5(") != std::string::npos;
             });
         return has_down && has_up;
      });
      check(logged, "input log reports converted libretro key values");
      for (const auto &line : input_lines) {
         std::cout << "[input] " << line << '\n';
      }
   }

   core.unload();
   env.set_keyboard_event_probe(nullptr);
   env.set_input_log_sink(nullptr);
   env.set_log_sink(nullptr);
   if (g_failures == 0) {
      std::cout << "PASS: immediate verbatim input forwarding\n";
   }
   return g_failures == 0 ? 0 : 1;
}
