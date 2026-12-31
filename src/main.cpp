// Fonetro SDL3 frontend (M0): UI thread drives SDL; CoreThread owns all retro_* calls.
#include "core/CoreInfo.hpp"
#include "host/BoundedQueue.hpp"
#include "host/CoreThread.hpp"
#include "host/StorageSync.hpp"
#include "input/KeyboardMap.hpp"
#include "input/VirtualKeypad.hpp"
#include "storage/GameLibrary.hpp"
#include "ui/GameLayout.hpp"
#include "ui/KeypadUi.hpp"
#include "ui/LibraryUi.hpp"
#include "ui/OverlayMenu.hpp"
#include "ui/UiLayer.hpp"
#include "host/Environment.hpp"

#include <SDL3/SDL.h>
#ifdef __ANDROID__
#include "main_android.hpp"
#endif
#ifdef __ANDROID__
// SDL3's Java SDLActivity invokes the exported SDL_main() from libfonetro.so.
#include <SDL3/SDL_main.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace fonetro;

namespace {

struct AppState {
   SDL_Texture *texture = nullptr;
   SDL_AudioStream *audio_stream = nullptr;
   SDL_AudioDeviceID audio_device = 0;
   int audio_sample_rate = 0;
   std::unordered_set<SDL_Keycode> held_keys;
   enum retro_pixel_format pixel_format = RETRO_PIXEL_FORMAT_0RGB1555;
   unsigned frame_width = 0;
   unsigned frame_height = 0;
   float aspect_ratio = 0.0f;
   SDL_FRect viewport{0.0f, 0.0f, 0.0f, 0.0f};
   bool pointer_down = false;
   bool fullscreen = false;
   bool paused = false;
   // T2.4 lifecycle: true between WILL_ENTER_BACKGROUND and WILL/DID_ENTER_FOREGROUND.
   bool in_background = false;
   // True when the game was running (not paused / no menu) right before the app
   // was backgrounded, so returning to the foreground resumes it automatically.
   bool resume_on_foreground = false;
   bool keypad_visible = true;
   int game_scale = kAutoGameScale; // 0 = auto-fit, otherwise fixed integer scale
   int effective_scale = 2;         // resolved from game_scale + available area
   std::string keypad_preset = "classic";
   KeypadMode keypad_mode = KeypadMode::Keyboard;
   std::optional<VirtualKey> active_virtual_key;
   SDL_FRect keypad_area{0.0f, 0.0f, 0.0f, 0.0f};
   KeypadLayout keypad_layout{};
};

AppState g_app;
StartedNotification g_started{};
// Core-thread logs are enqueued; the UI thread is the sole console writer.
BoundedQueue<std::string> g_ui_log_queue{2048};

// Android apps have no usable stdout: route host log lines through SDL_Log so
// they reach logcat under the "SDL/APP" tag (visible in `adb logcat`).
void write_host_log(const std::string &line)
{
#ifdef __ANDROID__
   SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "%s", line.c_str());
#else
   std::cout << line << std::endl;
#endif
}

// Physical-key -> on-screen keypad feedback. A mapped physical key highlights
// its virtual key while held, and for at least kKeypadFlashMs after the press
// so very short taps still produce a visible flash on the keypad.
constexpr uint64_t kKeypadFlashMs = 140;
std::unordered_set<SDL_Keycode> g_keypad_physical_held;
std::unordered_map<SDL_Keycode, uint64_t> g_keypad_physical_flash;

void note_keypad_physical_key(SDL_Keycode key, bool down)
{
   if (!sdl_key_to_virtual_key(key).has_value()) {
      return;
   }
   if (down) {
      g_keypad_physical_held.insert(key);
      g_keypad_physical_flash[key] = SDL_GetTicks() + kKeypadFlashMs;
   } else {
      g_keypad_physical_held.erase(key);
   }
}

uint32_t keypad_physical_feedback_mask()
{
   uint32_t mask = 0;
   for (const SDL_Keycode key : g_keypad_physical_held) {
      if (const auto vk = sdl_key_to_virtual_key(key)) {
         mask |= virtual_key_bit(*vk);
      }
   }
   const uint64_t now = SDL_GetTicks();
   for (auto it = g_keypad_physical_flash.begin(); it != g_keypad_physical_flash.end();) {
      if (it->second <= now) {
         it = g_keypad_physical_flash.erase(it);
         continue;
      }
      if (const auto vk = sdl_key_to_virtual_key(it->first)) {
         mask |= virtual_key_bit(*vk);
      }
      ++it;
   }
   return mask;
}

void clear_keypad_physical_feedback()
{
   g_keypad_physical_held.clear();
   g_keypad_physical_flash.clear();
}

uint32_t decode_utf8(const char *text)
{
   if (text == nullptr || text[0] == '\0') {
      return 0;
   }
   const auto b0 = static_cast<unsigned char>(text[0]);
   if (b0 < 0x80) return b0;
   if ((b0 & 0xE0) == 0xC0) {
      return ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(text[1]) & 0x3Fu);
   }
   if ((b0 & 0xF0) == 0xE0) {
      return ((b0 & 0x0Fu) << 12) |
             ((static_cast<unsigned char>(text[1]) & 0x3Fu) << 6) |
             (static_cast<unsigned char>(text[2]) & 0x3Fu);
   }
   if ((b0 & 0xF8) == 0xF0) {
      return ((b0 & 0x07u) << 18) |
             ((static_cast<unsigned char>(text[1]) & 0x3Fu) << 12) |
             ((static_cast<unsigned char>(text[2]) & 0x3Fu) << 6) |
             (static_cast<unsigned char>(text[3]) & 0x3Fu);
   }
   return 0;
}

void push_key_event(CoreThread &core, SDL_Keycode key, bool down, SDL_Keymod mod)
{
   // UTF-32 characters arrive via SDL_EVENT_TEXT_INPUT (no duplicate keycode chars).
   // Physical keys use a single input path so callback-based cores never see
   // one press both as a keyboard event and as a RetroPad button.
   core.push_input(make_physical_key_event(
       key, down, mod, HostEnvironment::instance().has_keyboard_callback()));
}

void push_text_input(CoreThread &core, const char *utf8, SDL_Keymod mod)
{
   const uint32_t character = decode_utf8(utf8);
   if (character == 0) {
      return;
   }
   const uint16_t modifiers = sdl_modifiers_to_retro(mod);
   InputEvent down;
   down.character = character;
   down.modifiers = modifiers;
   down.down = true;
   core.push_input(down);
   InputEvent up = down;
   up.down = false;
   core.push_input(up);
}

void push_pointer_event(CoreThread &core, float px, float py, bool down)
{
   const float w = g_app.viewport.w > 0.0f ? g_app.viewport.w : 1.0f;
   const float h = g_app.viewport.h > 0.0f ? g_app.viewport.h : 1.0f;
   const float nx = (px - g_app.viewport.x) / w * 2.0f - 1.0f;
   const float ny = (py - g_app.viewport.y) / h * 2.0f - 1.0f;
   auto clamp16 = [](float v) -> int16_t {
      const float scaled = v * 32767.0f;
      if (scaled > 32767.0f) return 32767;
      if (scaled < -32768.0f) return -32768;
      return static_cast<int16_t>(scaled);
   };
   InputEvent event;
   event.pointer_event = true;
   event.pointer_x = clamp16(nx);
   event.pointer_y = clamp16(ny);
   event.pointer_down = down;
   core.push_input(event);
}

std::string path_to_utf8(const std::filesystem::path &path)
{
   const std::u8string u8 = path.u8string();
   return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
}

// libretro cores commonly implement POSIX-style mkdir_p; forward slashes avoid
// mixed-separator failures on Windows.
std::string to_libretro_path(const std::filesystem::path &path)
{
   std::string out = path_to_utf8(path);
   std::replace(out.begin(), out.end(), '\\', '/');
   std::string cleaned;
   cleaned.reserve(out.size());
   for (char c : out) {
      if (c == '/' && !cleaned.empty() && cleaned.back() == '/') {
         continue;
      }
      cleaned.push_back(c);
   }
   return cleaned;
}

std::string core_id_from_path(const std::filesystem::path &core_path)
{
   const std::u8string u8 = core_path.stem().u8string();
   std::string stem(reinterpret_cast<const char *>(u8.data()), u8.size());
   const std::string suffix = "_libretro";
   if (stem.size() > suffix.size() &&
       stem.compare(stem.size() - suffix.size(), suffix.size(), suffix) == 0) {
      stem.erase(stem.size() - suffix.size());
   }
   return stem;
}

std::filesystem::path path_from_utf8(const std::string &text)
{
   return std::filesystem::path(
       std::u8string(reinterpret_cast<const char8_t *>(text.data()), text.size()));
}

