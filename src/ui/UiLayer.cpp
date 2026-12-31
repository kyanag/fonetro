#include "UiLayer.hpp"

#include "Utf8.hpp"

#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#include <imgui_internal.h>

#ifdef __ANDROID__
#include "main_android.hpp"
#endif

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <set>

namespace fonetro {

namespace {

std::filesystem::path from_utf8(const std::string &text)
{
   return std::filesystem::path(
       std::u8string(reinterpret_cast<const char8_t *>(text.data()), text.size()));
}

std::string to_utf8(const std::filesystem::path &path)
{
   const std::u8string u8 = path.u8string();
   return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
}

bool is_font_file(const std::filesystem::path &path)
{
   const std::string ext = utf8::lower_ascii(path.extension().string());
   return ext == ".ttf" || ext == ".ttc" || ext == ".otf";
}

void append_directory_fonts(const std::filesystem::path &dir, std::vector<std::string> &out)
{
   std::error_code ec;
   const std::filesystem::path clean = dir.lexically_normal();
   if (clean.empty() || !std::filesystem::is_directory(clean, ec)) {
      return;
   }
   std::vector<std::filesystem::path> files;
   for (const auto &entry : std::filesystem::directory_iterator(clean, ec)) {
      if (ec) break;
      if (entry.is_regular_file(ec) && is_font_file(entry.path())) {
         files.push_back(entry.path());
      }
   }
   std::sort(files.begin(), files.end());
   for (const auto &file : files) {
      out.push_back(to_utf8(file));
   }
}

void append_directory_candidate(const std::filesystem::path &dir, std::vector<std::string> &out)
{
   std::error_code ec;
   if (dir.empty()) return;
   if (std::filesystem::is_directory(dir, ec)) {
      append_directory_fonts(dir, out);
   } else if (std::filesystem::is_regular_file(dir, ec)) {
      out.push_back(to_utf8(dir));
   }
}

// Reads a font via SDL_IOFromFile (filesystem path, or APK asset on Android)
// and validates that it is a TrueType sfnt with glyf outlines. Dear ImGui 1.92's
// stb_truetype loader asserts (abort) on CFF/OTF/TTC data such as Android's
// /system/fonts/NotoSansCJK-Regular.ttc, so unusable candidates must be skipped
// before AddFontFromMemoryTTF is called.
bool read_truetype_font(const std::string &path, std::vector<unsigned char> &out)
{
   SDL_IOStream *io = SDL_IOFromFile(path.c_str(), "rb");
   if (io == nullptr) {
      return false;
   }
   const Sint64 size = SDL_GetIOSize(io);
   if (size < 12 || size > 64 * 1024 * 1024) {
      SDL_CloseIO(io);
      return false;
   }
   out.resize(static_cast<size_t>(size));
   const bool read_ok = SDL_ReadIO(io, out.data(), out.size()) == out.size();
   SDL_CloseIO(io);
   if (!read_ok) {
      out.clear();
      return false;
   }

   const auto u32be = [&](size_t i) -> uint32_t {
      return (uint32_t(out[i]) << 24) | (uint32_t(out[i + 1]) << 16) |
             (uint32_t(out[i + 2]) << 8) | uint32_t(out[i + 3]);
   };
   const uint32_t sfnt = u32be(0);
   if (sfnt != 0x00010000u && sfnt != 0x74727565u) { // TrueType / 'true'
      out.clear();
      return false;
   }
   const uint16_t num_tables = static_cast<uint16_t>((out[4] << 8) | out[5]);
   if (num_tables == 0 || num_tables > 128 ||
       out.size() < 12 + static_cast<size_t>(num_tables) * 16) {
      out.clear();
      return false;
   }
   bool has_head = false, has_hhea = false, has_maxp = false;
   bool has_cmap = false, has_glyf = false, has_loca = false, has_hmtx = false;
   for (uint16_t i = 0; i < num_tables; ++i) {
      const size_t rec = 12 + static_cast<size_t>(i) * 16;
      const uint32_t tag = u32be(rec);
      const uint32_t offset = u32be(rec + 8);
      const uint32_t length = u32be(rec + 12);
      if (static_cast<uint64_t>(offset) + length > out.size()) {
         out.clear();
         return false;
      }
      switch (tag) {
      case 0x68656164u: has_head = true; break; // head
      case 0x68686561u: has_hhea = true; break; // hhea
      case 0x6d617870u: has_maxp = true; break; // maxp
      case 0x636d6170u: has_cmap = true; break; // cmap
      case 0x676c7966u: has_glyf = true; break; // glyf
      case 0x6c6f6361u: has_loca = true; break; // loca
      case 0x686d7478u: has_hmtx = true; break; // hmtx
      default: break;
      }
   }
   if (!(has_head && has_hhea && has_maxp && has_cmap && has_glyf && has_loca &&
         has_hmtx)) {
      out.clear();
      return false;
   }
   return true;
}

std::vector<std::string> system_font_candidates()
{
   std::vector<std::string> out;
#ifdef _WIN32
   const char *windir = std::getenv("WINDIR");
   const std::string base = (windir != nullptr && windir[0] != '\0') ? std::string(windir)
                                                                     : std::string("C:/Windows");
   const std::string fonts = base + "/Fonts/";
   for (const char *name : {"NotoSansSC-VF.ttf", "msyh.ttc", "msyhbd.ttc", "simhei.ttf",
                            "Deng.ttf", "simsun.ttc"}) {
      out.push_back(fonts + name);
   }
#elif defined(__ANDROID__)
   for (const char *path : {"/system/fonts/NotoSansCJK-Regular.ttc",
                            "/system/fonts/NotoSansCJKsc-Regular.otf",
                            "/system/fonts/NotoSansSC-Regular.otf",
                            "/system/fonts/DroidSansFallbackFull.ttf",
                            "/system/fonts/DroidSansFallback.ttf"}) {
      out.emplace_back(path);
   }
#else
   for (const char *path : {
            "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/opentype/noto/NotoSansCJKsc-Regular.otf",
            "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
            "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
            "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
            "/usr/share/fonts/truetype/arphic/uming.ttc",
            "/system/fonts/NotoSansCJK-Regular.ttc",
            "/system/fonts/DroidSansFallback.ttf"}) {
      out.emplace_back(path);
   }
#endif
   return out;
}

} // namespace

std::vector<std::string> font_candidates(const std::string &explicit_path,
                                         const std::vector<std::string> &extra_font_dirs)
{
   std::vector<std::string> candidates;
   auto add_file = [&](const std::string &path) {
      if (!path.empty()) candidates.push_back(path);
   };
   add_file(explicit_path);
   if (const char *env_font = std::getenv("FONETRO_FONT"); env_font != nullptr) {
      add_file(env_font);
   }
   for (const std::string &dir : extra_font_dirs) {
      if (dir.empty()) continue;
      append_directory_candidate(from_utf8(dir), candidates);
   }

   // Bundled assets next to the executable / build dir / source tree.
   if (const char *base_ptr = SDL_GetBasePath(); base_ptr != nullptr) {
      const std::filesystem::path base(base_ptr);
      append_directory_candidate(base / "assets" / "fonts", candidates);
      append_directory_candidate(base / ".." / "assets" / "fonts", candidates);
      append_directory_candidate(base / ".." / ".." / "assets" / "fonts", candidates);
   }
   const std::filesystem::path cwd = std::filesystem::current_path();
   append_directory_candidate(cwd / "assets" / "fonts", candidates);
#ifdef FONETRO_SOURCE_DIR
   append_directory_candidate(std::filesystem::path(FONETRO_SOURCE_DIR) / "assets" / "fonts",
                              candidates);
#endif
   for (std::string &path : system_font_candidates()) {
      candidates.push_back(std::move(path));
   }

   std::vector<std::string> unique;
   std::set<std::string> seen;
   for (std::string &candidate : candidates) {
      if (!candidate.empty() && seen.insert(candidate).second) {
         unique.push_back(std::move(candidate));
      }
   }
   return unique;
}

UiLayer::~UiLayer()
{
   shutdown();
}

bool UiLayer::create_context()
{
   IMGUI_CHECKVERSION();
   ImGui::CreateContext();
   context_ = ImGui::GetCurrentContext();
   if (context_ == nullptr) {
      return false;
   }
   ImGuiIO &io = ImGui::GetIO();
   io.IniFilename = nullptr; // no imgui.ini next to the data dir
   io.LogFilename = nullptr;
   io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
   io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
   apply_style();
   return true;
}

void UiLayer::apply_style()
{
   ImGuiStyle &st = ImGui::GetStyle();
   st.WindowRounding = 0.0f;
   st.ChildRounding = 6.0f;
   st.FrameRounding = 6.0f;
   st.GrabRounding = 6.0f;
   st.PopupRounding = 6.0f;
   st.ScrollbarRounding = 6.0f;
   st.WindowBorderSize = 0.0f;
   st.ChildBorderSize = 1.0f;
   st.FrameBorderSize = 1.0f;
   st.WindowPadding = ImVec2(16.0f, 12.0f);
   st.FramePadding = ImVec2(10.0f, 6.0f);
   st.ItemSpacing = ImVec2(8.0f, 8.0f);
   st.ItemInnerSpacing = ImVec2(8.0f, 6.0f);
   st.ScrollbarSize = 14.0f;
   st.GrabMinSize = 16.0f;

   auto col = [&](ImGuiCol idx, int r, int g, int b, int a = 255) {
      st.Colors[idx] = ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f);
   };
   col(ImGuiCol_Text, 230, 236, 246);
   col(ImGuiCol_TextDisabled, 132, 144, 166);
   col(ImGuiCol_WindowBg, 18, 20, 28);
   col(ImGuiCol_ChildBg, 18, 20, 28, 0);
   col(ImGuiCol_PopupBg, 24, 27, 38, 245);
   col(ImGuiCol_Border, 72, 84, 112);
   col(ImGuiCol_FrameBg, 26, 30, 42);
   col(ImGuiCol_FrameBgHovered, 38, 46, 66);
   col(ImGuiCol_FrameBgActive, 46, 58, 84);
   col(ImGuiCol_TitleBg, 24, 27, 38);
   col(ImGuiCol_TitleBgActive, 24, 27, 38);
   col(ImGuiCol_ScrollbarBg, 20, 23, 32);
   col(ImGuiCol_ScrollbarGrab, 68, 80, 106);
   col(ImGuiCol_ScrollbarGrabHovered, 96, 110, 142);
   col(ImGuiCol_ScrollbarGrabActive, 120, 136, 172);
   col(ImGuiCol_Button, 34, 42, 60);
   col(ImGuiCol_ButtonHovered, 50, 68, 104);
   col(ImGuiCol_ButtonActive, 46, 78, 128);
   col(ImGuiCol_Header, 42, 68, 112);
   col(ImGuiCol_HeaderHovered, 54, 84, 134);
   col(ImGuiCol_HeaderActive, 62, 96, 152);
   col(ImGuiCol_Separator, 60, 70, 94);
   col(ImGuiCol_NavCursor, 255, 205, 80);
   col(ImGuiCol_CheckMark, 255, 205, 80);
   col(ImGuiCol_TextSelectedBg, 62, 96, 152, 180);
   col(ImGuiCol_ModalWindowDimBg, 8, 10, 16, 180);
}

