// T1.4 integration test for the real SharpME libretro core (second core,
// zero core-specific host code): need_fullpath/block_extract, XRGB8888,
// legacy SET_VARIABLES option parsing, options applied before retro_load_game,
// double-layer save directory, RMS persistence, and frame-hash baseline.
#include "host/Callbacks.hpp"
#include "host/CoreSession.hpp"
#include "host/Environment.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <map>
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

VideoFrame g_last_frame;
uint64_t g_audio_frames = 0;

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

const CoreOptionDef *find_def(const std::vector<CoreOptionDef> &defs,
                              const std::string &key)
{
   const auto it = std::find_if(defs.begin(), defs.end(),
                                [&](const CoreOptionDef &d) { return d.key == key; });
   return it == defs.end() ? nullptr : &*it;
}

void check_option(const std::vector<CoreOptionDef> &defs, const std::string &key,
                  const std::string &desc, const std::vector<std::string> &values)
{
   const CoreOptionDef *def = find_def(defs, key);
   check(def != nullptr, "option registered: " + key);
   if (def == nullptr) {
      return;
   }
   check(def->desc == desc, key + " description parsed from legacy SET_VARIABLES");
   check(def->values == values, key + " values parsed from legacy SET_VARIABLES");
   check(def->default_value == values.front(), key + " default is first value");
}

} // namespace

