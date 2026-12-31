#include "CoreThread.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>

namespace fonetro {

namespace {

const char *retrok_name(unsigned key)
{
   if ((key >= RETROK_0 && key <= RETROK_9) || (key >= RETROK_a && key <= RETROK_z)) {
      return nullptr; // handled by format_retrok()
   }
   switch (key) {
   case RETROK_UNKNOWN: return "UNKNOWN";
   case RETROK_BACKSPACE: return "BACKSPACE";
   case RETROK_TAB: return "TAB";
   case RETROK_RETURN: return "RETURN";
   case RETROK_ESCAPE: return "ESCAPE";
   case RETROK_SPACE: return "SPACE";
   case RETROK_MINUS: return "MINUS";
   case RETROK_EQUALS: return "EQUALS";
   case RETROK_ASTERISK: return "ASTERISK";
   case RETROK_HASH: return "HASH";
   case RETROK_UP: return "UP";
   case RETROK_DOWN: return "DOWN";
   case RETROK_LEFT: return "LEFT";
   case RETROK_RIGHT: return "RIGHT";
   case RETROK_F1: return "F1";
   case RETROK_F2: return "F2";
   default: return nullptr;
   }
}

std::string format_retrok(unsigned key)
{
   if (key >= RETROK_0 && key <= RETROK_9) {
      return "RETROK_" + std::string(1, static_cast<char>('0' + (key - RETROK_0)));
   }
   if (key >= RETROK_a && key <= RETROK_z) {
      return "RETROK_" + std::string(1, static_cast<char>('a' + (key - RETROK_a)));
   }
   if (const char *name = retrok_name(key)) {
      return std::string("RETROK_") + name;
   }
   char buf[32];
   std::snprintf(buf, sizeof(buf), "0x%X", key);
   return buf;
}

std::string format_pad_bits(uint16_t bits)
{
   static const char *k_names[16] = {
       "B", "Y", "SELECT", "START", "UP", "DOWN", "LEFT", "RIGHT",
       "A", "X", "L", "R", "L2", "R2", "L3", "R3",
   };
   std::string out;
   for (unsigned i = 0; i < 16; ++i) {
      if ((bits & (1u << i)) == 0) continue;
      if (!out.empty()) out += '|';
      out += k_names[i];
   }
   return out;
}

std::string format_input_event(const InputEvent &event)
{
   std::string text = event.down ? "down" : "up";
   if (event.retro_key != 0 || event.character != 0) {
      text += " key=" + format_retrok(event.retro_key) + "(" +
              std::to_string(event.retro_key) + ")";
      if (event.character != 0) {
         char buf[16];
         std::snprintf(buf, sizeof(buf), " char=U+%04X", event.character);
         text += buf;
      }
      if (event.modifiers != 0) {
         char buf[16];
         std::snprintf(buf, sizeof(buf), " mod=0x%04X", event.modifiers);
         text += buf;
      }
   }
   if (event.pad_bit != 0) {
      text += " pad=" + format_pad_bits(event.pad_bit);
   }
   if (event.pointer_event) {
      text += event.pointer_down ? " pointer=down" : " pointer=up";
   }
   return text;
}

} // namespace

CoreThread::CoreThread()
{
   // Warm the per-frame pools once so steady-state frames never allocate.
   audio_staging_.reserve(4096);
   audio_free_.reserve(kAudioPoolCapacity);
   video_free_.reserve(kVideoPoolCapacity);
   install_callbacks();
   thread_ = std::thread(&CoreThread::thread_main, this);
}

CoreThread::~CoreThread()
{
   stop();
}

void CoreThread::stop()
{
   if (stopped_) {
      return;
   }
   stopped_ = true;
   post_command(QuitCommand{});
   commands_.close();
   if (thread_.joinable()) {
      thread_.join();
   }
   // Clear global sinks so they cannot dangle after this CoreThread is gone.
   HostCallbacks::instance().clear_sinks();
   notifications_.close();
}

void CoreThread::install_callbacks()
{
   auto &callbacks = HostCallbacks::instance();

   callbacks.set_video_sink([this](const VideoFrame &frame) {
      // Copy into a recycled pixel buffer; the ring-buffer queue moves the
      // frame without allocating. pop_video() returns UI buffers to the pool.
      VideoFrame out;
      out.width = frame.width;
      out.height = frame.height;
      out.pitch = frame.pitch;
      out.format = frame.format;
      out.dupe = frame.dupe;
      if (!frame.pixels.empty()) {
         {
            std::lock_guard<std::mutex> lock(video_pool_mutex_);
            if (!video_free_.empty()) {
               out.pixels = std::move(video_free_.back());
               video_free_.pop_back();
            }
         }
         out.pixels.assign(frame.pixels.begin(), frame.pixels.end());
      }
      video_queue_.push(std::move(out), true); // keep freshest frame
   });

   callbacks.set_audio_sink([this](const int16_t *data, size_t frames) -> size_t {
      if (fast_forward_.load() || frames == 0 || data == nullptr) {
         return frames; // mute/drop audio while fast-forwarding
      }
      // Append to the per-frame staging buffer (single-sample callbacks merge
      // here); step_frame() flushes one pooled chunk per frame.
      const int16_t *end = data + frames * 2;
      audio_staging_.insert(audio_staging_.end(), data, end);
      return frames;
   });

   callbacks.set_input_poll_sink([this]() { drain_input(); });

   callbacks.set_input_state_sink([this](unsigned port, unsigned device,
                                         unsigned index, unsigned id) -> int16_t {
      if (port != 0 || index != 0) {
         return 0;
      }
      if (device == RETRO_DEVICE_JOYPAD && id < 16) {
         return static_cast<int16_t>((pad_bits_ >> id) & 1u);
      }
      if (device == RETRO_DEVICE_KEYBOARD) {
         return held_keys_.count(id) != 0 ? 1 : 0;
      }
      if (device == RETRO_DEVICE_POINTER && index == 0) {
         if (id == RETRO_DEVICE_ID_POINTER_PRESSED) {
            return pointer_down_ ? 1 : 0;
         }
         if (id == RETRO_DEVICE_ID_POINTER_X) {
            return pointer_x_;
         }
         if (id == RETRO_DEVICE_ID_POINTER_Y) {
            return pointer_y_;
         }
      }
      return 0;
   });
}

void CoreThread::drain_input()
{
   // Pure forwarding: update the state snapshot for input_state() and dispatch
   // keyboard events in the exact order they arrived, with no timing rewrite.
   HostEnvironment &env = HostEnvironment::instance();
   InputEvent event;
   while (input_queue_.try_pop(event)) {
      const bool pointer_changed =
          event.pointer_event && event.pointer_down != pointer_down_;
      if (event.pointer_event) {
         pointer_x_ = event.pointer_x;
         pointer_y_ = event.pointer_y;
         pointer_down_ = event.pointer_down;
      }
      if (event.down) {
         if (event.retro_key != 0) {
            held_keys_.insert(event.retro_key);
         }
         pad_bits_ |= event.pad_bit;
      } else {
         if (event.retro_key != 0) {
            held_keys_.erase(event.retro_key);
         }
         pad_bits_ &= static_cast<uint16_t>(~event.pad_bit);
      }
      if (event.retro_key != 0 || event.character != 0) {
         env.dispatch_keyboard_event(
             event.down, event.retro_key, event.character, event.modifiers);
      }
      if (event.retro_key != 0 || event.character != 0 || event.pad_bit != 0 ||
          pointer_changed) {
         std::string line = format_input_event(event);
         if (pointer_changed) {
            char buf[48];
            std::snprintf(buf, sizeof(buf), " x=%d y=%d",
                          static_cast<int>(event.pointer_x),
                          static_cast<int>(event.pointer_y));
            line += buf;
         }
         env.log_input_event(line);
      }
   }
}

void CoreThread::finish_session(const std::string &reason)
{
   HostEnvironment &env = HostEnvironment::instance();
   std::string message = env.take_shutdown_message();

   // All retro_* calls happen on this thread, including deferred unload after
   // RETRO_ENVIRONMENT_SHUTDOWN (§3.1 / §3.3).
   session_.stop();

   VideoFrame frame;
   while (video_queue_.try_pop(frame)) {
   }
   std::vector<int16_t> chunk;
   while (audio_queue_.try_pop(chunk)) {
      recycle_audio_chunk(std::move(chunk));
   }
   InputEvent event;
   while (input_queue_.try_pop(event)) {
   }
   held_keys_.clear();
   pad_bits_ = 0;
   pointer_down_ = false;

   paused_ = false;
   fast_forward_.store(false);
   notifications_.push(StoppedNotification{reason, reason == "shutdown" ? message : ""});
}

CoreThread::Control CoreThread::apply_command(const CoreCommand &cmd)
{
   HostEnvironment &env = HostEnvironment::instance();

   if (std::holds_alternative<QuitCommand>(cmd)) {
      if (session_.is_active()) {
         finish_session("quit");
      }
      return Control::Quit;
   }
   if (std::holds_alternative<UnloadCommand>(cmd)) {
      if (session_.is_active()) {
         finish_session("unload");
      }
      return Control::StopSession;
   }
   if (const auto *load = std::get_if<LoadCommand>(&cmd)) {
      if (session_.is_active()) {
         finish_session("replace");
      }
      std::string error;
      if (!session_.start(load->config, error)) {
         notifications_.push(ErrorNotification{std::move(error)});
         return Control::StopSession;
      }
      const auto &av = session_.av_info();
      frame_interval_ = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          std::chrono::duration<double>(av.timing.fps > 0.0 ? 1.0 / av.timing.fps : 1.0 / 60.0));
      next_frame_ = std::chrono::steady_clock::now();
      paused_ = false;
      fast_forward_.store(false);
      env.set_fast_forward(false);
      StartedNotification started{av, env.pixel_format(), 0,
                                  session_.memory(RETRO_MEMORY_SAVE_RAM).second};
      if (session_.symbols().serialize_size != nullptr) {
         started.serialize_size = session_.symbols().serialize_size();
      }
      notifications_.push(started);
      return Control::Continue;
   }
   if (std::holds_alternative<ResetCommand>(cmd)) {
      if (session_.is_active() && session_.symbols().reset != nullptr) {
         session_.symbols().reset();
         next_frame_ = std::chrono::steady_clock::now();
      }
      return Control::Continue;
   }
   if (const auto *pause = std::get_if<PauseCommand>(&cmd)) {
      paused_ = pause->paused;
      if (paused_) {
         // Pause = no retro_run(); never replay queued input on resume.
         InputEvent stale;
         while (input_queue_.try_pop(stale)) {
         }
         for (uint32_t key : held_keys_) {
            env.dispatch_keyboard_event(false, key, 0, 0);
         }
         held_keys_.clear();
         pad_bits_ = 0;
         pointer_down_ = false;
      } else {
         next_frame_ = std::chrono::steady_clock::now();
      }
      return Control::Continue;
   }
   if (const auto *ff = std::get_if<FastForwardCommand>(&cmd)) {
      fast_forward_.store(ff->enabled);
      env.set_fast_forward(ff->enabled);
      return Control::Continue;
   }
   if (const auto *opt = std::get_if<SetOptionCommand>(&cmd)) {
      env.set_option(opt->key, opt->value);
      return Control::Continue;
   }
   if (const auto *save = std::get_if<SaveStateCommand>(&cmd)) {
      std::vector<uint8_t> data;
      bool ok = session_.serialize_to(data);
      if (ok) {
         std::error_code ec;
         if (save->path.has_parent_path()) {
            std::filesystem::create_directories(save->path.parent_path(), ec);
         }
         std::ofstream file(save->path, std::ios::binary | std::ios::trunc);
         ok = static_cast<bool>(file);
         if (ok) {
            file.write(reinterpret_cast<const char *>(data.data()),
                       static_cast<std::streamsize>(data.size()));
            ok = static_cast<bool>(file);
         }
      }
      notifications_.push(ActionResultNotification{
          "save_state", ok, ok ? "State saved" : "Save state unsupported or failed"});
      return Control::Continue;
   }
   if (const auto *load = std::get_if<LoadStateCommand>(&cmd)) {
      std::ifstream file(load->path, std::ios::binary);
      std::vector<uint8_t> data;
      if (file) {
         data.assign(std::istreambuf_iterator<char>(file),
                     std::istreambuf_iterator<char>());
      }
      const bool ok = !data.empty() && session_.unserialize_from(data);
      notifications_.push(ActionResultNotification{
          "load_state", ok, ok ? "State loaded" : "Load state unsupported or failed"});
      return Control::Continue;
   }
   if (const auto *flush = std::get_if<FlushSramCommand>(&cmd)) {
      const bool ok = session_.flush_sram();
      if (flush->completion) {
         flush->completion->signal();
      }
      notifications_.push(ActionResultNotification{
          "flush_sram", ok, ok ? "SAVE_RAM flushed" : "SAVE_RAM flush failed"});
      return Control::Continue;
   }
   return Control::Continue;
}

