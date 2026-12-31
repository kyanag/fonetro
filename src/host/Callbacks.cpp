#include "Callbacks.hpp"
#include "Environment.hpp"

#include <cstring>

namespace fonetro {

HostCallbacks &HostCallbacks::instance()
{
   static HostCallbacks callbacks;
   return callbacks;
}

void HostCallbacks::set_video_sink(VideoSink sink)
{
   std::lock_guard<std::mutex> lock(mutex_);
   video_sink_ = std::move(sink);
}

void HostCallbacks::set_frame_published_sink(FrameSink sink)
{
   std::lock_guard<std::mutex> lock(mutex_);
   frame_published_sink_ = std::move(sink);
}

void HostCallbacks::set_audio_sink(AudioSink sink)
{
   std::lock_guard<std::mutex> lock(mutex_);
   audio_sink_ = std::move(sink);
}

void HostCallbacks::set_input_poll_sink(InputPollSink sink)
{
   std::lock_guard<std::mutex> lock(mutex_);
   input_poll_sink_ = std::move(sink);
}

void HostCallbacks::set_input_state_sink(InputStateSink sink)
{
   std::lock_guard<std::mutex> lock(mutex_);
   input_state_sink_ = std::move(sink);
}

void HostCallbacks::clear_sinks()
{
   std::lock_guard<std::mutex> lock(mutex_);
   video_sink_ = nullptr;
   frame_published_sink_ = nullptr;
   audio_sink_ = nullptr;
   input_poll_sink_ = nullptr;
   input_state_sink_ = nullptr;
}

void HostCallbacks::begin_session(enum retro_pixel_format format)
{
   std::lock_guard<std::mutex> lock(mutex_);
   last_frame_ = VideoFrame{};
   last_frame_.format = format;
   video_frames_ = 0;
   audio_frames_ = 0;
   saw_input_poll_ = false;
}

void HostCallbacks::set_pixel_format(enum retro_pixel_format format)
{
   std::lock_guard<std::mutex> lock(mutex_);
   last_frame_.format = format;
}

void HostCallbacks::begin_frame()
{
   std::lock_guard<std::mutex> lock(mutex_);
   saw_input_poll_ = false;
}

void HostCallbacks::video_thunk(const void *data, unsigned width, unsigned height, size_t pitch)
{
   HostCallbacks &cb = instance();
   std::lock_guard<std::mutex> lock(cb.mutex_);

   VideoFrame &frame = cb.last_frame_;
   frame.width = width;
   frame.height = height;
   frame.pitch = static_cast<unsigned>(pitch);
   frame.format = HostEnvironment::instance().pixel_format();

   if (data == nullptr) {
      // Only legal when GET_CAN_DUPE returned true.
      frame.dupe = true;
   } else {
      frame.dupe = false;
      const size_t bytes = (pitch > 0 && height > 0) ? pitch * height : 0;
      frame.pixels.resize(bytes);
      if (bytes > 0) {
         std::memcpy(frame.pixels.data(), data, bytes);
      }
   }

   ++cb.video_frames_;
   if (cb.video_sink_) {
      cb.video_sink_(frame);
   }
   if (cb.frame_published_sink_) {
      cb.frame_published_sink_(frame);
   }
}

void HostCallbacks::audio_sample_thunk(int16_t left, int16_t right)
{
   HostCallbacks &cb = instance();
   const int16_t stereo[2] = {left, right};
   std::lock_guard<std::mutex> lock(cb.mutex_);
   if (cb.audio_sink_) {
      cb.audio_sink_(stereo, 1);
   }
   ++cb.audio_frames_;
}

size_t HostCallbacks::audio_batch_thunk(const int16_t *data, size_t frames)
{
   HostCallbacks &cb = instance();
   std::lock_guard<std::mutex> lock(cb.mutex_);
   const size_t accepted = cb.audio_sink_ ? cb.audio_sink_(data, frames) : frames;
   cb.audio_frames_ += accepted;
   return accepted;
}

void HostCallbacks::input_poll_thunk()
{
   HostCallbacks &cb = instance();
   std::lock_guard<std::mutex> lock(cb.mutex_);
   cb.saw_input_poll_ = true;
   if (cb.input_poll_sink_) {
      cb.input_poll_sink_();
   }
}

int16_t HostCallbacks::input_state_thunk(unsigned port, unsigned device,
                                         unsigned index, unsigned id)
{
   HostCallbacks &cb = instance();
   std::lock_guard<std::mutex> lock(cb.mutex_);
   return cb.input_state_sink_ ? cb.input_state_sink_(port, device, index, id) : 0;
}

} // namespace fonetro