bool UiLayer::load_fonts(const std::string &font_path,
                         const std::vector<std::string> &extra_font_dirs)
{
   ImGuiIO &io = ImGui::GetIO();
   std::vector<std::string> candidates;
#ifdef __ANDROID__
   // Bundled APK asset (read via SDL_IOFromFile -> AAssetManager, whose paths
   // are relative to the APK assets/ root) is preferred over system CJK fonts,
   // which on Android are CFF/TTC collections unsupported by stb_truetype.
   candidates.emplace_back("fonts/NotoSansSC-VF.ttf");
   candidates.emplace_back("assets/fonts/NotoSansSC-VF.ttf");
#endif
   const std::vector<std::string> ordered = font_candidates(font_path, extra_font_dirs);
   candidates.insert(candidates.end(), ordered.begin(), ordered.end());

   for (const std::string &candidate : candidates) {
      std::vector<unsigned char> font_data;
      if (!read_truetype_font(candidate, font_data)) {
         SDL_LogVerbose(SDL_LOG_CATEGORY_APPLICATION, "[font] skipped %s",
                        candidate.c_str());
         continue;
      }
      ImFontConfig cfg;
      cfg.FontDataOwnedByAtlas = false;
      ImFont *small = io.Fonts->AddFontFromMemoryTTF(
          font_data.data(), static_cast<int>(font_data.size()), kSmallPx, &cfg);
      if (small == nullptr) {
         continue;
      }
      ImFont *body = io.Fonts->AddFontFromMemoryTTF(
          font_data.data(), static_cast<int>(font_data.size()), kBodyPx, &cfg);
      ImFont *title = io.Fonts->AddFontFromMemoryTTF(
          font_data.data(), static_cast<int>(font_data.size()), kTitlePx, &cfg);
      if (body == nullptr || title == nullptr) {
         continue;
      }
      font_buffers_.push_back(std::move(font_data));
      small_font_ = small;
      body_font_ = body;
      title_font_ = title;
      font_path_ = candidate;
      custom_font_ = true;
      io.FontDefault = body_font_;
      SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "[font] %s", candidate.c_str());
      return true;
   }
   ImFont *fallback = io.Fonts->AddFontDefault();
   small_font_ = fallback;
   body_font_ = fallback;
   title_font_ = fallback;
   font_path_.clear();
   custom_font_ = false;
   io.FontDefault = fallback;
   return false;
}