SDL_PixelFormat texture_format(enum retro_pixel_format fmt)
{
   switch (fmt) {
   case RETRO_PIXEL_FORMAT_XRGB8888: return SDL_PIXELFORMAT_XRGB8888;
   case RETRO_PIXEL_FORMAT_RGB565: return SDL_PIXELFORMAT_RGB565;
   case RETRO_PIXEL_FORMAT_0RGB1555:
   default: return SDL_PIXELFORMAT_XRGB1555;
   }
}

bool ensure_texture(SDL_Renderer *renderer, unsigned width, unsigned height,
                    enum retro_pixel_format fmt)
{
   if (g_app.texture != nullptr && g_app.frame_width == width &&
       g_app.frame_height == height && g_app.pixel_format == fmt) {
      return true;
   }
   if (g_app.texture != nullptr) {
      SDL_DestroyTexture(g_app.texture);
      g_app.texture = nullptr;
   }
   SDL_Texture *tex = SDL_CreateTexture(renderer, texture_format(fmt),
                                        SDL_TEXTUREACCESS_STREAMING,
                                        static_cast<int>(width), static_cast<int>(height));
   if (tex == nullptr) {
      std::cerr << "SDL_CreateTexture failed: " << SDL_GetError() << '\n';
      return false;
   }
   SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
   SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
   g_app.texture = tex;
   g_app.frame_width = width;
   g_app.frame_height = height;
   g_app.pixel_format = fmt;
   return true;
}

void shutdown_audio()
{
   if (g_app.audio_device != 0) {
      SDL_CloseAudioDevice(g_app.audio_device);
      g_app.audio_device = 0;
   }
   if (g_app.audio_stream != nullptr) {
      SDL_DestroyAudioStream(g_app.audio_stream);
      g_app.audio_stream = nullptr;
   }
   g_app.audio_sample_rate = 0;
}

// T2.4: drop buffered audio and silence output while backgrounded. On Android
// SDL's AAudio backend pauses/resumes the device by itself while
// SDL_HINT_ANDROID_BLOCK_ON_PAUSE is enabled, so only the SDL stream buffer is
// cleared there; on desktop pause/resume the logical device explicitly.
void pause_audio_output()
{
   if (g_app.audio_stream != nullptr) {
      SDL_ClearAudioStream(g_app.audio_stream);
   }
#ifndef __ANDROID__
   if (g_app.audio_device != 0) {
      SDL_PauseAudioDevice(g_app.audio_device);
   }
#endif
}

void resume_audio_output()
{
#ifndef __ANDROID__
   if (g_app.audio_device != 0) {
      SDL_ResumeAudioDevice(g_app.audio_device);
   }
#endif
   if (g_app.audio_stream != nullptr) {
      SDL_ClearAudioStream(g_app.audio_stream);
   }
}

bool setup_audio(int sample_rate)
{
   if (sample_rate <= 0) {
      sample_rate = 22050;
   }
   if (g_app.audio_stream != nullptr && g_app.audio_sample_rate == sample_rate) {
      return true;
   }
   shutdown_audio();
   SDL_AudioSpec src_spec{SDL_AUDIO_S16, 2, sample_rate};
   // Open the device in its native format (on Android AAudio this is usually
   // float32 @ 48000 Hz) and let the bound SDL_AudioStream do the conversion
   // directly, instead of forcing S16/48000 onto the device and converting in
   // the audio thread (T2.4 low-latency path).
   SDL_AudioSpec dst_spec{SDL_AUDIO_S16, 2, 48000};
   SDL_AudioSpec preferred{};
   if (SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &preferred, nullptr)) {
      dst_spec = preferred;
   }
   g_app.audio_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &dst_spec);
   if (g_app.audio_device != 0) {
      SDL_AudioSpec device_spec{};
      if (SDL_GetAudioDeviceFormat(g_app.audio_device, &device_spec, nullptr)) {
         dst_spec = device_spec;
      }
   }
   g_app.audio_stream = SDL_CreateAudioStream(&src_spec, &dst_spec);
   if (g_app.audio_stream == nullptr || g_app.audio_device == 0) {
      std::cerr << "Audio output disabled: " << SDL_GetError() << '\n';
      shutdown_audio();
      return false;
   }
   SDL_AudioStream *streams[1] = {g_app.audio_stream};
   SDL_BindAudioStreams(g_app.audio_device, streams, 1);
   SDL_ResumeAudioDevice(g_app.audio_device);
   g_app.audio_sample_rate = sample_rate;
   g_ui_log_queue.push("[audio] driver=" +
                           std::string(SDL_GetCurrentAudioDriver() != nullptr
                                           ? SDL_GetCurrentAudioDriver()
                                           : "unknown") +
                           " src=" + std::to_string(sample_rate) + "Hz s16/stereo dst=" +
                           std::to_string(static_cast<int>(dst_spec.freq)) + "Hz " +
                           SDL_GetAudioFormatName(dst_spec.format) + "/" +
                           std::to_string(static_cast<int>(dst_spec.channels)) + "ch" +
                           " low_latency=" +
                           (SDL_GetHintBoolean(SDL_HINT_ANDROID_LOW_LATENCY_AUDIO, true)
                                ? "1"
                                : "0"),
                       true);
   return true;
}

std::filesystem::path resolve_core(const std::string &spec,
                                   const std::vector<CoreInfo> &cores)
{
   const std::filesystem::path direct(spec);
   if (std::filesystem::is_regular_file(direct)) {
      return direct;
   }
   for (const auto &info : cores) {
      if (info.id == spec || info.display_name == spec) {
         return info.library_path;
      }
   }
   return {};
}

std::pair<int, int> game_base_size()
{
   if (g_app.frame_width > 0 && g_app.frame_height > 0) {
      return {static_cast<int>(g_app.frame_width), static_cast<int>(g_app.frame_height)};
   }
   const auto &g = g_started.av_info.geometry;
   return {g.base_width > 0 ? static_cast<int>(g.base_width) : 240,
           g.base_height > 0 ? static_cast<int>(g.base_height) : 320};
}

void place_window_in_work_area(SDL_Window *window);

// Pixels available to the window's client area when choosing an auto scale.
// On Android (and desktop fullscreen) the window itself is the screen; on a
// desktop windowed run use the display work area minus window decorations so
// the auto-sized window is not pushed under the taskbar or off-screen.
std::pair<int, int> auto_scale_available_area(SDL_Window *window)
{
   int avail_w = 0;
   int avail_h = 0;
#ifdef __ANDROID__
   SDL_GetWindowSize(window, &avail_w, &avail_h);
#else
   if (g_app.fullscreen) {
      SDL_GetWindowSize(window, &avail_w, &avail_h);
   } else {
      SDL_DisplayID display = SDL_GetDisplayForWindow(window);
      if (display == 0) {
         display = SDL_GetPrimaryDisplay();
      }
      SDL_Rect usable{};
      if (SDL_GetDisplayUsableBounds(display, &usable)) {
         int top = 0, left = 0, bottom = 0, right = 0;
         SDL_GetWindowBordersSize(window, &top, &left, &bottom, &right);
         avail_w = usable.w - (left + right);
         avail_h = usable.h - (top + bottom);
      }
   }
#endif
   if (avail_w <= 0 || avail_h <= 0) {
      SDL_GetWindowSize(window, &avail_w, &avail_h);
   }
   return {avail_w, avail_h};
}

int resolve_effective_scale(int area_w, int area_h, int base_w, int base_h)
{
   if (!is_auto_game_scale(g_app.game_scale)) {
      return std::max(1, g_app.game_scale);
   }
   return compute_auto_scale(area_w, area_h, base_w, base_h, g_app.keypad_visible,
                             g_app.keypad_preset);
}

void apply_window_size(SDL_Window *window)
{
   if (window == nullptr) {
      return;
   }
   const auto [base_w, base_h] = game_base_size();
   int scale = std::max(1, g_app.game_scale);
   if (is_auto_game_scale(g_app.game_scale)) {
      const auto [avail_w, avail_h] = auto_scale_available_area(window);
      scale = resolve_effective_scale(avail_w, avail_h, base_w, base_h);
   }
   g_app.effective_scale = scale;
   const auto [win_w, win_h] = compute_window_size(
       base_w, base_h, scale, g_app.keypad_visible, g_app.keypad_preset);
   int current_w = 0, current_h = 0;
   SDL_GetWindowSize(window, &current_w, &current_h);
   if (current_w != win_w || current_h != win_h) {
      SDL_SetWindowSize(window, win_w, win_h);
      g_ui_log_queue.push("[layout] game=" + std::to_string(base_w * scale) +
                              'x' + std::to_string(base_h * scale) +
                              " window=" + std::to_string(win_w) + 'x' +
                              std::to_string(win_h) + " (shell extra=" +
                              std::to_string(win_h - base_h * scale) + "px" +
                              (is_auto_game_scale(g_app.game_scale)
                                   ? ", scale=auto"
                                   : std::string()) +
                              ')',
                          true);
   }
   place_window_in_work_area(window);
}

