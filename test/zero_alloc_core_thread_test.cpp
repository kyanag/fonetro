// T4.1 regression: the core thread's per-frame host hot path performs zero
// heap allocations in steady state for both audio callback styles.
//
// We override global operator new/delete in this test executable (the host
// library is linked statically), warm the CoreThread pools for a few frames,
// then count allocations while streaming frames. The test thread itself only
// polls/drains preallocated queues and sleeps, so any allocation during the
// window would come from the host's per-frame path on the core thread.
#include "host/CoreThread.hpp"
#include "host/Environment.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <new>
#include <string>
#include <thread>

namespace {

std::atomic<bool> g_track{false};
std::atomic<unsigned long long> g_alloc_count{0};

void *counted_alloc(std::size_t size, bool nothrow)
{
   if (g_track.load(std::memory_order_relaxed)) {
      g_alloc_count.fetch_add(1, std::memory_order_relaxed);
   }
   if (size == 0) {
      size = 1;
   }
   void *p = std::malloc(size);
   if (p == nullptr && !nothrow) {
      throw std::bad_alloc();
   }
   return p;
}

} // namespace

void *operator new(std::size_t size) { return counted_alloc(size, false); }
void *operator new[](std::size_t size) { return counted_alloc(size, false); }
void *operator new(std::size_t size, const std::nothrow_t &) noexcept
{
   return counted_alloc(size, true);
}
void *operator new[](std::size_t size, const std::nothrow_t &) noexcept
{
   return counted_alloc(size, true);
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }
void operator delete(void *p, const std::nothrow_t &) noexcept { std::free(p); }
void operator delete[](void *p, const std::nothrow_t &) noexcept { std::free(p); }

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

struct StreamStats {
   size_t video_frames = 0;
   size_t audio_frames = 0;
   unsigned long long allocations = 0;
   bool stopped = false;
};

StreamStats measure_stream(CoreThread &core, size_t target_video_frames)
{
   StreamStats stats;
   VideoFrame frame; // reused so pop_video() recycles pixel buffers
   size_t video = 0;
   size_t audio = 0;
   std::function<void(const int16_t *, size_t)> audio_sink =
       [&audio](const int16_t *, size_t frames) { audio += frames; };
   CoreNotification note;

   const auto drain = [&]() {
      while (core.poll_notification(note)) {
         if (std::holds_alternative<ErrorNotification>(note)) {
            stats.stopped = true;
         }
      }
      while (core.pop_video(frame)) {
         ++video;
      }
      core.drain_audio(audio_sink);
   };

   // Warm-up: first frames fill the pixel/audio pools and VideoFrame capacity.
   const auto warm_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
   while (video < 12 && std::chrono::steady_clock::now() < warm_deadline &&
          !stats.stopped) {
      drain();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }
   check(video >= 12, "warm-up frames delivered");

   video = 0;
   audio = 0;
   g_alloc_count.store(0, std::memory_order_relaxed);
   g_track.store(true, std::memory_order_relaxed);
   const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
   while (video < target_video_frames && std::chrono::steady_clock::now() < deadline &&
          !stats.stopped) {
      drain();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }
   g_track.store(false, std::memory_order_relaxed);

   stats.video_frames = video;
   stats.audio_frames = audio;
   stats.allocations = g_alloc_count.load(std::memory_order_relaxed);
   check(stats.video_frames >= target_video_frames, "enough measured video frames");
   check(stats.audio_frames > 0, "measured audio frames delivered");
   return stats;
}

} // namespace

int main(int argc, char **argv)
{
#ifdef _WIN32
   const char *default_core = "cores/stream_libretro.dll";
#else
   const char *default_core = "cores/stream_libretro.so";
#endif
   const std::filesystem::path core_path = argc > 1 ? argv[1] : default_core;

   const auto temp = std::filesystem::temp_directory_path() / "fonetro_zero_alloc_test";
   std::error_code ec;
   std::filesystem::remove_all(temp, ec);
   std::filesystem::create_directories(temp, ec);

   const auto content = temp / "sample.stream";
   {
      std::ofstream out(content, std::ios::binary);
      out << "stream content";
   }

   HostEnvironment &env = HostEnvironment::instance();
   env.set_log_sink([](enum retro_log_level, const std::string &) {});

   SessionConfig config;
   config.core_path = core_path;
   config.content_path = content;
   config.paths = HostPaths{(temp / "saves").string(), (temp / "system").string(),
                            (temp / "assets").string()};
   config.core_options["stream_audio"] = "batch";

   CoreThread core;
   StartedNotification started{};
   std::string error;
   if (!core.load_and_wait(config, started, error)) {
      std::cerr << "FAIL: load_and_wait: " << error << '\n';
      return 1;
   }

   const StreamStats batch = measure_stream(core, 40);
   std::cout << "audio=batch video=" << batch.video_frames
             << " audio_frames=" << batch.audio_frames
             << " core_thread_allocs=" << batch.allocations << '\n';
   check(batch.allocations == 0,
         "zero heap allocations on core thread per frame (audio_sample_batch path)");

   // Reload with the single-sample audio callback path (SharpME/spec style).
   SessionConfig single_config = config;
   single_config.core_options["stream_audio"] = "single";
   if (!core.load_and_wait(single_config, started, error)) {
      std::cerr << "FAIL: second load_and_wait: " << error << '\n';
      return 1;
   }
   const StreamStats single = measure_stream(core, 40);
   std::cout << "audio=single video=" << single.video_frames
             << " audio_frames=" << single.audio_frames
             << " core_thread_allocs=" << single.allocations << '\n';
   check(single.allocations == 0,
         "zero heap allocations on core thread per frame (audio_sample single path)");

   core.unload();
   env.set_log_sink(nullptr);
   std::filesystem::remove_all(temp, ec);
   if (g_failures == 0) {
      std::cout << "PASS: core thread zero per-frame heap allocations (T4.1)\n";
   }
   return g_failures == 0 ? 0 : 1;
}
