#pragma once

#include "BoundedQueue.hpp"
#include "Callbacks.hpp"
#include "CoreSession.hpp"
#include "Environment.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <unordered_set>
#include <variant>
#include <vector>

namespace fonetro {

// Platform-independent input event pushed from the UI thread to the core thread.
struct InputEvent {
   uint32_t retro_key = 0;  // RETROK_* (0 = none)
   uint16_t pad_bit = 0;    // 1u << RETRO_DEVICE_ID_JOYPAD_* (0 = none)
   bool down = false;
   uint32_t character = 0;  // UTF-32 for SET_KEYBOARD_CALLBACK
   uint16_t modifiers = 0;  // RETROKMOD_* bitmask
   bool pointer_event = false;
   int16_t pointer_x = 0;   // [-0x7fff, 0x7fff]
   int16_t pointer_y = 0;
   bool pointer_down = false;
};

struct LoadCommand {
   SessionConfig config;
};
struct UnloadCommand {};
struct ResetCommand {};
struct PauseCommand {
   bool paused = false;
};
struct FastForwardCommand {
   bool enabled = false;
};
struct SetOptionCommand {
   std::string key;
   std::string value;
};
struct SaveStateCommand {
   std::filesystem::path path;
};
struct LoadStateCommand {
   std::filesystem::path path;
};
// One-shot completion flag for synchronous commands (T2.4 background save).
struct SyncSignal {
   std::mutex mutex;
   std::condition_variable cv;
   bool signaled = false;

   void signal()
   {
      {
         std::lock_guard<std::mutex> lock(mutex);
         signaled = true;
      }
      cv.notify_all();
   }

   bool wait(std::chrono::milliseconds timeout)
   {
      std::unique_lock<std::mutex> lock(mutex);
      return cv.wait_for(lock, timeout, [this]() { return signaled; });
   }
};

struct FlushSramCommand {
   std::shared_ptr<SyncSignal> completion; // set by flush_sram_and_wait()
};
struct QuitCommand {};

using CoreCommand = std::variant<LoadCommand, UnloadCommand, ResetCommand,
                                 PauseCommand, FastForwardCommand,
                                 SetOptionCommand, SaveStateCommand,
                                 LoadStateCommand, FlushSramCommand, QuitCommand>;

struct StartedNotification {
   struct retro_system_av_info av_info{};
   enum retro_pixel_format pixel_format = RETRO_PIXEL_FORMAT_0RGB1555;
   size_t serialize_size = 0; // capability probe after load_game
   size_t save_ram_size = 0;
};
struct StoppedNotification {
   std::string reason; // "unload" | "shutdown" | "replace" | "quit"
   std::string message;
};
struct ErrorNotification {
   std::string message;
};
struct ShutdownNotification {
   std::string message;
};
struct GeometryChangedNotification {
   struct retro_game_geometry geometry{};
};
struct AvInfoChangedNotification {
   struct retro_system_av_info av_info{};
};
struct ActionResultNotification {
   std::string action;
   bool ok = false;
   std::string message;
};

using CoreNotification = std::variant<StartedNotification, StoppedNotification,
                                      ErrorNotification, ShutdownNotification,
                                      GeometryChangedNotification,
                                      AvInfoChangedNotification,
                                      ActionResultNotification>;

// Owns the dedicated core thread. Every retro_* export and every libretro
// callback runs on that thread; the UI thread only exchanges bounded queues.
class CoreThread {
public:
   CoreThread();
   ~CoreThread();
   void stop(); // idempotent shutdown; destructor calls it too

   CoreThread(const CoreThread &) = delete;
   CoreThread &operator=(const CoreThread &) = delete;

   // Posts LoadCommand and waits for StartedNotification or ErrorNotification.
   bool load_and_wait(const SessionConfig &config, StartedNotification &started,
                      std::string &error);
   void unload();
   void reset();
   void set_paused(bool paused);
   void set_fast_forward(bool enabled);
   void set_option(const std::string &key, const std::string &value);
   void save_state(const std::filesystem::path &path);
   void load_state(const std::filesystem::path &path);
   void flush_sram();
   // Posts FlushSramCommand and blocks until the core thread has written the
   // standard SAVE_RAM back to <save_dir>/<content>.srm (or the timeout
   // expires). Used when the app is backgrounded: the OS may kill the process
   // right after onPause, so the save must be on disk before returning.
   // Commands are FIFO, so a preceding set_paused(true) has also been applied
   // (no retro_run() is in flight) when this returns true.
   bool flush_sram_and_wait(std::chrono::milliseconds timeout);
   void push_input(const InputEvent &event);

   bool poll_notification(CoreNotification &out) { return notifications_.try_pop(out); }
   // Recycles the caller's previous pixel buffer into the core-thread pool so
   // repeated pop_video() calls on a reused VideoFrame do not allocate.
   bool pop_video(VideoFrame &out);
   // Drains all queued audio chunks in order, keeping the newest on overflow.
   // Chunk buffers are returned to a pool for reuse by the core thread.
   void drain_audio(const std::function<void(const int16_t *, size_t)> &sink);

private:
   enum class Control { Continue, StopSession, Quit };

   void thread_main();
   void post_command(CoreCommand cmd);
   Control apply_command(const CoreCommand &cmd);
   Control wait_and_apply_command(std::chrono::milliseconds timeout, bool *timed_out);
   void finish_session(const std::string &reason);
   Control step_frame();
   void drain_input();
   void flush_audio();
   void recycle_audio_chunk(std::vector<int16_t> &&chunk);
   void install_callbacks();

   static constexpr size_t kAudioPoolCapacity = 72;
   static constexpr size_t kVideoPoolCapacity = 4;

   CoreSession session_;
   bool stopped_ = false;
   BoundedQueue<CoreCommand> commands_{64};
   BoundedQueue<CoreNotification> notifications_{64};
   BoundedQueue<VideoFrame> video_queue_{2};
   BoundedQueue<std::vector<int16_t>> audio_queue_{64};
   BoundedQueue<InputEvent> input_queue_{256};

   // Core-thread-only audio staging buffer (single-sample callbacks are merged
   // into one chunk per frame), plus cross-thread free lists for audio chunks
   // and video pixel buffers. Reserved up front so recycling never allocates.
   std::vector<int16_t> audio_staging_;
   std::mutex audio_pool_mutex_;
   std::vector<std::vector<int16_t>> audio_free_;
   std::mutex video_pool_mutex_;
   std::vector<std::vector<uint8_t>> video_free_;

   std::thread thread_;
   std::mutex wake_mutex_;
   std::condition_variable wake_cv_;
   std::atomic<bool> fast_forward_{false};
   bool paused_ = false; // core-thread-only
   std::chrono::steady_clock::duration frame_interval_{std::chrono::milliseconds(16)};
   std::chrono::steady_clock::time_point next_frame_{};

   // Core-thread-only input snapshot (forwarded as-is, no timing rewrite).
   std::unordered_set<uint32_t> held_keys_;
   uint16_t pad_bits_ = 0;
   int16_t pointer_x_ = 0;
   int16_t pointer_y_ = 0;
   bool pointer_down_ = false;
};

} // namespace fonetro
