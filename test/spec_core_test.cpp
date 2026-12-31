// T3.3 verification: a new core (spec_core) implementing only the documented
// libretro v1 contract is dropped into a cores/ directory and runs through the
// unchanged host, with its own distinct profile (in-memory content, v2 core
// options, 0RGB1555, audio_sample, keyboard callback + pad + pointer, SAVE_RAM,
// save states, runtime SET_SYSTEM_AV_INFO and SHUTDOWN).
#include "core/CoreInfo.hpp"
#include "host/CoreThread.hpp"
#include "host/Environment.hpp"

#include <algorithm>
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

bool has_log(const std::string &needle)
{
   std::lock_guard<std::mutex> lock(g_log_mutex);
   for (const auto &line : g_logs) {
      if (line.find(needle) != std::string::npos) {
         return true;
      }
   }
   return false;
}

bool has_error_log()
{
   std::lock_guard<std::mutex> lock(g_log_mutex);
   for (const auto &line : g_logs) {
      if (line.find("ERROR") != std::string::npos) {
         return true;
      }
   }
   return false;
}

const CoreOptionDef *find_def(const std::vector<CoreOptionDef> &defs,
                              const std::string &key)
{
   const auto it = std::find_if(defs.begin(), defs.end(),
                                [&](const CoreOptionDef &d) { return d.key == key; });
   return it == defs.end() ? nullptr : &*it;
}

} // namespace