bool UiLayer::init(SDL_Window *window, SDL_Renderer *renderer,
                   const std::string &font_path,
                   const std::vector<std::string> &extra_font_dirs)
{
   shutdown();
   if (window == nullptr || renderer == nullptr) {
      return false;
   }
   window_ = window;
   renderer_ = renderer;
   headless_ = false;
   if (!create_context()) {
      return false;
   }
   if (!ImGui_ImplSDL3_InitForSDLRenderer(window, renderer)) {
      shutdown();
      return false;
   }
   platform_backend_ = true;
   if (!ImGui_ImplSDLRenderer3_Init(renderer)) {
      shutdown();
      return false;
   }
   renderer_backend_ = true;
   load_fonts(font_path, extra_font_dirs);
   return true;
}

bool UiLayer::init_headless(SDL_Renderer *renderer, int width, int height,
                            const std::string &font_path,
                            const std::vector<std::string> &extra_font_dirs)
{
   shutdown();
   if (renderer == nullptr) {
      return false;
   }
   renderer_ = renderer;
   headless_ = true;
   headless_size_ = ImVec2(static_cast<float>(width), static_cast<float>(height));
   if (!create_context()) {
      return false;
   }
   if (!ImGui_ImplSDLRenderer3_Init(renderer)) {
      shutdown();
      return false;
   }
   renderer_backend_ = true;
   load_fonts(font_path, extra_font_dirs);
   return true;
}