// Respect the OS work area (e.g. a top taskbar on Windows): usable bounds
// exclude the taskbar, unlike full display bounds.
void place_window_in_work_area(SDL_Window *window)
{
   if (window == nullptr) {
      return;
   }
   SDL_DisplayID display = SDL_GetDisplayForWindow(window);
   if (display == 0) {
      display = SDL_GetPrimaryDisplay();
   }
   SDL_Rect usable{};
   if (!SDL_GetDisplayUsableBounds(display, &usable)) {
      return;
   }
   int win_w = 0;
   int win_h = 0;
   SDL_GetWindowSize(window, &win_w, &win_h);
   const int x = usable.x + std::max(0, (usable.w - win_w) / 2);
   const int y = usable.y + std::max(0, (usable.h - win_h) / 2);
   SDL_SetWindowPosition(window, x, y);
   g_ui_log_queue.push(
       "[window] usable=" + std::to_string(usable.x) + ',' + std::to_string(usable.y) +
           ' ' + std::to_string(usable.w) + 'x' + std::to_string(usable.h) +
           " pos=" + std::to_string(x) + ',' + std::to_string(y),
       true);
}

void update_layout(int win_w, int win_h)
{
   const auto [base_w, base_h] = game_base_size();
   const int scale = resolve_effective_scale(win_w, win_h, base_w, base_h);
   g_app.effective_scale = scale;
   const auto result = compute_game_layout(win_w, win_h, base_w, base_h, scale,
                                           g_app.keypad_visible, g_app.keypad_preset);
   g_app.viewport = {result.viewport.x, result.viewport.y,
                     result.viewport.w, result.viewport.h};
   g_app.keypad_area = {result.keypad_area.x, result.keypad_area.y,
                        result.keypad_area.w, result.keypad_area.h};
   g_app.keypad_layout = make_keypad_layout(g_app.keypad_preset,
                                            result.keypad_on_side);
}

// Geometry-only hit test (no drawing): used to keep pointer events that land on
// the virtual keypad away from the core's RETRO_DEVICE_POINTER path. The keypad
// itself is rendered/interacted with by ImGui (KeypadUi.cpp).
bool point_in_keypad(float px, float py)
{
   const auto &area = g_app.keypad_area;
   if (area.w <= 0.0f || area.h <= 0.0f ||
       px < area.x || px > area.x + area.w || py < area.y || py > area.y + area.h) {
      return false;
   }
   return hit_test_keypad(g_app.keypad_layout,
                          (px - area.x) / area.w, (py - area.y) / area.h).has_value();
}

std::vector<CoreInfo> g_cores;
GameLibraryData g_library;
std::filesystem::path g_library_path;
OverlayMenu g_menu;
LibraryUi g_library_ui;
bool g_library_open = true;

std::vector<MenuRow> build_ingame_rows(const GameConfig &config)
{
   std::vector<MenuRow> rows;
   rows.push_back({"Resume game", "resume"});
   rows.push_back({std::string("Virtual keypad: ") +
                       (g_app.keypad_visible ? "ON" : "OFF"),
                   "toggle_keypad"});
   rows.push_back({"Keypad preset: " + g_app.keypad_preset, "preset"});
   rows.push_back({std::string("Virtual key mapping: ") +
                       (g_app.keypad_mode == KeypadMode::Keyboard ? "Keyboard" : "RetroPad"),
                   "mode"});
   if (g_started.serialize_size > 0) {
      rows.push_back({"Save State", "save_state"});
      rows.push_back({"Load State", "load_state"});
   }
   if (g_started.save_ram_size > 0) {
      rows.push_back({"Backup SAVE_RAM", "flush_sram"});
   }
   const auto &env = HostEnvironment::instance();
   const auto &defs = env.option_definitions();
   for (size_t i = 0; i < defs.size(); ++i) {
      rows.push_back({defs[i].desc + ": " + env.get_option(defs[i].key),
                      "option:" + std::to_string(i)});
   }
   rows.push_back({"Back to Library", "return_to_library"});
   rows.push_back({"Exit Fonetro", "exit_app"});
   (void)config;
   return rows;
}

void usage(const char *prog)
{
   std::cout << "Usage: " << prog
             << " --core <path|core-id> --content <file> [--cores-dir <dir>] [--data <dir>]\n"
             << "       " << prog << " --cores-dir <dir> [--content-dir <dir>] [--list-cores]\n"
             << "Options: --library <file> library index file (default <data>/library.json)\n"
             << "         --font <file> CJK TrueType/OpenType font (default: bundled/system)\n"
             << "         --covers-dir <dir> cover images directory (default <data>/covers)\n"
             << "         --scale <auto|N> game scale: auto-fit (default) or fixed N (shell is extra)\n"
             << "         --core-log <debug|info|warn|error|off> minimum core log level"
                " (default error)\n"
             << "         --no-input-log suppress [input] lines showing converted libretro values\n"
             << "         --perf-log print [perf] fps summaries while a game is running\n"
             << "Host keys: Esc menu/back | F5 library/exit | F6 menu | F7 pause | F8 keypad"
                " | F9 preset | F10 key map | F11 fullscreen | F12 fast-forward\n";
}

// Copies a bundled asset (or plain file) into the writable data dir. Returns
// true when a copy was actually performed.
bool copy_bundled_file(const std::string &source, const std::filesystem::path &destination)
{
   SDL_IOStream *io = SDL_IOFromFile(source.c_str(), "rb");
   if (io == nullptr) {
      return false;
   }
   const Sint64 size = SDL_GetIOSize(io);
   std::error_code ec;
   if (size > 0 && std::filesystem::is_regular_file(destination, ec) &&
       std::filesystem::file_size(destination, ec) == static_cast<uintmax_t>(size)) {
      SDL_CloseIO(io);
      return false; // already seeded with the same content size
   }
   if (size <= 0) {
      SDL_CloseIO(io);
      return false;
   }
   std::filesystem::create_directories(destination.parent_path(), ec);
   std::ofstream out(destination, std::ios::binary | std::ios::trunc);
   if (!out) {
      SDL_CloseIO(io);
      return false;
   }
   std::vector<char> buffer(64 * 1024);
   uint64_t total = 0;
   bool ok = true;
   for (;;) {
      const size_t n = SDL_ReadIO(io, buffer.data(), buffer.size());
      if (n == 0) {
         break;
      }
      out.write(buffer.data(), static_cast<std::streamsize>(n));
      if (!out) {
         ok = false;
         break;
      }
      total += n;
   }
   SDL_CloseIO(io);
   out.close();
   if (!ok || total != static_cast<uint64_t>(size)) {
      std::filesystem::remove(destination, ec);
      return false;
   }
   return true;
}

// Bundled cores may need runtime files under <data>/system/<core-id>/.
// Seed them from APK assets (Android) or assets/ next to the executable /
// source tree (desktop) so a fresh install can run MRP games without manual
// copying. Existing files are left untouched unless their size differs.
void seed_bundled_system_assets(const std::filesystem::path &data_dir)
{
   const char *const kAssets[] = {
       "embed_mrp/cfunction.ext",
       "embed_mrp/mythroad/system/gb16.uc2",
   };
   std::vector<std::filesystem::path> roots;
#ifdef __ANDROID__
   roots.emplace_back(); // relative path resolves through SDL -> APK assets
#endif
   if (const char *base_ptr = SDL_GetBasePath(); base_ptr != nullptr) {
      const std::filesystem::path base(base_ptr);
      roots.push_back(base / "assets");
      roots.push_back(base / ".." / "assets");
      roots.push_back(base / ".." / ".." / "assets");
   }
   std::error_code ec;
   const std::filesystem::path cwd = std::filesystem::current_path(ec);
   if (!cwd.empty()) {
      roots.push_back(cwd / "assets");
   }
#ifdef FONETRO_SOURCE_DIR
   roots.push_back(std::filesystem::path(FONETRO_SOURCE_DIR) / "assets");
#endif
   for (const char *asset : kAssets) {
      const std::filesystem::path destination = data_dir / "system" / path_from_utf8(asset);
      bool seeded = false;
      for (const auto &root : roots) {
         const std::string source =
             root.empty() ? std::string(asset)
                          : to_libretro_path(root / path_from_utf8(asset));
         if (copy_bundled_file(source, destination)) {
            std::cout << "[bundled] seeded " << to_libretro_path(destination) << '\n';
            seeded = true;
            break;
         }
         // Already present with matching size: nothing to do.
         if (std::filesystem::is_regular_file(destination, ec)) {
            seeded = true;
            break;
         }
      }
      if (!seeded) {
         std::cerr << "[bundled] missing runtime asset: " << asset << '\n';
      }
   }
}

} // namespace

