#include "host/CoreThread.hpp"
#include "host/Environment.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace fonetro;

namespace {

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
unsigned long long current_thread_id()
{
   return static_cast<unsigned long long>(GetCurrentThreadId());
}
#else
#include <sys/syscall.h>
#include <unistd.h>
unsigned long long current_thread_id()
{
   return static_cast<unsigned long long>(syscall(SYS_gettid));
}
#endif

std::mutex g_log_mutex;
std::vector<std::string> g_logs;
std::vector<unsigned long long> g_core_threads;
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
#ifdef _WIN32
   const char *default_core = "cores/dummy_libretro.dll";
#else
   const char *default_core = "cores/dummy_libretro.so";
#endif
   const std::filesystem::path core_path = argc > 1 ? argv[1] : default_core;
   const std::filesystem::path temp =
       std::filesystem::temp_directory_path() / "fonetro_core_thread_test";
   std::error_code ec;
   std::filesystem::remove_all(temp, ec);
   std::filesystem::create_directories(temp, ec);

   const std::filesystem::path content = temp / "thread.dummy";
   {
      std::ofstream out(content, std::ios::binary);
      out << "thread test";
   }

   HostEnvironment &env = HostEnvironment::instance();
   env.set_log_sink([](enum retro_log_level, const std::string &message) {
      std::lock_guard<std::mutex> lock(g_log_mutex);
      g_logs.push_back(message);
      const std::string prefix = "[dummy] thread=";
      if (message.compare(0, prefix.size(), prefix) == 0) {
         g_core_threads.push_back(std::stoull(message.substr(prefix.size())));
      }
   });

   SessionConfig config;
   config.core_path = core_path;
   config.content_path = content;
   config.paths = HostPaths{(temp / "saves").string(),
                            (temp / "system").string(),
                            (temp / "assets").string()};

   CoreThread core;
   StartedNotification started{};
   std::string error;
   const bool loaded = core.load_and_wait(config, started, error);
   check(loaded, "load_and_wait: " + error);
   check(started.av_info.timing.fps == 60.0, "started av_info fps==60");
   check(started.pixel_format == RETRO_PIXEL_FORMAT_XRGB8888, "started pixel format XRGB8888");

   core.set_option("dummy_mode", "fast");
   core.push_input(InputEvent{RETROK_5, static_cast<uint16_t>(1u << RETRO_DEVICE_ID_JOYPAD_B),
                              true, 0, 0});
   core.push_input(InputEvent{RETROK_5, static_cast<uint16_t>(1u << RETRO_DEVICE_ID_JOYPAD_B),
                              false, 0, 0});

   bool got_shutdown = false;
   bool got_stopped = false;
   std::string shutdown_message;
   std::string stopped_reason;
   bool paused_once = false;
   size_t frames_before_pause = 0;
   size_t video_frames = 0;
   size_t audio_frames = 0;
   const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);

   while (std::chrono::steady_clock::now() < deadline && !(got_shutdown && got_stopped)) {
      CoreNotification note;
      while (core.poll_notification(note)) {
         if (auto *s = std::get_if<ShutdownNotification>(&note)) {
            got_shutdown = true;
            shutdown_message = s->message;
         } else if (auto *s = std::get_if<StoppedNotification>(&note)) {
            got_stopped = true;
            stopped_reason = s->reason;
         }
      }
      if (got_shutdown && got_stopped) {
         break;
      }

      VideoFrame frame;
      while (core.pop_video(frame)) {
         ++video_frames;
      }
      core.drain_audio([&](const int16_t *, size_t frames) { audio_frames += frames; });

      if (!paused_once && video_frames >= 3) {
         paused_once = true;
         frames_before_pause = video_frames;
         core.set_paused(true);
         std::this_thread::sleep_for(std::chrono::milliseconds(80));
         size_t frames_while_paused = 0;
         VideoFrame ignored;
         while (core.pop_video(ignored)) {
            ++frames_while_paused;
         }
         check(frames_while_paused <= 1, "pause stops retro_run (no new frames)");
         core.set_paused(false);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }

   // Capability-driven actions (T3.2): save/load state and SAVE_RAM flush.
   StartedNotification second{};
   check(core.load_and_wait(config, second, error), "second load_and_wait: " + error);
   check(second.serialize_size == 32, "StartedNotification reports serialize_size==32");
   check(second.save_ram_size == 64, "StartedNotification reports save_ram_size==64");
   core.set_paused(true);
   const auto state_path = temp / "test.state";
   core.save_state(state_path);
   core.load_state(state_path);
   core.flush_sram();
   bool got_save = false, got_load = false, got_sram = false;
   const auto action_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
   while (std::chrono::steady_clock::now() < action_deadline &&
          !(got_save && got_load && got_sram)) {
      CoreNotification note;
      while (core.poll_notification(note)) {
         if (auto *a = std::get_if<ActionResultNotification>(&note)) {
            check(a->ok, "action " + a->action + " succeeded: " + a->message);
            if (a->action == "save_state") got_save = true;
            if (a->action == "load_state") got_load = true;
            if (a->action == "flush_sram") got_sram = true;
         }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }
   check(got_save && got_load && got_sram, "all action results received");
   check(std::filesystem::exists(state_path) && std::filesystem::file_size(state_path) == 32,
         "state file written with serialize_size bytes");
   core.unload();

   check(got_shutdown, "ShutdownNotification received");
   check(shutdown_message == "Dummy shutdown", "shutdown message from SET_MESSAGE");
   check(got_stopped && stopped_reason == "shutdown", "StoppedNotification reason==shutdown");
   std::cout << "video=" << video_frames << " audio=" << audio_frames << '\n';
   check(video_frames >= 20, "video frames delivered through bounded queue");
   check(audio_frames > 0, "audio frames delivered through bounded queue");
   check(frames_before_pause >= 3, "pause test reached");

   {
      std::lock_guard<std::mutex> lock(g_log_mutex);
      check(g_core_threads.size() >= 7, "thread checkpoints logged");
      bool single_core_thread = !g_core_threads.empty();
      const unsigned long long core_tid = g_core_threads.empty() ? 0 : g_core_threads.front();
      for (unsigned long long tid : g_core_threads) {
         if (tid != core_tid) {
            single_core_thread = false;
         }
      }
      check(single_core_thread, "all retro_* calls on one thread");
      check(core_tid != current_thread_id(), "core thread distinct from UI/test thread");
      for (const auto &line : g_logs) {
         check(line.find("ERROR") == std::string::npos, "no protocol errors: " + line);
      }
   }

   if (g_failures == 0) {
      std::cout << "PASS: dedicated core thread and bounded queues\n";
   }
   return g_failures == 0 ? 0 : 1;
}