void UiLayer::shutdown()
{
   if (context_ == nullptr) {
      return;
   }
   if (renderer_backend_) {
      ImGui_ImplSDLRenderer3_Shutdown();
      renderer_backend_ = false;
   }
   if (platform_backend_) {
      ImGui_ImplSDL3_Shutdown();
      platform_backend_ = false;
   }
   ImGui::DestroyContext(context_);
   font_buffers_.clear();
   context_ = nullptr;
   window_ = nullptr;
   renderer_ = nullptr;
   small_font_ = nullptr;
   body_font_ = nullptr;
   title_font_ = nullptr;
   font_path_.clear();
   custom_font_ = false;
   want_text_input_ = false;
   frame_active_ = false;
   headless_ = false;
}

float UiLayer::ui_scale() const
{
#ifdef __ANDROID__
   if (window_ != nullptr) {
      const float scale = SDL_GetWindowDisplayScale(window_);
      if (scale > 1.0f) {
         return scale;
      }
   }
#endif
   return 1.0f;
}

SafeInsets UiLayer::safe_insets() const
{
   SafeInsets insets{};
   if (window_ == nullptr) {
      return insets;
   }
   SDL_Rect safe{};
   if (!SDL_GetWindowSafeArea(window_, &safe)) {
      return insets;
   }
   int win_w = 0;
   int win_h = 0;
   SDL_GetWindowSize(window_, &win_w, &win_h);
   const int left = std::max(0, safe.x);
   const int top = std::max(0, safe.y);
   const int right = std::max(0, win_w - (safe.x + safe.w));
   int bottom = std::max(0, win_h - (safe.y + safe.h));
#ifdef __ANDROID__
   // SDL_GetWindowSafeArea() excludes the soft keyboard. While the IME is up
   // its bottom inset covers the navigation bar area as well, so the larger of
   // the two is the real obstruction at the bottom of the window.
   bottom = std::max(bottom, std::max(0, android_ime_inset_px()));
#endif
   // SDL_GetWindowSafeArea() is in window coordinates (physical pixels on
   // Android); ImGui geometry is in logical dp.
   const float scale = ui_scale();
   insets.left = static_cast<float>(left) / scale;
   insets.top = static_cast<float>(top) / scale;
   insets.right = static_cast<float>(right) / scale;
   insets.bottom = static_cast<float>(bottom) / scale;
   return insets;
}

