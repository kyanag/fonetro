#pragma once

#include "libretro.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

namespace fonetro {

struct VideoFrame {
   std::vector<uint8_t> pixels;
   unsigned width = 0;
   unsigned height = 0;
   unsigned pitch = 0;
   enum retro_pixel_format format = RETRO_PIXEL_FORMAT_0RGB1555;
   bool dupe = false;
};

// Sinks return the number of audio frames actually accepted.
using VideoSink = std::function<void(const VideoFrame &)>;
using AudioSink = std::function<size_t(const int16_t *, size_t)>;
using InputPollSink = std::function<void()>;
using InputStateSink = std::function<int16_t(unsigned, unsigned, unsigned, unsigned)>;

// libretro's video/audio/input callbacks have no userdata pointer;
// a single instance owns the active core session's sinks.
class HostCallbacks {
public:
   using FrameSink = std::function<void(const VideoFrame &)>;

   static HostCallbacks &instance();

   retro_video_refresh_t video_callback() const { return &HostCallbacks::video_thunk; }
   retro_audio_sample_t audio_sample_callback() const { return &HostCallbacks::audio_sample_thunk; }
   retro_audio_sample_batch_t audio_batch_callback() const { return &HostCallbacks::audio_batch_thunk; }
   retro_input_poll_t input_poll_callback() const { return &HostCallbacks::input_poll_thunk; }
   retro_input_state_t input_state_callback() const { return &HostCallbacks::input_state_thunk; }

   void set_video_sink(VideoSink sink);
   void set_frame_published_sink(FrameSink sink);
   void set_audio_sink(AudioSink sink);
   void set_input_poll_sink(InputPollSink sink);
   void set_input_state_sink(InputStateSink sink);
   void clear_sinks();

   void begin_session(enum retro_pixel_format format);
   void set_pixel_format(enum retro_pixel_format format);
   void begin_frame();

   const VideoFrame &last_frame() const { return last_frame_; }
   uint64_t video_frames() const { return video_frames_; }
   uint64_t audio_frames() const { return audio_frames_; }
   bool saw_input_poll() const { return saw_input_poll_; }

private:
   HostCallbacks() = default;
   static void video_thunk(const void *data, unsigned width, unsigned height, size_t pitch);
   static void audio_sample_thunk(int16_t left, int16_t right);
   static size_t audio_batch_thunk(const int16_t *data, size_t frames);
   static void input_poll_thunk();
   static int16_t input_state_thunk(unsigned port, unsigned device, unsigned index, unsigned id);

   mutable std::mutex mutex_;
   VideoFrame last_frame_;
   VideoSink video_sink_;
   FrameSink frame_published_sink_;
   AudioSink audio_sink_;
   InputPollSink input_poll_sink_;
   InputStateSink input_state_sink_;
   uint64_t video_frames_ = 0;
   uint64_t audio_frames_ = 0;
   bool saw_input_poll_ = false;
};

} // namespace fonetro
