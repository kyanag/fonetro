#pragma once

#include <SDL3/SDL.h>
#include <imgui.h>

#include <string>
#include <vector>

namespace fonetro {

// Ordered list of font files to try: explicit path / FONETRO_FONT, extra
// directories (<data>/fonts, ...), bundled assets/fonts, then OS CJK fonts.
std::vector<std::string> font_candidates(const std::string &explicit_path,
                                         const std::vector<std::string> &extra_font_dirs);

// Safe-area insets in the same logical dp units as ImGuiIO::DisplaySize
// (status/navigation bars, display cutout, system gestures). Notes on Android:
// SDL3 receives these from WindowInsets via onNativeInsetsChanged().
struct SafeInsets {
   float left = 0.0f;
   float top = 0.0f;
   float right = 0.0f;
   float bottom = 0.0f;
};

// Owns the Dear ImGui context, SDL3 platform + SDLRenderer3 backends, fonts and
// style. The UI is event-driven: main only calls begin_frame()/end_frame() when
// something is dirty (or a caret blink tick is due), so an idle library screen
// does not render at all.
class UiLayer {
public:
   static constexpr float kSmallPx = 16.0f;
   static constexpr float kBodyPx = 20.0f;
   static constexpr float kTitlePx = 28.0f;

   UiLayer() = default;
   ~UiLayer();
   UiLayer(const UiLayer &) = delete;
   UiLayer &operator=(const UiLayer &) = delete;

   bool init(SDL_Window *window, SDL_Renderer *renderer,
             const std::string &font_path = {},
             const std::vector<std::string> &extra_font_dirs = {});
   // Test path: renderer-only backend, no SDL window/event backend. Callers
   // feed ImGuiIO directly (AddKeyEvent / AddInputCharactersUTF8 / mouse).
   bool init_headless(SDL_Renderer *renderer, int width, int height,
                      const std::string &font_path = {},
                      const std::vector<std::string> &extra_font_dirs = {});
   void shutdown();
   // Display density multiplier: 1.0 on desktop, ~3.25 on a 520dpi Android
   // device. UI geometry is expressed in logical dp and mapped to physical
   // pixels via io.DisplayFramebufferScale.
   float ui_scale() const;
   // Safe-area insets (logical dp); zero when no window/safe area is available.
   SafeInsets safe_insets() const;
   bool ready() const { return context_ != nullptr; }

   bool process_event(const SDL_Event &event);
   // True while Dear ImGui still holds queued input events that its trickling
   // logic deferred to a later frame (e.g. a fast down+up tap). Event-driven
   // callers must keep rendering frames while this is true, otherwise the
   // deferred release stays stranded until the next unrelated input arrives.
   bool has_pending_input() const;
   void begin_frame();
   void end_frame();

   bool cjk_font_loaded() const { return custom_font_; }
   const std::string &font_path() const { return font_path_; }
   ImFont *font_small() const;
   ImFont *font_body() const;
   ImFont *font_title() const;

   bool wants_text_input() const { return want_text_input_; }
   SDL_Renderer *renderer() const { return renderer_; }

   static ImVec2 text_size(ImFont *font, float px, const std::string &text);
   // Shortens text with "..." so its measured width fits max_w.
   static std::string ellipsize(ImFont *font, float px, const std::string &text, float max_w);

private:
   bool create_context();
   bool load_fonts(const std::string &font_path,
                   const std::vector<std::string> &extra_font_dirs);
   void apply_style();

   ImGuiContext *context_ = nullptr;
   SDL_Window *window_ = nullptr;
   SDL_Renderer *renderer_ = nullptr;
   bool platform_backend_ = false;
   bool renderer_backend_ = false;
   bool headless_ = false;
   ImVec2 headless_size_{0.0f, 0.0f};
   ImFont *small_font_ = nullptr;
   ImFont *body_font_ = nullptr;
   ImFont *title_font_ = nullptr;
   std::string font_path_;
   // Font bytes referenced by ImGui (FontDataOwnedByAtlas=false); kept alive
   // until the ImGui context is destroyed.
   std::vector<std::vector<unsigned char>> font_buffers_;
   bool custom_font_ = false;
   bool want_text_input_ = false;
   bool frame_active_ = false;
};

} // namespace fonetro
