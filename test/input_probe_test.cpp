#include "host/CoreThread.hpp"
#include "host/Environment.hpp"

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

struct LoggedEvent {
   bool down = false;
   unsigned keycode = 0;
   uint32_t character = 0;
   uint16_t modifiers = 0;
   std::string src;
};

struct Probe {
   std::mutex mutex;
   std::condition_variable cv;
   unsigned tick = 0;
   std::vector<LoggedEvent> events;
   std::vector<std::string> lines;
   std::string summary;

   void handle(const std::string &message)
   {
      if (message.find("[inputprobe] ") == std::string::npos) {
         return;
      }
      const std::string body = message.substr(message.find("[inputprobe] ") + 13);
      std::lock_guard<std::mutex> lock(mutex);
      lines.push_back(body);
      if (body.rfind("frame=", 0) == 0) {
         const auto tick_pos = body.find(" tick");
         if (tick_pos != std::string::npos) {
            tick = static_cast<unsigned>(std::stoul(body.substr(6, tick_pos - 6)));
         }
      } else if (body.rfind("down=", 0) == 0 && body.find("key=") != std::string::npos) {
         const auto key_pos = body.find("key=");
         const auto paren = body.find('(', key_pos);
         const auto char_pos = body.find("char=U+");
         const auto mod_pos = body.find("mod=0x");
         const auto src_pos = body.find("src=");
         LoggedEvent ev;
         ev.down = (body.find("down=1") == 0);
         ev.keycode = static_cast<unsigned>(std::stoul(body.substr(paren + 1)));
         if (char_pos != std::string::npos) {
            ev.character = static_cast<uint32_t>(
                std::stoul(body.substr(char_pos + 7), nullptr, 16));
         }
         if (mod_pos != std::string::npos) {
            ev.modifiers = static_cast<uint16_t>(
                std::stoul(body.substr(mod_pos + 6), nullptr, 16));
         }
         if (src_pos != std::string::npos) {
            const std::string rest = body.substr(src_pos + 4);
            const auto end = rest.find(' ');
            ev.src = rest.substr(0, end);
         }
         events.push_back(ev);
      } else if (body.rfind("summary ", 0) == 0) {
         summary = body;
      }
      cv.notify_all();
   }

   bool wait_for_tick(unsigned target)
   {
      std::unique_lock<std::mutex> lock(mutex);
      return cv.wait_for(lock, std::chrono::milliseconds(500),
                         [&]() { return tick >= target; });
   }
};

InputEvent make_key(unsigned retrok, bool down, uint32_t character = 0,
                    uint16_t modifiers = 0)
{
   InputEvent ev;
   ev.retro_key = retrok;
   ev.down = down;
   ev.character = character;
   ev.modifiers = modifiers;
   return ev;
}

} // namespace

int main(int argc, char **argv)
{
   const std::filesystem::path probe_core =
       argc > 1 ? argv[1]
                : std::filesystem::path("F:/projects/Fonetro/build/cores/input_probe_libretro.dll");
   const auto temp = std::filesystem::temp_directory_path() / "fonetro_input_probe_test";
   std::error_code ec;
   std::filesystem::create_directories(temp, ec);
   const std::filesystem::path content = temp / "sample.probe";
   {
      std::ofstream out(content, std::ios::binary);
      out << "input probe content";
   }

   auto &env = HostEnvironment::instance();
   Probe probe;
   env.set_log_sink([&](enum retro_log_level, const std::string &message) {
      probe.handle(message);
   });

   SessionConfig cfg;
   cfg.core_path = probe_core;
   cfg.content_path = content.string();
   cfg.paths = HostPaths{(temp / "save").string(), (temp / "system").string(),
                         (temp / "assets").string(), ""};
   cfg.core_options["input_probe_frames"] = "60";
   cfg.core_options["input_probe_tick_log"] = "1";

   CoreThread core;
   StartedNotification started{};
   std::string error;
   if (!core.load_and_wait(cfg, started, error)) {
      std::cerr << "FAIL: load_and_wait: " << error << '\n';
      return 1;
   }
   check(started.av_info.timing.fps == 60.0, "probe core reports 60 fps");

   // Generic T9 + ordinary keyboard script: digits, *, #, softkeys, d-pad,
   // Enter, Backspace, letters with UTF-32 characters and modifiers.
   struct ScriptKey {
      unsigned keycode;
      uint32_t character;
      uint16_t modifiers;
   };
   const std::vector<ScriptKey> script = {
      {RETROK_5, 0, 0},
      {RETROK_0, 0, 0},
      {RETROK_9, 0, 0},
      {RETROK_ASTERISK, 0, 0},
      {RETROK_HASH, 0, 0},
      {RETROK_q, 0, 0},
      {RETROK_e, 0, 0},
      {RETROK_UP, 0, 0},
      {RETROK_DOWN, 0, 0},
      {RETROK_LEFT, 0, 0},
      {RETROK_RIGHT, 0, 0},
      {RETROK_RETURN, 0, 0},
      {RETROK_BACKSPACE, 0, 0},
      {RETROK_a, U'a', 0},
      {RETROK_z, U'Z', RETROKMOD_SHIFT},
   };

   unsigned tick = 2;
   std::vector<LoggedEvent> expected;
   for (const auto &k : script) {
      if (!probe.wait_for_tick(tick)) {
         check(false, "timeout waiting for tick " + std::to_string(tick));
         break;
      }
      core.push_input(make_key(k.keycode, true, k.character, k.modifiers));
      expected.push_back({true, k.keycode, k.character, k.modifiers, "callback"});
      if (!probe.wait_for_tick(tick + 1)) {
         check(false, "timeout waiting for tick " + std::to_string(tick + 1));
         break;
      }
      core.push_input(make_key(k.keycode, false, 0, k.modifiers));
      expected.push_back({false, k.keycode, 0, k.modifiers, "callback"});
      tick += 2;
   }

   // Wait for the core to finish its 60-frame run and unload.
   const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
   CoreNotification notification;
   while (std::chrono::steady_clock::now() < deadline) {
      if (core.poll_notification(notification)) {
         if (std::holds_alternative<StoppedNotification>(notification)) {
            break;
         }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }
   std::this_thread::sleep_for(std::chrono::milliseconds(20));

   std::vector<LoggedEvent> actual;
   {
      std::lock_guard<std::mutex> lock(probe.mutex);
      actual = probe.events;
   }
   check(actual.size() == expected.size(),
         "every injected down/up reached the core exactly once (expected " +
             std::to_string(expected.size()) + ", got " +
             std::to_string(actual.size()) + ")");
   const size_t common = std::min(actual.size(), expected.size());
   for (size_t i = 0; i < common; ++i) {
      const auto &a = actual[i];
      const auto &e = expected[i];
      const bool match = a.down == e.down && a.keycode == e.keycode &&
                         a.character == e.character && a.modifiers == e.modifiers &&
                         a.src == e.src;
      if (!match) {
         std::cerr << "  event #" << i << ": expected down=" << e.down
                   << " key=" << e.keycode << " char=" << e.character
                   << " mod=" << e.modifiers << ", got down=" << a.down
                   << " key=" << a.keycode << " char=" << a.character
                   << " mod=" << a.modifiers << " src=" << a.src << '\n';
      }
      check(match, "event #" + std::to_string(i) + " matches converted libretro value");
   }

   core.unload();
   env.set_log_sink(nullptr);
   if (g_failures == 0) {
      std::cout << "PASS: generic T9 + keyboard input probe (" << actual.size()
                << " events verified)\n";
   }
   return g_failures == 0 ? 0 : 1;
}