int main(int argc, char **argv)
{
#ifdef _WIN32
   const char *default_core = "cores/spec_libretro.dll";
#else
   const char *default_core = "cores/spec_libretro.so";
#endif
   const std::filesystem::path core_path = argc > 1 ? argv[1] : default_core;

   const auto temp = std::filesystem::temp_directory_path() / "fonetro_spec_core_test";
   std::error_code ec;
   std::filesystem::remove_all(temp, ec);
   std::filesystem::create_directories(temp, ec);

   // Drop the new core alone into a cores/ directory: no .info, no host edits.
   const auto cores_dir = temp / "cores";
   std::filesystem::create_directories(cores_dir, ec);
   const auto dropped_core = cores_dir / core_path.filename();
   std::filesystem::copy_file(core_path, dropped_core, ec);
   check(!ec, "new core copied into cores/ directory");

   auto discovered = discover_cores({cores_dir});
   check(discovered.size() == 1, "new core auto-discovered without .info");
   if (!discovered.empty()) {
      check(!discovered.front().info_path.has_value(), "no .info file yet");
      check(discovered.front().id == "spec",
            "core id derived from library name: " + discovered.front().id);
   }

   // Core package = library + its own .info (like SharpME/embed_mrp). Both are
   // part of the core, so the host needs no changes to describe it.
   {
      std::ofstream info(cores_dir / "spec_libretro.info");
      info << "display_name = \"Spec Core\"\n"
              "authors = \"Fonetro test\"\n"
              "supported_extensions = \"spec\"\n"
              "corename = \"Spec Core\"\n"
              "manufacturer = \"Fonetro\"\n"
              "categories = \"Test\"\n"
              "systemname = \"Spec\"\n"
              "systemid = \"spec\"\n"
              "license = \"MIT\"\n"
              "permissions = \"\"\n"
              "display_version = \"1.0\"\n"
              "supports_no_game = \"false\"\n";
   }
   discovered = discover_cores({cores_dir});
   check(discovered.size() == 1, "new core discovered with its .info");
   if (!discovered.empty()) {
      const auto &info = discovered.front();
      check(info.id == "spec", "core id derived from library name: " + info.id);
      check(info.display_name == "Spec Core", "display name from core package .info");
      check(supports_extension(info, "spec") && supports_extension(info, ".spec"),
            "supported_extensions from core package .info");
      check(info.info_path.has_value(), ".info picked up next to the library");
   }

   const auto content = temp / "sample.spec";
   const std::string content_text = "SPEC-CONTENT-1234";
   {
      std::ofstream out(content, std::ios::binary);
      out << content_text;
   }
   const auto save_dir = temp / "saves";
   std::filesystem::create_directories(save_dir, ec);
   {
      // Seed standard SAVE_RAM; host must load it before the first retro_run().
      std::ofstream out(save_dir / "sample.srm", std::ios::binary);
      const std::vector<uint8_t> seed(32, 0x7E);
      out.write(reinterpret_cast<const char *>(seed.data()),
                static_cast<std::streamsize>(seed.size()));
   }

   HostEnvironment &env = HostEnvironment::instance();
   env.set_log_sink([](enum retro_log_level, const std::string &message) {
      std::lock_guard<std::mutex> lock(g_log_mutex);
      g_logs.push_back(message);
   });

   SessionConfig config;
   config.core_path = discovered.empty() ? dropped_core : discovered.front().library_path;
   config.content_path = content;
   config.paths = HostPaths{save_dir.string(), (temp / "system").string(),
                            (temp / "assets").string()};
   config.core_options["spec_palette"] = "color";

   CoreThread core;
   StartedNotification started{};
   std::string error;
   const bool loaded = core.load_and_wait(config, started, error);
   check(loaded, "load_and_wait: " + error);
   if (!loaded) {
      return 1;
   }

   check(started.pixel_format == RETRO_PIXEL_FORMAT_0RGB1555,
         "0RGB1555 pixel format accepted by host");
   check(started.av_info.geometry.base_width == 176 &&
             started.av_info.geometry.base_height == 220,
         "initial geometry 176x220");
   check(started.av_info.geometry.max_width == 352 &&
             started.av_info.geometry.max_height == 440,
         "max geometry 352x440");
   check(started.av_info.timing.fps == 50.0, "initial fps 50");
   check(started.av_info.timing.sample_rate == 44100.0, "sample rate 44100");
   check(started.serialize_size == 16, "serialize_size capability == 16");
   check(started.save_ram_size == 32, "SAVE_RAM capability == 32");
   check(env.pixel_format() == RETRO_PIXEL_FORMAT_0RGB1555, "env pixel format 0RGB1555");
   check(env.has_keyboard_callback(), "SET_KEYBOARD_CALLBACK registered by new core");
   check(!env.options_need_reload(), "v2 options are runtime-updatable (no reload)");

   const auto &defs = env.option_definitions();
   check(defs.size() == 2, "two v2 core options registered");
   const CoreOptionDef *palette = find_def(defs, "spec_palette");
   check(palette != nullptr, "spec_palette definition");
   if (palette != nullptr) {
      check(palette->desc == "Palette", "v2 palette desc");
      check((palette->values == std::vector<std::string>{"mono", "color"}),
            "v2 palette values");
      check(palette->default_value == "mono", "v2 palette default");
   }
   const CoreOptionDef *speed = find_def(defs, "spec_speed");
   check(speed != nullptr && speed->desc == "Speed" &&
             (speed->values == std::vector<std::string>{"1", "2"}) &&
             speed->default_value == "1",
         "v2 speed definition");
   check(env.get_option("spec_palette") == "color",
         "session option applied before retro_load_game");
   check(env.input_descriptors().size() == 5, "input descriptors captured");

   // Keyboard callback + RetroPad + pointer all arrive through the same queue.
   InputEvent key_down{};
   key_down.retro_key = RETROK_a;
   key_down.character = 'a';
   key_down.down = true;
   core.push_input(key_down);
   InputEvent key_up = key_down;
   key_up.down = false;
   core.push_input(key_up);

   InputEvent pad_down{};
   pad_down.pad_bit = static_cast<uint16_t>(1u << RETRO_DEVICE_ID_JOYPAD_A);
   pad_down.down = true;
   core.push_input(pad_down);

   InputEvent ptr_down{};
   ptr_down.pointer_event = true;
   ptr_down.pointer_x = 0x4000;
   ptr_down.pointer_y = -0x4000;
   ptr_down.pointer_down = true;
   core.push_input(ptr_down);

   bool got_shutdown = false;
   bool got_stopped = false;
   std::string shutdown_message;
   std::string stopped_reason;
   bool got_geometry_change = false;
   bool got_av_change = false;
   bool release_sent = false;
   size_t video_frames = 0;
   size_t video_176x220 = 0;
   size_t video_220x176 = 0;
   size_t audio_frames = 0;
   size_t dupe_frames = 0;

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
         } else if (auto *s = std::get_if<GeometryChangedNotification>(&note)) {
            if (s->geometry.base_width == 220 && s->geometry.base_height == 176) {
               got_geometry_change = true;
            }
         } else if (auto *s = std::get_if<AvInfoChangedNotification>(&note)) {
            if (s->av_info.geometry.base_width == 220 &&
                s->av_info.geometry.base_height == 176 &&
                s->av_info.timing.fps == 60.0) {
               got_av_change = true;
            }
         } else if (auto *s = std::get_if<ErrorNotification>(&note)) {
            check(false, "core error notification: " + s->message);
         }
      }

      VideoFrame frame;
      while (core.pop_video(frame)) {
         ++video_frames;
         check(frame.format == RETRO_PIXEL_FORMAT_0RGB1555,
               "video frame delivered as 0RGB1555");
         if (frame.dupe) {
            ++dupe_frames;
         }
         if (frame.width == 176 && frame.height == 220) {
            ++video_176x220;
         }
         if (frame.width == 220 && frame.height == 176) {
            ++video_220x176;
         }
      }
      core.drain_audio([&](const int16_t *, size_t frames) { audio_frames += frames; });

      if (!release_sent && video_frames >= 2) {
         release_sent = true;
         InputEvent pad_up{};
         pad_up.pad_bit = static_cast<uint16_t>(1u << RETRO_DEVICE_ID_JOYPAD_A);
         pad_up.down = false;
         core.push_input(pad_up);
         InputEvent ptr_up{};
         ptr_up.pointer_event = true;
         ptr_up.pointer_down = false;
         core.push_input(ptr_up);
         // Runtime v2 option change: core polls GET_VARIABLE_UPDATE.
         core.set_option("spec_palette", "mono");
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }

   check(got_shutdown, "ShutdownNotification received");
   check(shutdown_message == "Spec core finished",
         "shutdown message delivered via SET_MESSAGE");
   check(got_stopped && stopped_reason == "shutdown",
         "StoppedNotification reason==shutdown");
   check(got_geometry_change, "SET_SYSTEM_AV_INFO geometry change notification");
   check(got_av_change, "SET_SYSTEM_AV_INFO av_info change notification");
   check(video_176x220 >= 2, "frames before AV change use 176x220");
   check(video_220x176 >= 1, "frames after AV change use 220x176");
   check(dupe_frames >= 1, "GET_CAN_DUPE frame delivered to frontend");
   check(audio_frames > 0, "single-sample audio callback delivered audio");

   check(has_log("[spec] options_version=2"), "v2 core options negotiated");
   check(has_log("[spec] caps=0x") && has_log("joypad_keyboard_pointer=1"),
         "GET_INPUT_DEVICE_CAPABILITIES advertises joypad/keyboard/pointer");
   check(has_log("[spec] load size=" + std::to_string(content_text.size()) +
                 " path=1 marker=1"),
         "need_fullpath=false: host supplied content bytes and real path");
   check(has_log("[spec] option[load] palette=color speed=1"),
         "per-game option visible during retro_load_game");
   check(has_log("[spec] sram_seed=126"),
         "SAVE_RAM .srm loaded into core buffer before first frame");
   check(has_log("[spec] kb down=1 key=97 ch=97 mod=0x0000") &&
             has_log("[spec] kb down=0 key=97 ch=97 mod=0x0000"),
         "SET_KEYBOARD_CALLBACK down/up with keycode, UTF-32 char and modifiers");
   check(has_log("[spec] pad A=1") && has_log("[spec] pad A=0"),
         "RetroPad press/release observed via input_state after input_poll");
   check(has_log("[spec] ptr down=1 x=16384 y=-16384") &&
             has_log("[spec] ptr down=0"),
         "RETRO_DEVICE_POINTER press/release and coordinates observed");
   check(has_log("[spec] option[update] palette=mono speed=1"),
         "GET_VARIABLE_UPDATE delivered runtime v2 option change");
   check(has_log("[spec] av=220x176 fps=60 sample_rate=44100"),
         "SET_SYSTEM_AV_INFO accepted during retro_run");
   check(has_log("[spec] audio samples_per_frame=882"),
         "audio sample rate derived from timing (44100/50)");
   check(has_log("[spec] shutdown"), "SHUTDOWN requested by core");
   check(!has_error_log(), "no protocol errors logged by core");

   const auto marker = save_dir / "spec_core.marker";
   check(std::filesystem::is_regular_file(marker, ec),
         "core self-managed save file written under per-game save dir");
   {
      std::ifstream in(save_dir / "sample.srm", std::ios::binary);
      std::vector<uint8_t> sram(32, 0);
      in.read(reinterpret_cast<char *>(sram.data()),
              static_cast<std::streamsize>(sram.size()));
      check(static_cast<bool>(in) && sram[0] == 10 && sram[2] == 0x80 && sram[3] == 0x5A,
            "SAVE_RAM written back to sample.srm on shutdown");
   }

   // Reload with defaults: no option leakage, SAVE_RAM restored, save-state and
   // SAVE_RAM flush actions work through the capability-driven host paths.
   SessionConfig defaults_cfg = config;
   defaults_cfg.core_options.clear();
   StartedNotification second{};
   const bool loaded_again = core.load_and_wait(defaults_cfg, second, error);
   check(loaded_again, "second load_and_wait (defaults): " + error);
   if (loaded_again) {
      check(second.pixel_format == RETRO_PIXEL_FORMAT_0RGB1555,
            "second session pixel format 0RGB1555");
      check(second.av_info.timing.fps == 50.0, "second session default fps 50");
      check(second.serialize_size == 16 && second.save_ram_size == 32,
            "second session capabilities reported");
      check(env.get_option("spec_palette") == "mono",
            "previous session option override does not leak");
      check(env.get_option("spec_speed") == "1", "v2 default speed=1 restored");

      // Run one frame so the restored SAVE_RAM is visible to the core.
      bool saw_second_frame = false;
      const auto first_frame_deadline =
          std::chrono::steady_clock::now() + std::chrono::seconds(3);
      while (std::chrono::steady_clock::now() < first_frame_deadline && !saw_second_frame) {
         VideoFrame frame;
         while (core.pop_video(frame)) {
            saw_second_frame = true;
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      check(saw_second_frame, "second session produced a frame");
      check(has_log("[spec] sram_seed=10"),
            "second session loaded SAVE_RAM persisted by the first");

      core.set_paused(true);
      const auto state_path = temp / "sample.state";
      core.save_state(state_path);
      core.load_state(state_path);
      core.flush_sram();
      bool got_save = false, got_load = false, got_sram = false;
      const auto action_deadline =
          std::chrono::steady_clock::now() + std::chrono::seconds(3);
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
      check(std::filesystem::exists(state_path, ec) &&
                std::filesystem::file_size(state_path, ec) == 16,
            "state file written with serialize_size bytes");

      core.unload();
      bool got_unload = false;
      std::string unload_reason;
      const auto unload_deadline =
          std::chrono::steady_clock::now() + std::chrono::seconds(3);
      while (std::chrono::steady_clock::now() < unload_deadline && !got_unload) {
         CoreNotification note;
         while (core.poll_notification(note)) {
            if (auto *s = std::get_if<StoppedNotification>(&note)) {
               got_unload = true;
               unload_reason = s->reason;
            }
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      check(got_unload && unload_reason == "unload", "unload stopped session cleanly");
   }

   env.set_log_sink(nullptr);
   std::filesystem::remove_all(temp, ec);
   if (g_failures == 0) {
      std::cout << "PASS: third core zero-host-change integration (T3.3)\n";
   }
   return g_failures == 0 ? 0 : 1;
}