bool UiLayer::process_event(const SDL_Event &event)
{
   if (!platform_backend_) {
      return false;
   }
#ifdef __ANDROID__
   const float scale = ui_scale();
   // SDL3 Android synthesizes mouse button events from touch without a
   // preceding mouse motion, while ImGui's SDL3 backend only updates MousePos
   // on SDL_EVENT_MOUSE_MOTION. Feed the button coordinates to ImGui directly
   // so taps hit the intended widget. Coordinates arrive in physical pixels,
   // while ImGui works in logical dp units on Android.
   if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
       event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
      ImGui::GetIO().AddMousePosEvent(event.button.x / scale, event.button.y / scale);
   }
   const bool handled = ImGui_ImplSDL3_ProcessEvent(&event);
   if (event.type == SDL_EVENT_MOUSE_MOTION) {
      ImGui::GetIO().AddMousePosEvent(event.motion.x / scale, event.motion.y / scale);
   }
   return handled;
#else
   return ImGui_ImplSDL3_ProcessEvent(&event);
#endif
}

bool UiLayer::has_pending_input() const
{
   const ImGuiContext *ctx = ImGui::GetCurrentContext();
   return ctx != nullptr && ctx->InputEventsQueue.Size > 0;
}

void UiLayer::begin_frame()
{
   if (context_ == nullptr || frame_active_) {
      return;
   }
   ImGui::SetCurrentContext(context_);
   ImGui_ImplSDLRenderer3_NewFrame();
   if (platform_backend_) {
      ImGui_ImplSDL3_NewFrame();
#ifdef __ANDROID__
      // SDL3 Android reports the surface in physical pixels (e.g. 1200x2670 @
      // 520dpi). Convert ImGui to logical dp units and let SDLRenderer3 scale
      // draw data back up via DisplayFramebufferScale so fonts, tiles and all
      // layout constants keep their intended physical size on high-dpi phones.
      const float scale = ui_scale();
      static bool logged_scale = false;
      if (!logged_scale) {
         SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "[ui] dpi_scale=%.2f", scale);
         logged_scale = true;
      }
      static SafeInsets logged_safe{-1.0f, -1.0f, -1.0f, -1.0f};
      const SafeInsets safe = safe_insets();
      if (safe.left != logged_safe.left || safe.top != logged_safe.top ||
          safe.right != logged_safe.right || safe.bottom != logged_safe.bottom) {
         SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                     "[ui] safe_insets=%.1f,%.1f,%.1f,%.1f",
                     safe.left, safe.top, safe.right, safe.bottom);
         logged_safe = safe;
      }
      if (scale > 1.0f) {
         ImGuiIO &io = ImGui::GetIO();
         io.DisplaySize = ImVec2(io.DisplaySize.x / scale, io.DisplaySize.y / scale);
         io.DisplayFramebufferScale = ImVec2(scale, scale);
      }