CoreThread::Control CoreThread::wait_and_apply_command(std::chrono::milliseconds timeout,
                                                       bool *timed_out)
{
   CoreCommand cmd;
   if (!commands_.wait_pop(cmd, timeout)) {
      *timed_out = true;
      return Control::Continue;
   }
   *timed_out = false;
   return apply_command(cmd);
}

CoreThread::Control CoreThread::step_frame()
{
   using clock = std::chrono::steady_clock;
   HostEnvironment &env = HostEnvironment::instance();

   if (paused_) {
      // Pause = do not call retro_run() (§3.3). Drop any input arriving while
      // paused so resuming never replays a burst of stale key events.
      CoreCommand pending;
      if (commands_.wait_pop(pending, std::chrono::milliseconds(10))) {
         const Control control = apply_command(pending);
         if (control != Control::Continue) {
            return control;
         }
      }
      InputEvent stale;
      while (input_queue_.try_pop(stale)) {
      }
      return Control::Continue;
   }

   if (!fast_forward_.load()) {
      // Wait on a shared wake condition until input/commands arrive or the next
      // frame deadline: input is pushed to SET_KEYBOARD_CALLBACK cores without
      // polling timers (Windows CV sleep granularity can be ~15ms otherwise).
      while (true) {
         {
            std::unique_lock<std::mutex> lock(wake_mutex_);
            wake_cv_.wait_until(lock, next_frame_, [this]() {
               return input_queue_.size() > 0 || commands_.size() > 0 ||
                      paused_ || fast_forward_.load();
            });
         }
         if (clock::now() >= next_frame_) {
            break;
         }
         CoreCommand pending;
         if (commands_.try_pop(pending)) {
            const Control control = apply_command(pending);
            if (control != Control::Continue) {
               return control;
            }
            if (paused_) {
               return step_frame();
            }
            if (fast_forward_.load()) {
               break;
            }
         }
         drain_input();
      }
   }

   const auto frame_start = clock::now();
   session_.run_frame();
   flush_audio();
   next_frame_ = std::max(frame_start, next_frame_) + frame_interval_;

   if (env.geometry_changed()) {
      env.clear_geometry_changed();
      notifications_.push(GeometryChangedNotification{env.geometry()});
   }
   if (env.av_info_changed()) {
      env.clear_av_info_changed();
      const auto updated = env.av_info();
      frame_interval_ = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          std::chrono::duration<double>(updated.timing.fps > 0.0 ? 1.0 / updated.timing.fps
                                                                 : 1.0 / 60.0));
      notifications_.push(AvInfoChangedNotification{updated});
   }

   if (session_.shutdown_requested()) {
      notifications_.push(ShutdownNotification{env.take_shutdown_message()});
      finish_session("shutdown");
      return Control::StopSession;
   }
   return Control::Continue;
}