int main(int argc, char **argv)
{
   std::string core_spec;
   std::filesystem::path content_path;
   std::filesystem::path data_dir = "data";
   std::filesystem::path cores_dir = "cores";
   std::filesystem::path content_dir = data_dir / "imported";
   bool content_dir_explicit = false;
   std::filesystem::path library_path;
   bool list_cores = false;
   bool input_log = true;
   bool perf_log = false;
   int auto_frames = 0;
   int game_scale = kAutoGameScale;
   // embed_mrp emits INFO/WARN lines for every syscall; default to ERROR so the
   // console (and UI-thread log drain) is quiet unless something is wrong.
   int core_log_min = 3; // retro_log_level: 0 debug, 1 info, 2 warn, 3 error
   std::string font_arg;
   std::string covers_dir_arg;
   for (int i = 1; i < argc; ++i) {
      const std::string arg = argv[i];
      if (arg == "--core" && i + 1 < argc) {
         core_spec = argv[++i];
      } else if (arg == "--content" && i + 1 < argc) {
         content_path = argv[++i];
      } else if (arg == "--data" && i + 1 < argc) {
         data_dir = argv[++i];
      } else if (arg == "--cores-dir" && i + 1 < argc) {
         cores_dir = argv[++i];
      } else if (arg == "--content-dir" && i + 1 < argc) {
         content_dir = argv[++i];
         content_dir_explicit = true;
      } else if (arg == "--library" && i + 1 < argc) {
         library_path = argv[++i];
      } else if (arg == "--frames" && i + 1 < argc) {
         auto_frames = std::max(0, std::stoi(argv[++i]));
      } else if (arg == "--scale" && i + 1 < argc) {
         const std::string value = argv[++i];
         game_scale = (value == "auto" || value == "AUTO" || value == "0")
                          ? kAutoGameScale
                          : std::clamp(std::stoi(value), 1, 8);
      } else if (arg == "--font" && i + 1 < argc) {
         font_arg = argv[++i];
      } else if (arg == "--covers-dir" && i + 1 < argc) {
         covers_dir_arg = argv[++i];
      } else if (arg == "--core-log" && i + 1 < argc) {
         const std::string level = argv[++i];
         if (level == "debug") core_log_min = 0;
         else if (level == "info") core_log_min = 1;
         else if (level == "warn") core_log_min = 2;
         else if (level == "error") core_log_min = 3;
         else if (level == "off") core_log_min = 99;
      } else if (arg == "--no-input-log") {
         input_log = false;
      } else if (arg == "--perf-log") {
         perf_log = true;
      } else if (arg == "--list-cores") {
         list_cores = true;
      } else if (arg == "--help" || arg == "-h") {
         usage(argv[0]);
         return 0;
      }
   }
   g_cores = discover_cores({cores_dir}, {data_dir / "core-info"});
   if (list_cores) {
      std::cout << "Discovered " << g_cores.size() << " core(s) in '"
                << path_to_utf8(cores_dir) << "':\n";
      for (const auto &core : g_cores) {
         std::cout << "  id=" << core.id
                   << " name=" << core.display_name
                   << " extensions=" << core.supported_extensions
                   << " info=" << (core.info_path ? "yes" : "no") << '\n';
      }
      return 0;
   }

   std::filesystem::path core_path = resolve_core(core_spec, g_cores);
   if (!core_spec.empty() && core_path.empty()) {
      std::cerr << "Core not found: " << core_spec << '\n';
      usage(argv[0]);
      return 2;
   }
   if (!content_dir_explicit) {
      content_dir = data_dir / "imported";
   }
   if (library_path.empty()) {
      library_path = data_dir / "library.json";
   }
   g_library_path = library_path;
   std::string library_error;
   if (!GameLibrary::load(g_library_path, g_library, library_error)) {
      // Keep a corrupt file around for inspection; a fresh scan rebuilds entries.
      std::error_code backup_ec;
      std::filesystem::path backup = g_library_path;
      backup += ".bak";
      std::filesystem::rename(g_library_path, backup, backup_ec);
      std::cerr << "Library load failed: " << library_error << '\n';
      g_ui_log_queue.push("Library load failed: " + library_error, true);
      g_library = GameLibraryData{};
   }
   const std::string content_dir_utf8 = path_to_utf8(content_dir);
   const bool has_content_source = std::any_of(
       g_library.sources.begin(), g_library.sources.end(), [&](const LibrarySource &source) {
          return source.type == GameSource::Directory && source.location == content_dir_utf8;
       });
   if (!has_content_source) {
      g_library.sources.push_back(LibrarySource{GameSource::Directory, content_dir_utf8});
   }
   for (const LibrarySource &source : g_library.sources) {
      if (source.type == GameSource::Directory) {
         GameLibrary::sync_directory(g_library, source, g_cores);
      }
   }
   if (!GameLibrary::save(g_library_path, g_library, library_error)) {
      std::cerr << "Library save failed: " << library_error << '\n';
      g_ui_log_queue.push("Library save failed: " + library_error, true);
   }
   const std::filesystem::path config_dir = data_dir / "config";
   std::string initial_core_tab;
   if (!core_spec.empty()) {
      for (const auto &core : g_cores) {
         if (core.id == core_spec || path_to_utf8(core.library_path) == core_spec) {
            initial_core_tab = core.id;
            break;
         }
      }
   }

   // T2.4: request AAudio's low-latency performance mode (default on, set
   // explicitly so tooling/hints cannot silently disable it) and keep SDL's
   // blocking pause behavior so the UI thread sleeps in the event pump while
   // backgrounded (zero CPU; lifecycle events still arrive via event watch).
   SDL_SetHint(SDL_HINT_ANDROID_LOW_LATENCY_AUDIO, "1");
   SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "1");
   if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD)) {
      std::cerr << "SDL_Init failed: " << SDL_GetError() << '\n';
      return 1;
   }
   seed_bundled_system_assets(data_dir);
   g_app.game_scale = game_scale;
   SDL_Window *window = SDL_CreateWindow("Fonetro", 960, 1280,
                                         SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
   apply_window_size(window); // game at 2x native + extra shell height
   SDL_Renderer *renderer = window != nullptr
                                ? SDL_CreateRenderer(window, nullptr)
                                : nullptr;
   if (renderer != nullptr) {
      // No vsync lock on the UI renderer: event polling stays responsive (~2ms)
      // while the core thread paces frames at the core's own fps.
      SDL_SetRenderVSync(renderer, 0);
   }
   if (window == nullptr || renderer == nullptr) {
      std::cerr << "SDL video init failed: " << SDL_GetError() << '\n';
      if (renderer != nullptr) SDL_DestroyRenderer(renderer);
      if (window != nullptr) SDL_DestroyWindow(window);
      SDL_Quit();
      return 1;
   }
   // T5.3/T5.4 UI layer: Dear ImGui over the existing SDL3 window + renderer.
   // ImGui's SDL3 backend drives SDL text input / IME only while a text field
   // is active (no unconditional SDL_StartTextInput, important on Android).
   std::vector<std::string> extra_font_dirs;
   extra_font_dirs.push_back(path_to_utf8(data_dir / "fonts"));
   extra_font_dirs.push_back(path_to_utf8(data_dir / "assets" / "fonts"));
   UiLayer ui_layer;
   if (!ui_layer.init(window, renderer, font_arg, extra_font_dirs)) {
      std::cerr << "ImGui init failed\n";
      SDL_DestroyRenderer(renderer);
      SDL_DestroyWindow(window);
      SDL_Quit();
      return 1;
   }
   const std::string covers_dir =
       covers_dir_arg.empty() ? path_to_utf8(data_dir / "covers") : covers_dir_arg;
   CoverResolver cover_resolver(path_from_utf8(covers_dir));
   CoverCache cover_cache;
   write_host_log(std::string("[ui] Dear ImGui ") + IMGUI_VERSION + " font=" +
                  (ui_layer.cjk_font_loaded()
                       ? ui_layer.font_path()
                       : std::string("default (no CJK font found; pass --font)")) +
                  " covers=" + covers_dir);

   HostEnvironment &env = HostEnvironment::instance();
   env.set_log_sink([core_log_min](enum retro_log_level level, const std::string &message) {
      if (static_cast<int>(level) < core_log_min) {
         return;
      }
      // Cores may log from internal threads (§3.1): enqueue without blocking.
      g_ui_log_queue.push("[core:" + std::to_string(static_cast<unsigned>(level)) +
                              "] " + message,
                          true);
   });
   env.set_message_sink([](const std::string &message) {
      g_ui_log_queue.push("[message] " + message, true);
   });
   if (input_log) {
      env.set_input_log_sink([](const std::string &line) {
         g_ui_log_queue.push("[input] " + line, true);
      });
   }

   CoreThread core; // owns the dedicated core thread and installs all libretro callbacks
   std::string active_core_id;
   std::string active_content_hash;
   std::filesystem::path active_core_path;
   std::filesystem::path active_content_path;
   GameConfig active_config;
   bool session_active = false;
   std::filesystem::path state_file;
   std::filesystem::path active_save_dir;

   auto save_active_config = [&]() {
      if (!session_active) return;
      active_config.keypad_preset = g_app.keypad_preset;
      active_config.keypad_visible = g_app.keypad_visible;
      active_config.keypad_mode = g_app.keypad_mode;
      for (const auto &def : env.option_definitions()) {
         active_config.core_options[def.key] = env.get_option(def.key);
      }
      GameLibrary::save_config(config_dir, active_core_id, active_content_hash, active_config);
   };

   auto launch_session = [&](const std::filesystem::path &core_lib,
                             const std::filesystem::path &game_path,
                             const std::string &core_id, std::string &error) -> bool {
      save_active_config();
      active_core_id = core_id;
      active_core_path = core_lib;
      active_content_path = game_path;
      active_content_hash = GameLibrary::hash_content(game_path);
      active_save_dir = data_dir / "cores" / core_id / "saves" / active_content_hash;
      const bool has_saved_config =
          std::filesystem::exists(config_dir / core_id / (active_content_hash + ".cfg"));
      active_config = GameLibrary::load_config(config_dir, core_id, active_content_hash);
      SessionConfig cfg;
      cfg.core_path = core_lib;
      cfg.content_path = to_libretro_path(game_path);
      cfg.paths = HostPaths{
         to_libretro_path(data_dir / "cores" / core_id / "saves" / active_content_hash),
         to_libretro_path(data_dir / "system" / core_id),
         to_libretro_path(data_dir / "assets" / core_id),
      };
      // Core options are applied before retro_load_game(): legacy SET_VARIABLES
      // cores (SharpME) read them only during load, and runtime-updatable cores
      // still observe changes via GET_VARIABLE_UPDATE.
      cfg.core_options = active_config.core_options;
      if (!core.load_and_wait(cfg, g_started, error)) {
         return false;
      }
      session_active = true;
      // A polling-only core (no SET_KEYBOARD_CALLBACK, e.g. SharpME with its
      // default sharpme_keyboard=disabled) ignores RETRO_DEVICE_KEYBOARD, so a
      // fresh game defaults the virtual keypad to RetroPad buttons.
      if (!has_saved_config && !env.has_keyboard_callback()) {
         active_config.keypad_mode = KeypadMode::RetroPad;
      }
      g_app.keypad_preset = active_config.keypad_preset;
      g_app.keypad_visible = active_config.keypad_visible;
      g_app.keypad_mode = active_config.keypad_mode;
      setup_audio(static_cast<int>(g_started.av_info.timing.sample_rate));
      g_app.aspect_ratio = g_started.av_info.geometry.aspect_ratio;
      state_file = GameLibrary::state_path(
          std::filesystem::path(cfg.paths.save_dir), active_content_hash);
      apply_window_size(window);
      int w = 0, h = 0;
      SDL_GetWindowSize(window, &w, &h);
      update_layout(w, h);
      if (GameEntry *entry = g_library.find_by_content_hash(active_content_hash)) {
         entry->last_played_at = static_cast<int64_t>(std::time(nullptr));
         std::string library_err;
         if (!GameLibrary::save(g_library_path, g_library, library_err)) {
            g_ui_log_queue.push("Library save failed: " + library_err, true);
         }
      }
      return true;
   };

   bool running = true;

   auto refresh_ingame_menu = [&]() {
      clear_keypad_physical_feedback();
      g_menu.open(MenuScreen::InGame, build_ingame_rows(active_config));
   };
   auto rescan_library = [&]() {
      for (const LibrarySource &source : g_library.sources) {
         if (source.type == GameSource::Directory) {
            GameLibrary::sync_directory(g_library, source, g_cores);
         }
      }
      std::string library_err;
      if (!GameLibrary::save(g_library_path, g_library, library_err)) {
         g_ui_log_queue.push("Library save failed: " + library_err, true);
      }
   };
   auto open_library_menu = [&](const std::string &status = std::string()) {
      save_active_config();
      core.unload();
      session_active = false;
      g_app.paused = false;
      g_app.held_keys.clear();
      g_app.active_virtual_key.reset();
      g_app.pointer_down = false;
      clear_keypad_physical_feedback();
      g_app.frame_width = 0;
      g_app.frame_height = 0;
      g_started = StartedNotification{};
      if (g_app.audio_stream != nullptr) {
         SDL_ClearAudioStream(g_app.audio_stream);
      }
      apply_window_size(window);
      int w = 0, h = 0;
      SDL_GetWindowSize(window, &w, &h);
      update_layout(w, h);
      g_menu.close();
      g_library_open = true;
      g_library_ui.open(g_cores, g_library.games, initial_core_tab);
      initial_core_tab.clear();
      if (!status.empty()) {
         g_library_ui.set_status(status);
      }
   };
   auto apply_menu_action = [&](const std::string &id) {
      if (id.empty()) return;
      if (id == "exit_app") { running = false; return; }
      if (id == "resume") { g_menu.close(); core.set_paused(false); return; }
      if (id == "toggle_keypad") {
         g_app.keypad_visible = !g_app.keypad_visible;
         apply_window_size(window);
         refresh_ingame_menu();
         return;
      }
      if (id == "preset") {
         g_app.keypad_preset = (g_app.keypad_preset == "classic")
                                   ? "smart"
                                   : (g_app.keypad_preset == "smart" ? "compact" : "classic");
         apply_window_size(window);
         refresh_ingame_menu();
         return;
      }
      if (id == "mode") {
         g_app.keypad_mode = (g_app.keypad_mode == KeypadMode::Keyboard)
                                 ? KeypadMode::RetroPad
                                 : KeypadMode::Keyboard;
         refresh_ingame_menu();
         return;
      }
      if (id == "save_state") { core.save_state(state_file); return; }
      if (id == "load_state") { core.load_state(state_file); return; }
      if (id == "flush_sram") { core.flush_sram(); return; }
      if (id.rfind("option:", 0) == 0) {
         const size_t idx = std::stoul(id.substr(7));
         const auto &defs = env.option_definitions();
         if (idx < defs.size() && !defs[idx].values.empty()) {
            const auto &def = defs[idx];
            const std::string cur = env.get_option(def.key);
            const auto it = std::find(def.values.begin(), def.values.end(), cur);
            const size_t next = (it == def.values.end())
                                    ? 0
                                    : (static_cast<size_t>(std::distance(def.values.begin(), it)) + 1) %
                                          def.values.size();
            const std::string next_value = def.values[next];
            // Update HostEnvironment synchronously so the menu, the saved
            // per-game config and a following reload all observe the new value
            // without racing the core-thread command queue.
            env.set_option(def.key, next_value);
            if (env.options_need_reload()) {
               // SharpME-style legacy options are read only in retro_load_game.
               std::string err;
               if (launch_session(active_core_path, active_content_path,
                                  active_core_id, err)) {
                  core.set_paused(true); // menu is still open
                  refresh_ingame_menu();
                  g_menu.set_status("Option applied; session reloaded");
               } else {
                  open_library_menu("RELOAD FAILED: " + err);
               }
               return;
            }
            core.set_option(def.key, next_value); // wake runtime-updatable core
            refresh_ingame_menu();
         }
         return;
      }
      if (id == "return_to_library") { open_library_menu(); }
   };

   auto apply_library_action = [&](const LibraryAction &action) {
      switch (action.type) {
      case LibraryAction::Type::None:
         break;
      case LibraryAction::Type::Launch: {
         if (action.game_index >= g_library.games.size()) {
            break;
         }
         const GameEntry &game = g_library.games[action.game_index];
         if (game.core_id.empty()) {
            g_library_ui.set_status("NO CORE FOR THIS CONTENT");
            break;
         }
         bool found_core = false;
         for (const auto &candidate : g_cores) {
            if (candidate.id != game.core_id) {
               continue;
            }
            found_core = true;
            std::string err;
            if (launch_session(candidate.library_path, path_from_utf8(game.path),
                               candidate.id, err)) {
               g_library_open = false;
               g_menu.close();
            } else {
               g_library_ui.set_status("LOAD FAILED: " + err);
            }
            break;
         }
         if (!found_core) {
            g_library_ui.set_status("CORE NOT FOUND: " + game.core_id);
         }
         break;
      }
      case LibraryAction::Type::Rescan:
#ifdef __ANDROID__
         // T2.2: ADD GAME / RESCAN opens the SAF picker; Kotlin copies the
         // selected streams into files/imported/<hash>/<name> and calls back.
         if (fonetro::android_request_game_import()) {
            g_library_ui.set_status("SELECT GAME FILE(S)");
            break;
         }
#endif
         rescan_library();
         g_library_ui.refresh(g_cores, g_library.games);
         g_library_ui.set_status("RESCANNED: " + std::to_string(g_library.games.size()) +
                                 " GAME(S)");
         break;
      case LibraryAction::Type::ScaleCycle: {
         // Cycle AUTO -> 1X -> 2X -> 3X -> AUTO.
         if (is_auto_game_scale(g_app.game_scale)) {
            g_app.game_scale = 1;
         } else if (g_app.game_scale >= 3) {
            g_app.game_scale = kAutoGameScale;
         } else {
            g_app.game_scale += 1;
         }
         apply_window_size(window);
         int w = 0, h = 0;
         SDL_GetWindowSize(window, &w, &h);
         update_layout(w, h);
         break;
      }
      case LibraryAction::Type::FullscreenToggle:
         g_app.fullscreen = !g_app.fullscreen;
         SDL_SetWindowFullscreen(window, g_app.fullscreen);
         break;
      case LibraryAction::Type::Exit:
         running = false;
         break;
      }
   };

   g_library_open = true;
   if (content_path.empty()) {
      open_library_menu();
   } else {
      std::string error;
      const std::string launch_core_id =
          core_spec.empty() ? core_id_from_library(core_path)
                            : (!initial_core_tab.empty() ? initial_core_tab
                                                         : core_id_from_library(core_path));
      if (launch_session(core_path, content_path, launch_core_id, error)) {
         g_library_open = false;
      } else {
         g_ui_log_queue.push("Core load failed: " + error, true);
         open_library_menu("LOAD FAILED: " + error);
      }
   }

   auto release_virtual_and_pointer = [&]() {
      if (g_app.active_virtual_key.has_value()) {
         auto event = make_virtual_input_event(*g_app.active_virtual_key, false,
                                               g_app.keypad_mode);
         core.push_input(event);
         g_app.active_virtual_key.reset();
      }
      if (g_app.pointer_down) {
         g_app.pointer_down = false;
         push_pointer_event(core, 0.0f, 0.0f, false);
      }
   };

   bool ui_dirty = true; // declared before the lifecycle lambdas capture it
   uint64_t perf_frames = 0;
   uint64_t perf_window_start = SDL_GetTicks();

   // --- T2.4 background lifecycle -------------------------------------------
   // SDL queues WILL/DID_ENTER_BACKGROUND and WILL/DID_ENTER_FOREGROUND, and on
   // Android (default SDL_HINT_ANDROID_BLOCK_ON_PAUSE=1) blocks the event pump
   // right after queuing them. SDL's contract is therefore to handle lifecycle
   // events in an SDL_AddEventWatch callback: it runs synchronously while the
   // event is being queued, before the pump blocks, so the core frame loop is
   // paused, audio is silenced and both save models are on disk before the OS
   // may freeze or kill the app.
   const std::thread::id ui_thread_id = std::this_thread::get_id();

   auto enter_background = [&]() {
      if (g_app.in_background) {
         return; // DID_ENTER_BACKGROUND following WILL_ENTER_BACKGROUND
      }
      g_app.in_background = true;
      release_virtual_and_pointer();
      clear_keypad_physical_feedback();
      g_app.held_keys.clear();
      g_app.resume_on_foreground = false;
      const bool in_game = session_active && !g_library_open;
      bool sram_flushed = true;
      bool core_saves_durable = true;
      if (in_game) {
         g_app.resume_on_foreground = !g_app.paused && !g_menu.visible();
         g_app.paused = true;
         core.set_paused(true); // stop retro_run() while backgrounded
         // Commands are FIFO: when this returns the pause above has been applied
         // (no frame is in flight) and SAVE_RAM is written to <content>.srm.
         sram_flushed = core.flush_sram_and_wait(std::chrono::milliseconds(1500));
         if (!sram_flushed) {
            write_host_log("[lifecycle] SAVE_RAM flush timed out");
         }
         // Core-managed saves (GET_SAVE_DIRECTORY, e.g. SharpME RMS files) are
         // written and closed by the core itself; flush those files to durable
         // storage so they survive the process being killed.
         core_saves_durable = sync_directory_durable(active_save_dir);
         if (!core_saves_durable) {
            write_host_log("[lifecycle] core save directory sync incomplete");
         }
      }
      // Drop audio produced before the pause and silence output.
      core.drain_audio([](const int16_t *, size_t) {});
      pause_audio_output();
      // Log directly (not via g_ui_log_queue): on Android the UI thread blocks
      // in SDL's event pump right after this watch returns, so a queued line
      // would not reach logcat until the app is resumed again.
      write_host_log(
          std::string("[lifecycle] background in_game=") + (in_game ? "1" : "0") +
          " resume_on_foreground=" + (g_app.resume_on_foreground ? "1" : "0") +
          " sram=" + (sram_flushed ? "ok" : "timeout") +
          " core_saves=" + (core_saves_durable ? "ok" : "incomplete"));
   };

   auto leave_background = [&]() {
      if (!g_app.in_background) {
         return; // foreground event without a matching background event
      }
      g_app.in_background = false;
      // The window may have changed while backgrounded; recompute the layout
      // without touching the core session.
      apply_window_size(window);
      int w = 0, h = 0;
      SDL_GetWindowSize(window, &w, &h);
      update_layout(w, h);
      resume_audio_output();
      bool resumed = false;
      if (session_active && !g_library_open && g_app.resume_on_foreground &&
          !g_menu.visible()) {
         g_app.paused = false;
         // CoreThread sets next_frame_ = now on unpause: elapsed background time
         // is never replayed as a burst of frames (no catch-up).
         core.set_paused(false);
         resumed = true;
      }
      g_app.resume_on_foreground = false;
      ui_dirty = true;
      // Start a fresh perf window so the first post-resume summary reflects
      // only newly paced frames (and exposes any catch-up burst immediately).
      perf_frames = 0;
      perf_window_start = SDL_GetTicks();
      write_host_log(std::string("[lifecycle] foreground resumed=") +
                     (resumed ? "1" : "0"));
   };

   struct LifecycleWatch {
      std::thread::id ui_thread;
      std::function<void()> enter;
      std::function<void()> leave;
   } lifecycle_watch{ui_thread_id, enter_background, leave_background};

   auto lifecycle_filter = [](void *userdata, SDL_Event *event) -> bool {
      auto *watch = static_cast<LifecycleWatch *>(userdata);
      // Lifecycle events arrive on the thread that pumps events (the UI
      // thread). Ignore any other thread so SDL/core state stays single-threaded.
      if (std::this_thread::get_id() != watch->ui_thread) {
         return true;
      }
      switch (event->type) {
      case SDL_EVENT_WILL_ENTER_BACKGROUND:
      case SDL_EVENT_DID_ENTER_BACKGROUND:
         watch->enter();
         break;
      case SDL_EVENT_WILL_ENTER_FOREGROUND:
      case SDL_EVENT_DID_ENTER_FOREGROUND:
         watch->leave();
         break;
      default:
         break;
      }
      return true;
   };
   SDL_AddEventWatch(lifecycle_filter, &lifecycle_watch);

   uint64_t rendered_frames = 0;
   uint32_t last_keypad_feedback = 0;
   uint64_t last_keypad_feedback_render = 0;
   VideoFrame frame; // reused so pop_video() can recycle its pixel buffer
   while (running) {
      // Event-driven library UI: idle screen sleeps in SDL_WaitEventTimeout
      // (500ms); only the blinking search caret wakes us at ~10Hz. In-game the
      // core paces frames so keep the short timeout for input latency.
      int wait_ms = 2;
      if (g_library_open && auto_frames == 0) {
         if (ui_dirty || ui_layer.has_pending_input()) wait_ms = 0;
         else if (ui_layer.wants_text_input()) wait_ms = 100;
         else wait_ms = 500;
      }
      SDL_Event event;
      const bool got_event = SDL_WaitEventTimeout(&event, wait_ms);
      if (got_event) {
         do {
            ui_dirty = true;
            ui_layer.process_event(event);
            if (event.type == SDL_EVENT_QUIT) {
               running = false;
            } else if (event.type == SDL_EVENT_KEY_DOWN) {
               if (g_library_open) {
                  continue; // ImGui + LibraryUi::render handle all library keys
               }
               if (g_menu.visible()) {
                  if ((event.key.key == SDLK_F5 || event.key.key == SDLK_ESCAPE) &&
                      !event.key.repeat) {
                     g_menu.close();
                     core.set_paused(false);
                  }
                  continue; // overlay menu handles Up/Down/Enter/click in render
               }
               // Esc is a host key in game: open the in-game menu (and pause).
               if (event.key.key == SDLK_ESCAPE && !event.key.repeat) {
                  core.set_paused(true);
                  refresh_ingame_menu();
                  continue;
               }
               // All host control keys live in the F-key region and are consumed
               // here: they are never forwarded to the core as game input.
               if (event.key.key >= SDLK_F5 && event.key.key <= SDLK_F12 &&
                   !event.key.repeat) {
                  switch (event.key.key) {
                  case SDLK_F5:
                     open_library_menu();
                     break;
                  case SDLK_F6:
                     core.set_paused(true);
                     refresh_ingame_menu();
                     break;
                  case SDLK_F7:
                     g_app.paused = !g_app.paused;
                     core.set_paused(g_app.paused);
                     if (g_app.paused) {
                        g_app.held_keys.clear();
                        g_app.pointer_down = false;
                        g_app.active_virtual_key.reset();
                        clear_keypad_physical_feedback();
                        if (g_app.audio_stream != nullptr) {
                           SDL_ClearAudioStream(g_app.audio_stream);
                        }
                     }
                     break;
                  case SDLK_F8: {
                     g_app.keypad_visible = !g_app.keypad_visible;
                     apply_window_size(window);
                     int w = 0, h = 0;
                     SDL_GetWindowSize(window, &w, &h);
                     update_layout(w, h);
                     break;
                  }
                  case SDLK_F9: {
                     g_app.keypad_preset = (g_app.keypad_preset == "classic")
                                               ? "smart"
                                               : (g_app.keypad_preset == "smart"
                                                      ? "compact"
                                                      : "classic");
                     apply_window_size(window);
                     int w = 0, h = 0;
                     SDL_GetWindowSize(window, &w, &h);
                     update_layout(w, h);
                     break;
                  }
                  case SDLK_F10:
                     g_app.keypad_mode = (g_app.keypad_mode == KeypadMode::Keyboard)
                                             ? KeypadMode::RetroPad
                                             : KeypadMode::Keyboard;
                     g_app.active_virtual_key.reset();
                     break;
                  case SDLK_F11:
                     g_app.fullscreen = !g_app.fullscreen;
                     SDL_SetWindowFullscreen(window, g_app.fullscreen);
                     break;
                  case SDLK_F12:
                     core.set_fast_forward(true);
                     if (g_app.audio_stream != nullptr) {
                        SDL_ClearAudioStream(g_app.audio_stream);
                     }
                     break;
                  default: break;
                  }
                  continue;
               }
               // While paused, game input is dropped (not queued for replay).
               if (g_app.paused) {
                  continue;
               }
               // OS auto-repeat is not a new physical key-down; libretro keyboard
               // events represent press/release edges only.
               if (event.key.repeat) {
                  continue;
               }
               g_app.held_keys.insert(event.key.key);
               note_keypad_physical_key(event.key.key, true);
               push_key_event(core, event.key.key, true, SDL_GetModState());
            } else if (event.type == SDL_EVENT_KEY_UP) {
               if (g_library_open || g_menu.visible()) {
                  continue;
               }
               if (event.key.key == SDLK_F5 || event.key.key == SDLK_F12 ||
                   event.key.key == SDLK_ESCAPE) {
                  if (event.key.key == SDLK_F12) {
                     core.set_fast_forward(false);
                  }
                  continue;
               }
               if (g_app.paused) {
                  continue;
               }
               g_app.held_keys.erase(event.key.key);
               note_keypad_physical_key(event.key.key, false);
               push_key_event(core, event.key.key, false, SDL_GetModState());
            } else if (event.type == SDL_EVENT_TEXT_INPUT) {
               // Library search text is consumed by ImGui's SDL3 backend.
               if (g_library_open || g_menu.visible() || g_app.paused) continue;
               push_text_input(core, event.text.text, SDL_GetModState());
            } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                       event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
               if (g_library_open || g_menu.visible() || g_app.paused) {
                  continue; // ImGui widgets handle UI/menu clicks
               }
               if (event.button.button != SDL_BUTTON_LEFT) {
                  if (g_app.active_virtual_key.has_value()) {
                     release_virtual_and_pointer();
                  }
               } else {
                  const bool down = (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
                  if (g_app.keypad_visible && point_in_keypad(event.button.x, event.button.y)) {
                     // ImGui keypad hit-target consumes this press/release.
                     continue;
                  }
                  if (!down && g_app.active_virtual_key.has_value()) {
                     // Release handled by the ImGui keypad (or focus-loss path).
                     continue;
                  }
                  g_app.pointer_down = down;
                  push_pointer_event(core, event.button.x, event.button.y, down);
               }
            } else if (event.type == SDL_EVENT_MOUSE_MOTION && g_app.pointer_down &&
                       !g_app.paused && !g_library_open) {
               push_pointer_event(core, event.motion.x, event.motion.y, true);
            } else if (event.type == SDL_EVENT_WINDOW_RESIZED) {
               place_window_in_work_area(window);
            } else if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
#ifndef __ANDROID__
               // Desktop focus switch: auto-pause so the game does not keep
               // running behind another window. On Android backgrounding is
               // handled by the WILL/DID_ENTER_BACKGROUND lifecycle events
               // above (focus loss also fires for transient dialogs/IME).
               if (g_library_open) {
                  continue;
               }
               release_virtual_and_pointer();
               clear_keypad_physical_feedback();
               g_app.paused = true;
               core.set_paused(true);
               if (g_app.audio_stream != nullptr) {
                  SDL_ClearAudioStream(g_app.audio_stream);
               }
#endif
            } else if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
#ifndef __ANDROID__
               if (g_library_open) {
                  continue;
               }
               g_app.paused = false;
               core.set_paused(false);
#endif
            }
         } while (SDL_PollEvent(&event));
      } else if (g_library_open && ui_layer.wants_text_input()) {
         // Caret blink tick while the search field is focused.
         ui_dirty = true;
      }
      if (!running) {
         break;
      }

      CoreNotification notification;
      while (core.poll_notification(notification)) {
         if (const auto *n = std::get_if<ShutdownNotification>(&notification)) {
            g_ui_log_queue.push("[shutdown] " + n->message, true);
            if (!g_library_open) {
               open_library_menu(n->message.empty() ? "CORE FINISHED"
                                                    : "CORE FINISHED: " + n->message);
               ui_dirty = true;
            }
         } else if (const auto *n = std::get_if<StoppedNotification>(&notification)) {
            g_ui_log_queue.push("[stopped] " + n->reason, true);
            if (!g_library_open) {
               open_library_menu(n->reason.empty() ? "CORE STOPPED"
                                                   : "CORE STOPPED: " + n->reason);
               ui_dirty = true;
            }
         } else if (const auto *n = std::get_if<ErrorNotification>(&notification)) {
            g_ui_log_queue.push("[core error] " + n->message, true);
            if (!g_library_open) {
               open_library_menu("CORE ERROR: " + n->message);
               ui_dirty = true;
            }
         } else if (const auto *n = std::get_if<AvInfoChangedNotification>(&notification)) {
            setup_audio(static_cast<int>(n->av_info.timing.sample_rate));
            g_app.aspect_ratio = n->av_info.geometry.aspect_ratio;
         } else if (const auto *n = std::get_if<GeometryChangedNotification>(&notification)) {
            g_app.aspect_ratio = n->geometry.aspect_ratio;
         } else if (const auto *n = std::get_if<ActionResultNotification>(&notification)) {
            g_ui_log_queue.push("[" + n->action + "] " + n->message, true);
            g_menu.set_status(n->message);
            ui_dirty = true;
         }
      }
      if (!running) {
         break;
      }