#endif
   } else {
      ImGuiIO &io = ImGui::GetIO();
      io.DisplaySize = headless_size_;
      io.DeltaTime = 1.0f / 60.0f;
   }
   ImGui::NewFrame();
   frame_active_ = true;
}

void UiLayer::end_frame()
{
   if (context_ == nullptr || !frame_active_) {
      return;
   }
   ImGui::Render();
#ifdef __ANDROID__
   static bool logged_fb = false;
   if (!logged_fb) {
      const ImGuiIO &io = ImGui::GetIO();
      float rsx = 0.0f, rsy = 0.0f;
      SDL_GetRenderScale(renderer_, &rsx, &rsy);
      SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                  "[ui] io=%.0fx%.0f fb=%.2fx%.2f draw_fb=%.2fx%.2f rs=%.2fx%.2f",
                  io.DisplaySize.x, io.DisplaySize.y, io.DisplayFramebufferScale.x,
                  io.DisplayFramebufferScale.y, ImGui::GetDrawData()->FramebufferScale.x,
                  ImGui::GetDrawData()->FramebufferScale.y, rsx, rsy);
      logged_fb = true;
   }
#endif
   ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer_);
   want_text_input_ = ImGui::GetIO().WantTextInput;
   frame_active_ = false;
}

ImFont *UiLayer::font_small() const
{
   return small_font_ != nullptr ? small_font_ : ImGui::GetFont();
}

ImFont *UiLayer::font_body() const
{
   return body_font_ != nullptr ? body_font_ : ImGui::GetFont();
}

ImFont *UiLayer::font_title() const
{
   return title_font_ != nullptr ? title_font_ : ImGui::GetFont();
}

ImVec2 UiLayer::text_size(ImFont *font, float px, const std::string &text)
{
   if (font == nullptr || text.empty()) {
      return ImVec2(0.0f, 0.0f);
   }
   return font->CalcTextSizeA(px, FLT_MAX, 0.0f, text.c_str(), text.c_str() + text.size());
}

std::string UiLayer::ellipsize(ImFont *font, float px, const std::string &text, float max_w)
{
   if (text.empty() || max_w <= 0.0f) {
      return {};
   }
   if (text_size(font, px, text).x <= max_w) {
      return text;
   }
   const std::string dots = "...";
   const auto cps = utf8::decode(text);
   if (text_size(font, px, dots).x > max_w) {
      std::string out;
      for (const uint32_t cp : cps) {
         const std::string next = out + utf8::encode(cp);
         if (text_size(font, px, next).x > max_w) {
            break;
         }
         out = next;
      }
      return out;
   }
   size_t lo = 0;
   size_t hi = cps.size();
   while (lo < hi) {
      const size_t mid = (lo + hi + 1) / 2;
      const std::string cand =
          utf8::encode(std::vector<uint32_t>(cps.begin(), cps.begin() + static_cast<ptrdiff_t>(mid))) +
          dots;
      if (text_size(font, px, cand).x <= max_w) {
         lo = mid;
      } else {
         hi = mid - 1;
      }
   }
   return utf8::encode(
              std::vector<uint32_t>(cps.begin(), cps.begin() + static_cast<ptrdiff_t>(lo))) +
          dots;
}

} // namespace fonetro