void CoreThread::thread_main()
{
   while (true) {
      CoreCommand cmd;
      if (!commands_.wait_pop(cmd)) {
         break;
      }
      Control control = apply_command(cmd);
      if (control == Control::Quit) {
         break;
      }
      while (control == Control::Continue) {
         CoreCommand pending;
         while (commands_.try_pop(pending)) {
            control = apply_command(pending);
            if (control != Control::Continue) {
               break;
            }
         }
         if (control != Control::Continue) {
            break;
         }
         control = step_frame();
      }
      if (control == Control::Quit) {
         break;
      }
   }
   if (session_.is_active()) {
      finish_session("quit");
   }
}

bool CoreThread::load_and_wait(const SessionConfig &config, StartedNotification &started,
                               std::string &error)
{
   post_command(LoadCommand{config});
   CoreNotification notification;
   while (notifications_.wait_pop(notification)) {
      if (const auto *err = std::get_if<ErrorNotification>(&notification)) {
         error = err->message;
         return false;
      }
      if (const auto *info = std::get_if<StartedNotification>(&notification)) {
         started = *info;
         error.clear();
         return true;
      }
   }
   error = "core thread stopped before load completed";
   return false;
}

void CoreThread::unload() { post_command(UnloadCommand{}); }
void CoreThread::reset() { post_command(ResetCommand{}); }
void CoreThread::set_paused(bool paused) { post_command(PauseCommand{paused}); }
void CoreThread::set_fast_forward(bool enabled) { post_command(FastForwardCommand{enabled}); }
void CoreThread::set_option(const std::string &key, const std::string &value)
{
   post_command(SetOptionCommand{key, value});
}
void CoreThread::save_state(const std::filesystem::path &path)
{
   post_command(SaveStateCommand{path});
}
void CoreThread::load_state(const std::filesystem::path &path)
{
   post_command(LoadStateCommand{path});
}
void CoreThread::flush_sram() { post_command(FlushSramCommand{}); }
bool CoreThread::flush_sram_and_wait(std::chrono::milliseconds timeout)
{
   if (stopped_) {
      return false;
   }
   auto completion = std::make_shared<SyncSignal>();
   const bool posted = [&]() {
      bool accepted = false;
      {
         std::lock_guard<std::mutex> lock(wake_mutex_);
         accepted = commands_.push(FlushSramCommand{completion});
      }
      wake_cv_.notify_one();
      return accepted;
   }();
   if (!posted) {
      return false;
   }
   return completion->wait(timeout);
}
void CoreThread::push_input(const InputEvent &event)
{
   bool accepted = false;
   {
      std::lock_guard<std::mutex> lock(wake_mutex_);
      accepted = input_queue_.push(event, false);
   }
   wake_cv_.notify_one();
   if (!accepted) {
      HostEnvironment::instance().log_input_event(
          "QUEUE FULL, dropped: " + format_input_event(event));
   }
}

