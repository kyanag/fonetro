// T2.4 background lifecycle regression.
//
// Exercises the host-side mechanics triggered when the app is backgrounded:
//   1. pause the core (no retro_run while paused)
//   2. flush standard SAVE_RAM synchronously (CoreThread::flush_sram_and_wait)
//   3. sync the core-managed save directory (StorageSync)
//   4. drop queued audio
//   5. resume without catching up on missed time
#include "host/CoreThread.hpp"
#include "host/Environment.hpp"
#include "host/StorageSync.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace fonetro;

namespace {

std::mutex g_log_mutex;
std::vector<std::string> g_logs;
int g_failures = 0;

void check(bool condition, const std::string &message)
{
   if (!condition) {
      std::cerr << "FAIL: " << message << '\n';
      ++g_failures;
   }
}

std::vector<uint8_t> read_file(const std::filesystem::path &path)
{
   std::ifstream in(path, std::ios::binary);
   return std::vector<uint8_t>(std::istreambuf_iterator<char>(in),
                               std::istreambuf_iterator<char>());
}

unsigned frame_from_bytes(const std::vector<uint8_t> &bytes)
{
   if (bytes.size() < 2) {
      return 0;
   }
   return static_cast<unsigned>(bytes[0]) | (static_cast<unsigned>(bytes[1]) << 8);
}

} // namespace