int main(int argc, char **argv)
{
   const std::filesystem::path core_path =
       argc > 1 ? argv[1]
                : std::filesystem::path("F:/projects/Sharpme/out/libretro-build-release/"
                                        "src/shell/libretro/sharpme_libretro.dll");
   const std::filesystem::path jar_path =
       argc > 2 ? argv[2] : std::filesystem::path("F:/projects/Sharpme/out/libretro-test.jar");

   const auto temp = std::filesystem::temp_directory_path() / "fonetro_sharpme_test";
   std::error_code ec;
   std::filesystem::remove_all(temp, ec);
   std::filesystem::create_directories(temp, ec);
   const HostPaths paths{(temp / "save").string(), (temp / "system").string(),
                         (temp / "assets").string(), ""};

   HostEnvironment &env = HostEnvironment::instance();
   HostCallbacks &callbacks = HostCallbacks::instance();
   env.set_log_sink([](enum retro_log_level, const std::string &) {});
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
   callbacks.set_input_state_sink([](unsigned, unsigned, unsigned, unsigned) -> int16_t {
      return 0;
   });

   // Session 1: default options -> reference hash from SharpME's own host.
   SessionConfig cfg;
   cfg.core_path = core_path;
   cfg.content_path = jar_path;
   cfg.paths = paths;
   {
      CoreSession session;
      std::string error;
      if (!session.start(cfg, error)) {
         std::cerr << "FAIL: SharpME start failed: " << error << '\n';
         return 1;
      }
      const auto &info = session.system_info();
      check(info.need_fullpath && info.block_extract,
            "SharpME declares need_fullpath + block_extract");
      check(env.pixel_format() == RETRO_PIXEL_FORMAT_XRGB8888,
            "SharpME requested XRGB8888 and host accepted it");
      check(session.av_info().geometry.base_width == 240 &&
                session.av_info().geometry.base_height == 320,
            "SharpME geometry is 240x320");
      check(session.av_info().timing.fps == 60.0, "default fps is 60");
      check(session.av_info().timing.sample_rate == 22050.0, "sample rate is 22050");
      check(!env.has_keyboard_callback(),
            "SharpME uses keyboard polling, not SET_KEYBOARD_CALLBACK");
      check(env.options_need_reload(),
            "legacy SET_VARIABLES options require session reload on change");
      check(session.symbols().serialize_size != nullptr &&
                session.symbols().serialize_size() == 0,
            "SharpME reports no save-state support");
      check(session.memory(RETRO_MEMORY_SAVE_RAM).second == 0,
            "SharpME reports no standard SAVE_RAM");

      const auto &defs = env.option_definitions();
      check(defs.size() == 8, "all 8 SharpME legacy options registered");
      check_option(defs, "sharpme_midlet", "MIDlet index", {"1", "2", "3", "4"});
      check_option(defs, "sharpme_fps", "Frame rate", {"60", "50", "30"});
      check_option(defs, "sharpme_clock", "Guest clock", {"frame", "wall"});
      check_option(defs, "sharpme_dpad", "D-pad mapping", {"arrows", "numbers", "both"});
      check_option(defs, "sharpme_softkeys", "Softkey layout", {"xy", "lr"});
      check_option(defs, "sharpme_keyboard", "Keyboard device", {"disabled", "enabled"});
      check_option(defs, "sharpme_http", "Network (HTTP/TCP)", {"disabled", "enabled"});
      check_option(defs, "sharpme_font", "CJK font", {"embedded", "system"});
      check(env.get_option("sharpme_fps") == "60", "default option value is 60");
      check(!env.input_descriptors().empty(),
            "SharpME input descriptors captured via SET_INPUT_DESCRIPTORS");

      g_audio_frames = 0;
      for (int f = 0; f < 60; ++f) {
         session.run_frame();
      }
      check(callbacks.video_frames() == 60, "SharpME produced 60 video frames");
      check(g_audio_frames > 0, "SharpME produced audio frames");
      const uint32_t hash = g_last_frame.pixels.empty() ? 0 : frame_hash(g_last_frame);
      char hex[16];
      std::snprintf(hex, sizeof(hex), "%08X", hash);
      check(hash == 0x29202CFCu,
            std::string("SharpME 60-frame hash matches SharpME host reference: ") + hex);
      std::cout << "sharpme baseline hash=" << hex << " audio_frames=" << g_audio_frames
                << '\n';

      // Double-layer save directory:
      // <save>/SharpME/<jar>_<hash>/BS001.rms + files/
      const auto sharpme_dir = std::filesystem::path(paths.save_dir) / "SharpME";
      check(std::filesystem::is_directory(sharpme_dir, ec),
            "SharpME save directory layer exists under per-game save dir");
      bool saw_rms = false;
      bool saw_files_dir = false;
      for (const auto &item :
           std::filesystem::recursive_directory_iterator(sharpme_dir, ec)) {
         if (item.is_regular_file(ec) && item.path().extension() == ".rms") {
            saw_rms = item.file_size(ec) > 0;
         }
         if (item.is_directory(ec) && item.path().filename() == "files") {
            saw_files_dir = true;
         }
      }
      check(saw_rms, "SharpME RMS record written under <save>/SharpME/<game>/");
      check(saw_files_dir, "SharpME JSR-75 files/ sandbox created under <save>/SharpME/<game>/");
      session.stop();
   }

   // Session 2: per-game option must be visible during retro_load_game
   // (SharpME takes timing.fps from the option when the session starts).
   cfg.core_options = {{"sharpme_fps", "30"}};
   {
      CoreSession session;
      std::string error;
      if (!session.start(cfg, error)) {
         std::cerr << "FAIL: SharpME start (fps=30) failed: " << error << '\n';
         return 1;
      }
      check(session.av_info().timing.fps == 30.0,
            "sharpme_fps=30 applied before retro_load_game (session reload effect)");
      check(env.get_option("sharpme_fps") == "30", "override visible via GET_VARIABLE");
      g_audio_frames = 0;
      for (int f = 0; f < 4; ++f) {
         session.run_frame();
      }
      check(callbacks.video_frames() > 0 && g_audio_frames > 0,
            "SharpME runs frames with reloaded option");
      session.stop();
   }

   // Session 3: new session replaces the previous option set (no leakage).
   cfg.core_options = {{"sharpme_fps", "50"}, {"sharpme_dpad", "numbers"}};
   {
      CoreSession session;
      std::string error;
      if (!session.start(cfg, error)) {
         std::cerr << "FAIL: SharpME start (fps=50) failed: " << error << '\n';
         return 1;
      }
      check(session.av_info().timing.fps == 50.0, "second reload picks new sharpme_fps=50");
      check(env.get_option("sharpme_dpad") == "numbers", "second reload picks sharpme_dpad");
      session.stop();

      // Without overrides the default is restored on the next session.
      cfg.core_options.clear();
      if (!session.start(cfg, error)) {
         std::cerr << "FAIL: SharpME start (defaults) failed: " << error << '\n';
         return 1;
      }
      check(env.get_option("sharpme_fps") == "60" && session.av_info().timing.fps == 60.0,
            "overrides from previous session do not leak");
      session.stop();
   }

   env.set_log_sink(nullptr);
   callbacks.clear_sinks();
   std::filesystem::remove_all(temp, ec);
   if (g_failures == 0) {
      std::cout << "PASS: SharpME core integration (T1.4)\n";
   }
   return g_failures == 0 ? 0 : 1;
}