void CoreThread::post_command(CoreCommand cmd)
{
   {
      std::lock_guard<std::mutex> lock(wake_mutex_);
      commands_.push(std::move(cmd));
   }
   wake_cv_.notify_one();
}

void CoreThread::recycle_audio_chunk(std::vector<int16_t> &&chunk)
{
   if (chunk.capacity() == 0) {
      return;
   }
   std::lock_guard<std::mutex> lock(audio_pool_mutex_);
   if (audio_free_.size() < kAudioPoolCapacity) {
      audio_free_.push_back(std::move(chunk));
   }
}

void CoreThread::flush_audio()
{
   if (audio_staging_.empty()) {
      return;
   }
   std::vector<int16_t> chunk;
   {
      std::lock_guard<std::mutex> lock(audio_pool_mutex_);
      if (!audio_free_.empty()) {
         chunk = std::move(audio_free_.back());
         audio_free_.pop_back();
      }
   }
   chunk.assign(audio_staging_.begin(), audio_staging_.end());
   audio_staging_.clear();
   audio_queue_.push(std::move(chunk), true);
}

bool CoreThread::pop_video(VideoFrame &out)
{
   VideoFrame next;
   if (!video_queue_.try_pop(next)) {
      return false;
   }
   if (!out.pixels.empty()) {
      std::lock_guard<std::mutex> lock(video_pool_mutex_);
      if (video_free_.size() < kVideoPoolCapacity) {
         video_free_.push_back(std::move(out.pixels));
      }
   }
   out = std::move(next);
   return true;
}

void CoreThread::drain_audio(const std::function<void(const int16_t *, size_t)> &sink)
{
   std::vector<int16_t> chunk;
   while (audio_queue_.try_pop(chunk)) {
      sink(chunk.data(), chunk.size() / 2);
      recycle_audio_chunk(std::move(chunk));
   }
}

} // namespace fonetro