#ifdef __ANDROID__
      // Kotlin SAF import callback only increments an atomic counter; the UI
      // thread performs the actual library rescan and status update.
      const int imported_count = fonetro::android_take_imported_count();
      if (imported_count != 0) {
         rescan_library();
         g_library_ui.refresh(g_cores, g_library.games);
         g_library_ui.set_status("IMPORTED: " + std::to_string(imported_count) +
                                 " GAME(S)");
         ui_dirty = true;
      }
#endif

      // Core thread only enqueues logs; UI thread is the sole console writer.
      std::string ui_log;
      while (g_ui_log_queue.try_pop(ui_log)) {
         write_host_log(ui_log);
      }

      core.drain_audio([](const int16_t *data, size_t frames) {
         if (g_app.audio_stream == nullptr) {
            return;
         }
         SDL_PutAudioStreamData(g_app.audio_stream, data,
                                static_cast<int>(frames * 2 * sizeof(int16_t)));
      });

      bool have_frame = false;
      while (core.pop_video(frame)) {
         have_frame = true; // keep the newest frame
      }
      if (have_frame && !frame.dupe && !frame.pixels.empty()) {
         if (ensure_texture(renderer, frame.width, frame.height, frame.format)) {
            SDL_UpdateTexture(g_app.texture, nullptr, frame.pixels.data(),
                              static_cast<int>(frame.pitch));
            ui_dirty = true;
         }
      }
      // Mirror physical keyboard presses on the virtual keypad. Even a tap
      // shorter than one frame keeps the key highlighted for kKeypadFlashMs;
      // while a flash is alive, repaint at ~60Hz until it expires.
      const uint32_t keypad_feedback =
          (g_library_open || !g_app.keypad_visible) ? 0u : keypad_physical_feedback_mask();
      if (keypad_feedback != last_keypad_feedback) {
         last_keypad_feedback = keypad_feedback;
         ui_dirty = true;
      }
      if (keypad_feedback != 0) {
         const uint64_t now_ticks = SDL_GetTicks();
         if (now_ticks - last_keypad_feedback_render >= 16) {
            last_keypad_feedback_render = now_ticks;
            ui_dirty = true;
         }
      }
      // --perf-log: once-per-second frame pacing summary for device tuning.
      if (perf_log) {
         if (g_library_open || !have_frame) {
            // Library screen or idle tick: keep the window fresh so the first
            // summary after a game starts covers a full second of frames.
            perf_window_start = SDL_GetTicks();
         } else {
            if (!g_app.paused) {
               ++perf_frames;
            }
            const uint64_t perf_now = SDL_GetTicks();
            if (perf_now - perf_window_start >= 1000) {
            char line[192];
            int win_w = 0, win_h = 0;
            SDL_GetWindowSize(window, &win_w, &win_h);
            const unsigned long long elapsed = perf_now - perf_window_start;
            std::snprintf(line, sizeof(line),
                          "[perf] fps=%.1f frames=%llu game=%dx%d scale=%d window=%dx%d%s",
                          static_cast<double>(perf_frames) * 1000.0 /
                              static_cast<double>(elapsed > 0 ? elapsed : 1),
                          static_cast<unsigned long long>(perf_frames),
                          static_cast<int>(g_app.frame_width),
                          static_cast<int>(g_app.frame_height), g_app.effective_scale,
                          win_w, win_h, g_app.paused ? " paused" : "");
            write_host_log(line);
            perf_frames = 0;
            perf_window_start = perf_now;
            }
         }
      }
      // Dear ImGui trickles queued input across frames so a fast down+up tap
      // is not flattened away. On the event-driven library screen no further
      // frame would run until the next OS event, leaving the release stranded
      // (first tap ignored, then its stale release fires on the next tap at the
      // old widget position). Keep rendering until the input queue is drained.
      constexpr int kMaxInputDrainFrames = 16;
      int drain_frames = 0;
      while (running &&
             (ui_dirty ||
              (ui_layer.has_pending_input() && drain_frames < kMaxInputDrainFrames))) {
         if (ui_layer.has_pending_input()) {
            ++drain_frames;
         }
         ui_dirty = false;
         int win_w = 0;
         int win_h = 0;
         SDL_GetWindowSize(window, &win_w, &win_h);
         update_layout(win_w, win_h);
         if (g_library_open) {
            SDL_SetRenderDrawColor(renderer, 18, 20, 28, 255);
            SDL_RenderClear(renderer);
            ui_layer.begin_frame();
            const LibraryAction action = g_library_ui.render(
                ui_layer, g_library.games, g_app.game_scale, g_app.fullscreen,
                path_to_utf8(content_dir), cover_resolver, cover_cache,
                ui_layer.safe_insets());
            ui_layer.end_frame();
            SDL_RenderPresent(renderer);
            if (action.type != LibraryAction::Type::None) {
               apply_library_action(action);
               if (running) {
                  ui_dirty = true;
               }
            }
         } else {
            SDL_SetRenderDrawColor(renderer, 10, 10, 12, 255);
            SDL_RenderClear(renderer);
            if (g_app.texture != nullptr) {
               const auto &vp = g_app.viewport;
               const auto [base_w, base_h] = game_base_size();
               if (base_w != static_cast<int>(g_app.frame_width) ||
                   base_h != static_cast<int>(g_app.frame_height)) {
                  apply_window_size(window);
                  update_layout(win_w, win_h);
               }
               // Never fill the available height: integer scale capped at the default 2x.
               const int scale = compute_game_scale(static_cast<int>(vp.w),
                                                    static_cast<int>(vp.h),
                                                    base_w, base_h, g_app.effective_scale);
               const float aspect = g_app.aspect_ratio > 0.0f
                                        ? g_app.aspect_ratio
                                        : static_cast<float>(base_w) /
                                              static_cast<float>(base_h);
               const float dst_w = static_cast<float>(base_w * scale);
               const float dst_h = dst_w / aspect;
               SDL_FRect dst{vp.x + (vp.w - dst_w) / 2.0f,
                             vp.y + (vp.h - dst_h) / 2.0f, dst_w, dst_h};
               SDL_RenderTexture(renderer, g_app.texture, nullptr, &dst);
            }
            ui_layer.begin_frame();
            const float ui_scale = ui_layer.ui_scale();
            if (g_app.keypad_visible) {
               // Keep drawing the keypad under the overlay menu, but only let it
               // inject input while no menu/pause is active.
               const SDL_FRect ui_keypad_area{
                   g_app.keypad_area.x / ui_scale, g_app.keypad_area.y / ui_scale,
                   g_app.keypad_area.w / ui_scale, g_app.keypad_area.h / ui_scale};
               const KeypadInteraction ki = render_keypad(
                   ui_layer, ui_keypad_area, g_app.keypad_layout, g_app.keypad_mode,
                   g_app.active_virtual_key, keypad_feedback,
                   !g_app.paused && !g_menu.visible());
               if (ki.pressed.has_value()) {
                  const VirtualKey vk = *ki.pressed;
                  const uint16_t bit = virtual_key_to_pad_bit(vk);
                  const uint32_t code = virtual_key_to_retrok(vk);
                  if (g_app.keypad_mode == KeypadMode::Keyboard ? code != 0 : bit != 0) {
                     g_app.active_virtual_key = vk;
                     core.push_input(make_virtual_input_event(vk, true, g_app.keypad_mode));
                  }
               }
               if (ki.released.has_value()) {
                  if (g_app.active_virtual_key == ki.released) {
                     core.push_input(
                         make_virtual_input_event(*ki.released, false, g_app.keypad_mode));
                     g_app.active_virtual_key.reset();
                  }
               }
            }
            std::string menu_action;
            if (g_menu.visible()) {
               menu_action = g_menu.render(
                   ui_layer, static_cast<int>(win_w / ui_scale),
                   static_cast<int>(win_h / ui_scale), ui_layer.safe_insets());
            }
            ui_layer.end_frame();
            SDL_RenderPresent(renderer);
            if (!menu_action.empty()) {
               apply_menu_action(menu_action);
               if (running) {
                  ui_dirty = true;
               }
            }
            if (g_app.texture == nullptr && !g_menu.visible()) {
               SDL_Delay(1);
            }
         }
      }
      if (auto_frames > 0 && ++rendered_frames >= static_cast<uint64_t>(auto_frames)) {
         running = false;
      }
   }

   SDL_RemoveEventWatch(lifecycle_filter, &lifecycle_watch);
   save_active_config();
   core.stop(); // deferred unload runs on the core thread
   std::string final_log;
   while (g_ui_log_queue.try_pop(final_log)) {
      write_host_log(final_log);
   }
   shutdown_audio();
   cover_cache.release();  // cover textures must die before the renderer
   ui_layer.shutdown();     // ImGui backend textures/fonts before renderer
   if (g_app.texture != nullptr) {
      SDL_DestroyTexture(g_app.texture);
   }
   SDL_DestroyRenderer(renderer);
   SDL_DestroyWindow(window);
   SDL_Quit();
   return 0;
}
