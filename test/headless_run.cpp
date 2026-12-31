// Generic headless libretro host for validating real cores against frame hashes.
#include "host/Callbacks.hpp"
#include "host/CoreSession.hpp"
#include "host/Environment.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace fonetro;

namespace {

struct ScriptEvent {
   int frame = 0;
   int down = 0;
   unsigned key = 0;
};

std::vector<ScriptEvent> parse_events(const std::string &spec)
{
   std::vector<ScriptEvent> out;
   if (spec.empty()) {
      return out;
   }
   std::stringstream ss(spec);
   std::string token;
   while (std::getline(ss, token, ',')) {
      ScriptEvent ev;
      if (std::sscanf(token.c_str(), "%d:%d:%u", &ev.frame, &ev.down, &ev.key) == 3) {
         out.push_back(ev);
      }
   }
   return out;
}

VideoFrame g_last_frame;
uint64_t g_audio_frames = 0;
uint16_t g_pad_state[16] = {};

uint32_t frame_hash(const VideoFrame &frame)
{
   const unsigned bpp = frame.format == RETRO_PIXEL_FORMAT_XRGB8888 ? 4 : 2;
   const size_t row_bytes = static_cast<size_t>(frame.width) * bpp;
   uint32_t h = 2166136261u;
   for (unsigned y = 0; y < frame.height; ++y) {
      const size_t offset = static_cast<size_t>(frame.pitch) * y;
      if (offset + row_bytes > frame.pixels.size()) {
         break;
      }
      for (size_t i = 0; i < row_bytes; ++i) {
         h = (h ^ frame.pixels[offset + i]) * 16777619u;
      }
   }
   return h;
}

void usage(const char *prog)
{
   std::cout << "Usage: " << prog
             << " --core <libretro> --content <file> --system <dir> --save <dir>"
                " [--frames N] [--keys f:down:retrok,...] [--pad f:down:btn,...]"
                " [--option key=value]... [--expect-hash HEX]\n";
}

} // namespace

int main(int argc, char **argv)
{
   std::filesystem::path core_path;
   std::filesystem::path content_path;
   std::filesystem::path system_dir;
   std::filesystem::path save_dir;
   int frames = 100;
   std::string keys;
   std::string pad;
   std::string expect_hash;
   std::map<std::string, std::string> options;

   for (int i = 1; i < argc; ++i) {
      const std::string arg = argv[i];
      if (arg == "--help" || arg == "-h") { usage(argv[0]); return 0; }
      if (i + 1 >= argc) break;
      if (arg == "--core") core_path = argv[++i];
      else if (arg == "--content") content_path = argv[++i];
      else if (arg == "--system") system_dir = argv[++i];
      else if (arg == "--save") save_dir = argv[++i];
      else if (arg == "--frames") frames = std::stoi(argv[++i]);
      else if (arg == "--keys") keys = argv[++i];
      else if (arg == "--pad") pad = argv[++i];
      else if (arg == "--expect-hash") expect_hash = argv[++i];
      else if (arg == "--option") {
         const std::string spec = argv[++i];
         const auto eq = spec.find('=');
         if (eq != std::string::npos) {
            options[spec.substr(0, eq)] = spec.substr(eq + 1);
         }
      }
   }
   if (core_path.empty() || content_path.empty() || system_dir.empty() || save_dir.empty()) {
      usage(argv[0]);
      return 2;
   }

   const auto key_script = parse_events(keys);
   const auto pad_script = parse_events(pad);

   HostEnvironment &env = HostEnvironment::instance();
   HostCallbacks &callbacks = HostCallbacks::instance();
   env.set_log_sink([](enum retro_log_level level, const std::string &message) {
      std::cerr << "[core:" << static_cast<unsigned>(level) << "] " << message << '\n';
   });

   callbacks.set_video_sink([](const VideoFrame &frame) {
      if (!frame.dupe) {
         g_last_frame = frame;
      }
   });
   callbacks.set_audio_sink([](const int16_t *, size_t count) {
      g_audio_frames += count;
      return count;
   });
   callbacks.set_input_poll_sink([]() {});
   callbacks.set_input_state_sink([](unsigned port, unsigned device,
                                    unsigned index, unsigned id) -> int16_t {
      if (port != 0 || index != 0 || device != RETRO_DEVICE_JOYPAD || id >= 16) {
         return 0;
      }
      return g_pad_state[id];
   });

   SessionConfig config;
   config.core_path = core_path;
   config.content_path = content_path;
   config.paths = HostPaths{save_dir.string(), system_dir.string(), ""};
   config.core_options = options;

   CoreSession session;
   std::string error;
   if (!session.start(config, error)) {
      std::cerr << "start failed: " << error << '\n';
      return 1;
   }

   for (int f = 0; f < frames; ++f) {
      for (const auto &ev : pad_script) {
         if (ev.frame == f && ev.key < 16) {
            g_pad_state[ev.key] = ev.down ? 1 : 0;
         }
      }
      for (const auto &ev : key_script) {
         if (ev.frame == f) {
            env.dispatch_keyboard_event(ev.down != 0, ev.key, 0, 0);
         }
      }
      session.run_frame();
   }

   const uint32_t h = g_last_frame.pixels.empty() ? 0 : frame_hash(g_last_frame);
   std::printf("api=%u core=%s fmt=%d video=%u audio=%llu frames=%d hash=%08X\n",
               RETRO_API_VERSION, session.system_info().library_name,
               static_cast<int>(env.pixel_format()),
               static_cast<unsigned>(callbacks.video_frames()),
               static_cast<unsigned long long>(g_audio_frames), frames, h);
   session.stop();

   if (!expect_hash.empty()) {
      const std::string actual = [&]() {
         char buf[16];
         std::snprintf(buf, sizeof(buf), "%08X", h);
         return std::string(buf);
      }();
      std::string want = expect_hash;
      std::transform(want.begin(), want.end(), want.begin(),
                     [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
      if (actual != want) {
         std::cerr << "hash mismatch: expected " << want << ", got " << actual << '\n';
         return 1;
      }
      std::cout << "PASS: frame hash matches " << actual << '\n';
   }
   return 0;
}
