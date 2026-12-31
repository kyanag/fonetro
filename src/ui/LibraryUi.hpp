#pragma once

#include "core/CoreInfo.hpp"
#include "storage/GameLibrary.hpp"
#include "ui/CoverAssets.hpp"
#include "ui/UiLayer.hpp"

#include <SDL3/SDL.h>

#include <cstddef>
#include <string>
#include <vector>

namespace fonetro {

struct LibraryAction {
   enum class Type { None, Launch, Rescan, Exit, ScaleCycle, FullscreenToggle };
   Type type = Type::None;
   size_t game_index = 0; // index into GameLibraryData::games for Launch
};

// ImGui library shell (T5.2/T5.3/T5.4). Tabs are generated from discovered
// cores plus OTHER/SETTINGS. Widgets, navigation, clicks and text input are
// handled by Dear ImGui; this class only keeps the library selection state,
// computes the visible game list and builds the frame when main marks it dirty.
class LibraryUi {
public:
   LibraryUi() = default;
   LibraryUi(const LibraryUi &) = delete;
   LibraryUi &operator=(const LibraryUi &) = delete;

   void open(const std::vector<CoreInfo> &cores,
             const std::vector<GameEntry> &games,
             const std::string &initial_core_id = {});
   void refresh(const std::vector<CoreInfo> &cores,
                const std::vector<GameEntry> &games);
   void set_status(std::string status) { status_ = std::move(status); }
   const std::string &status() const { return status_; }

   // Builds one ImGui frame. Returns an action when a tile/tab/setting/button
   // was activated (click, Enter/Space on a nav-focused item, F5 = Exit).
   LibraryAction render(UiLayer &ui,
                        const std::vector<GameEntry> &games,
                        int game_scale, bool fullscreen,
                        const std::string &import_dir,
                        CoverResolver &covers, CoverCache &cover_cache,
                        SafeInsets safe = {});

   // Introspection for tests and status text.
   size_t tab_count() const { return tabs_.size(); }
   size_t active_tab() const { return active_tab_; }
   std::string active_tab_label() const;
   const std::string &search_query() const { return search_; }
   bool search_focused() const { return search_focused_; }
   bool settings_active() const;
   std::vector<size_t> visible_games(const std::vector<GameEntry> &games) const;
   int selected_game(const std::vector<GameEntry> &games) const; // -1 = add tile/none
   size_t grid_selection() const { return grid_selected_; }
   size_t settings_selection() const { return settings_selected_; }
   void select_tab(size_t index, const std::vector<GameEntry> &games);

   static std::string tab_label_for_core(const CoreInfo &core);

   // Last rendered geometry (pixels). Used by tests to click widgets and by
   // layout debugging; all coordinates are screen-space for the current window.
   struct Layout {
      std::vector<SDL_FRect> tab_rects;
      SDL_FRect status_area{};
      SDL_FRect search_rect{};
      SDL_FRect grid_area{};
      SDL_FRect empty_tile_rect{};
      SDL_FRect settings_area{};
      float settings_row_h = 0.0f;
      float settings_row_height = 0.0f;
      bool empty_state = false;
      int cols = 1;
      float tile_w = 0.0f;
      float tile_h = 0.0f;
      float gap = 0.0f;
      float grid_scroll_y = 0.0f;
   };
   const Layout &layout() const { return layout_; }
   SDL_FRect tile_rect(size_t tile_index) const;

private:
   enum class Focus { Tabs, Grid, Search, Settings };
   struct Tab {
      std::string label;
      std::string core_id;
      bool settings = false;
      bool other = false;
   };

   void rebuild_tabs(const std::vector<CoreInfo> &cores,
                     const std::vector<GameEntry> &games);
   void select_tab_internal(size_t index, const std::vector<GameEntry> &games);
   int tile_count(const std::vector<GameEntry> &games) const;
   void clamp_grid(const std::vector<GameEntry> &games);
   LibraryAction activate_setting(size_t index) const;

   std::vector<CoreInfo> cores_;
   std::vector<Tab> tabs_;
   size_t active_tab_ = 0;
   Focus focus_ = Focus::Grid;
   size_t grid_selected_ = 0;
   size_t settings_selected_ = 0;
   std::string search_;
   char search_buf_[256] = {};
   bool focus_search_request_ = false;
   bool search_focused_ = false;
   std::string status_;
   Layout layout_;
   std::vector<SDL_FRect> tile_rects_;
};

constexpr size_t kLibrarySettingRows = 4; // scale, fullscreen, rescan, exit

} // namespace fonetro