int main(int argc, char **argv)
{
#ifdef _WIN32
   const char *default_core = "cores/lifecycle_libretro.dll";
#else
   const char *default_core = "cores/lifecycle_libretro.so";
#endif
   const std::filesystem::path core_path = argc > 1 ? argv[1] : default_core;
   const std::filesystem::path temp =
       std::filesystem::temp_directory_path() / "fonetro_background_lifecycle_test";
   std::error_code ec;
   std::filesystem::remove_all(temp, ec);
   std::filesystem::create_directories(temp, ec);

   const std::filesystem::path content = temp / "bg.life";
   {
      std::ofstream out(content, std::ios::binary);
      out << "background lifecycle test content";
   }

   // StorageSync: missing directory is a no-op success; nested files succeed.
   check(sync_directory_durable(temp / "does_not_exist"),
         "sync_directory_durable(missing) returns true");
   {
      const auto nested = temp / "sync_probe" / "a" / "b";
      std::filesystem::create_directories(nested, ec);
      {
         std::ofstream out(nested / "save.bin", std::ios::binary);
         out << "durable";
      }
      {
         std::ofstream out(temp / "sync_probe" / "top.bin", std::ios::binary);
         out << "durable";
      }
      check(sync_directory_durable(temp / "sync_probe"),
            "sync_directory_durable(nested files) returns true");
   }

   HostEnvironment &env = HostEnvironment::instance();
   env.set_log_sink([](enum retro_log_level level, const std::string &message) {
      std::lock_guard<std::mutex> lock(g_log_mutex);
      g_logs.push_back(message);
      if (level >= RETRO_LOG_ERROR) {
         std::cerr << "core error: " << message << '\n';
      }
   });

   const std::filesystem::path save_dir = temp / "saves";
   SessionConfig config;
   config.core_path = core_path;
   config.content_path = content;
   config.paths = HostPaths{save_dir.string(), (temp / "system").string(),
                            (temp / "assets").string()};

   CoreThread core;
   StartedNotification started{};
   std::string error;
   check(core.load_and_wait(config, started, error), "load_and_wait: " + error);
   check(started.av_info.timing.fps == 60.0, "core runs at 60 fps");
   check(started.save_ram_size == 64, "core reports 64-byte SAVE_RAM");

   auto drain = [&](uint64_t &video_frames, uint64_t &audio_frames) {
      VideoFrame frame;
      while (core.pop_video(frame)) {
         ++video_frames;
      }
      core.drain_audio([&](const int16_t *, size_t frames) { audio_frames += frames; });
   };

   // Warm up: let the game run for a handful of frames.
   uint64_t video_frames = 0;
   uint64_t audio_frames = 0;
   const auto warm_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
   while (video_frames < 6 && std::chrono::steady_clock::now() < warm_deadline) {
      drain(video_frames, audio_frames);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }
   check(video_frames >= 6, "warm-up delivered frames");
   check(audio_frames > 0, "warm-up delivered audio");

   // --- Enter background ----------------------------------------------------
   core.set_paused(true);
   const auto flush_start = std::chrono::steady_clock::now();
   const bool flushed = core.flush_sram_and_wait(std::chrono::milliseconds(1500));
   const auto flush_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - flush_start)
                             .count();
   check(flushed, "flush_sram_and_wait completed before timeout");
   check(flush_ms < 1000, "flush_sram_and_wait is prompt (" + std::to_string(flush_ms) +
                              " ms)");

   // Standard SAVE_RAM was written synchronously to <save_dir>/<content>.srm.
   const auto sram_path = save_dir / "bg.srm";
   const auto sram = read_file(sram_path);
   check(sram.size() == 64, "background flush wrote 64-byte .srm");
   check(sram.size() >= 4 && sram[2] == 'L' && sram[3] == 'F',
         ".srm carries the core's SAVE_RAM magic");
   const unsigned sram_frame = frame_from_bytes(sram);

   // Core-managed save file (written by the core itself) is at the same frame,
   // and syncing the directory makes it durable.
   const auto core_save_path = save_dir / "core_save.bin";
   const auto core_save = read_file(core_save_path);
   check(core_save.size() == 8, "core-managed save file exists");
   const unsigned core_save_frame = frame_from_bytes(core_save);
   check(sram_frame == core_save_frame,
         "SAVE_RAM and core-managed save are from the same completed frame (" +
             std::to_string(sram_frame) + " vs " + std::to_string(core_save_frame) + ")");
   check(sram_frame > 0, "background flush captured a running frame counter");
   check(sync_directory_durable(save_dir), "core save directory sync succeeds");

   // Audio queued before the pause is discarded (UI thread does this on
   // background); nothing new may arrive while paused. The video frame that was
   // already in flight when the pause was requested is drained here like the UI
   // loop does; no new frame may appear after that.
   core.drain_audio([](const int16_t *, size_t) {});
   {
      uint64_t paused_video = 0;
      uint64_t paused_audio = 0;
      {
         // In-flight frame produced just before the pause was applied.
         uint64_t pre_video = 0;
         uint64_t pre_audio = 0;
         drain(pre_video, pre_audio);
      }
      const auto paused_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(220);
      while (std::chrono::steady_clock::now() < paused_deadline) {
         uint64_t extra_video = 0;
         uint64_t extra_audio = 0;
         drain(extra_video, extra_audio);
         paused_video += extra_video;
         paused_audio += extra_audio;
         std::this_thread::yield();
      }
      check(paused_video == 0, "no video frames produced while backgrounded (" +
                                   std::to_string(paused_video) + ")");
      check(paused_audio == 0, "no audio produced while backgrounded (" +
                                   std::to_string(paused_audio) + ")");
   }
   // While paused the saved files stay at the flushed frame.
   check(frame_from_bytes(read_file(sram_path)) == sram_frame,
         ".srm is not rewritten while paused");

   // --- Return to foreground ------------------------------------------------
   // Long background duration: if resume compensated for elapsed time the core
   // would emit a burst of frames immediately.
   const auto resume_start = std::chrono::steady_clock::now();
   core.set_paused(false);
   uint64_t resume_video = 0;
   uint64_t resume_audio = 0;
   const auto window_end = resume_start + std::chrono::milliseconds(150);
   auto first_frame_time = resume_start;
   bool got_first_frame = false;
   while (std::chrono::steady_clock::now() < window_end) {
      const uint64_t before = resume_video;
      drain(resume_video, resume_audio);
      if (!got_first_frame && resume_video > before) {
         got_first_frame = true;
         first_frame_time = std::chrono::steady_clock::now();
      }
      std::this_thread::yield();
   }
   const auto first_frame_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   first_frame_time - resume_start)
                                   .count();
   // 60 fps => ~9 frames per 150 ms. A catch-up burst after a ~220 ms pause
   // would deliver 13 extra frames immediately (22+ in this window).
   check(got_first_frame, "frames resume after foreground");
   check(resume_video >= 3, "frames keep flowing after resume (" +
                                std::to_string(resume_video) + " in 150ms)");
   check(resume_video <= 14, "resume does not catch up missed time (" +
                                 std::to_string(resume_video) + " frames in 150ms)");
   check(first_frame_ms <= 80, "first frame after resume is immediate (" +
                                   std::to_string(first_frame_ms) + " ms)");
   check(resume_audio > 0, "audio resumes after foreground");

   core.unload();
   {
      CoreNotification note;
      bool stopped = false;
      const auto stop_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
      while (!stopped && std::chrono::steady_clock::now() < stop_deadline) {
         while (core.poll_notification(note)) {
            if (const auto *s = std::get_if<StoppedNotification>(&note)) {
               stopped = s->reason == "unload";
            }
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      check(stopped, "unload completes");
   }

   {
      std::lock_guard<std::mutex> lock(g_log_mutex);
      for (const auto &line : g_logs) {
         check(line.find("ERROR") == std::string::npos, "no protocol errors: " + line);
      }
   }

   std::cout << "sram_frame=" << sram_frame << " flush_ms=" << flush_ms
             << " resume_frames_150ms=" << resume_video
             << " first_frame_ms=" << first_frame_ms << '\n';
   if (g_failures == 0) {
      std::cout << "PASS: background pause, dual save flush and no-catch-up resume\n";
   }
   return g_failures == 0 ? 0 : 1;
}
