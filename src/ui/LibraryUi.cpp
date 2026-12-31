#include "LibraryUi.hpp"

#include "GameLayout.hpp"
#include "Utf8.hpp"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace fonetro {

namespace {

constexpr float kWindowPad = 16.0f;
constexpr float kTabGap = 4.0f;
constexpr float kTileGap = 12.0f;
constexpr float kStatusHeight = 26.0f;
constexpr float kSearchHeight = 36.0f;

std::string trim(const std::string &s)
{
   const auto first = s.find_first_not_of(" \t\r\n");
   if (first == std::string::npos) return {};
   const auto last = s.find_last_not_of(" \t\r\n");
   return s.substr(first, last - first + 1);
}

std::string to_upper_ascii(std::string s)
{
   for (char &c : s) {
      if (c >= 'a' && c <= 'z') {
         c = static_cast<char>(c - 'a' + 'A');
      }
   }
   return s;
}

uint32_t hash_text(const std::string &text)
{
   uint32_t h = 2166136261u;
   for (const unsigned char c : text) {
      h ^= c;
      h *= 16777619u;
   }
   return h;
}

const ImU32 kTextPrimary = IM_COL32(230, 236, 246, 255);
const ImU32 kTextDim = IM_COL32(150, 164, 188, 255);
const ImU32 kTextAccent = IM_COL32(255, 216, 120, 255);
const ImU32 kBorder = IM_COL32(72, 84, 112, 255);
const ImU32 kSelection = IM_COL32(255, 205, 80, 255);

ImU32 scale_color(ImU32 color, float factor)
{
   auto channel = [&](int shift) {
      const float value = static_cast<float>((color >> shift) & 0xFF) * factor;
      return static_cast<ImU32>(std::clamp(value, 0.0f, 255.0f));
   };
   return IM_COL32(channel(IM_COL32_R_SHIFT), channel(IM_COL32_G_SHIFT),
                   channel(IM_COL32_B_SHIFT), 255);
}

// Built-in pixel-art tile icons (used when a game has no cover image).
// '#' outline, 's' screen, 'k' keys, 'b' body/buttons.
const char *const kPhoneIcon[] = {
    "....######....",
    "...##ssss##...",
    "...#ssssss#...",
    "...#ssssss#...",
    "...#ssssss#...",
    "...########...",
    "...#bbbbbb#...",
    "...#kkkkkk#...",
    "...#k#kk#k#...",
    "...#kkkkkk#...",
    "...#k#kk#k#...",
    "...#kkkkkk#...",
    "....######....",
};

const char *const kCartIcon[] = {
    "..##########..",
    "..#bbbbbbbb#..",
    "..#bssssssb#..",
    "..#bssssssb#..",
    "..#bssssssb#..",
    "..#bbbbbbbb#..",
    "..##########..",
    "....#kkkk#....",
    "....#kkkk#....",
    "....#kkkk#....",
    "....#kkkk#....",
    "....######....",
};

void draw_pixel_icon(ImDrawList *dl, const ImVec2 &icon_min, const ImVec2 &icon_max,
                     bool cartridge, ImU32 outline, ImU32 screen, ImU32 keys, ImU32 body)
{
   const char *const *rows = cartridge ? kCartIcon : kPhoneIcon;
   const int row_count = cartridge ? static_cast<int>(sizeof(kCartIcon) / sizeof(kCartIcon[0]))
                                   : static_cast<int>(sizeof(kPhoneIcon) / sizeof(kPhoneIcon[0]));
   const float icon_w = icon_max.x - icon_min.x;
   const float icon_h = icon_max.y - icon_min.y;
   const float cell = std::max(2.0f, std::floor(std::min(icon_w, icon_h) * 0.56f /
                                               static_cast<float>(row_count)));
   const float total_w = 14.0f * cell;
   const float total_h = static_cast<float>(row_count) * cell;
   const float ox = icon_min.x + (icon_w - total_w) / 2.0f;
   const float oy = icon_min.y + (icon_h - total_h) / 2.0f;
   for (int r = 0; r < row_count; ++r) {
      const std::string row = rows[r];
      for (int c = 0; c < 14 && c < static_cast<int>(row.size()); ++c) {
         const char ch = row[static_cast<size_t>(c)];
         if (ch == '.' || ch == ' ') {
            continue;
         }
         ImU32 color = outline;
         if (ch == 's') color = screen;
         else if (ch == 'k') color = keys;
         else if (ch == 'b') color = body;
         const ImVec2 p0(ox + static_cast<float>(c) * cell, oy + static_cast<float>(r) * cell);
         dl->AddRectFilled(p0, ImVec2(p0.x + cell, p0.y + cell), color);
      }
   }
}

void draw_text_left(ImDrawList *dl, ImFont *font, float px, const ImVec2 &pos, ImU32 color,
                    const std::string &text)
{
   if (!text.empty()) {
      dl->AddText(font, px, pos, color, text.c_str(), text.c_str() + text.size());
   }
}

void draw_text_centered(ImDrawList *dl, ImFont *font, float px, const ImVec2 &p_min,
                        const ImVec2 &p_max, ImU32 color, const std::string &text)
{
   if (text.empty()) {
      return;
   }
   const ImVec2 size = UiLayer::text_size(font, px, text);
   const ImVec2 pos(p_min.x + (p_max.x - p_min.x - size.x) * 0.5f,
                    p_min.y + (p_max.y - p_min.y - size.y) * 0.5f);
   dl->AddText(font, px, pos, color, text.c_str(), text.c_str() + text.size());
}

} // namespace

std::string LibraryUi::tab_label_for_core(const CoreInfo &core)
{
   std::string exts = core.supported_extensions;
   size_t start = 0;
   while (start <= exts.size()) {
      const size_t end = exts.find('|', start);
      std::string token = trim(exts.substr(start, end == std::string::npos ? std::string::npos
                                                                             : end - start));
      if (!token.empty() && token.front() == '.') {
         token.erase(token.begin());
      }
      token = to_upper_ascii(token);
      if (!token.empty()) {
         return token;
      }
      if (end == std::string::npos) {
         break;
      }
      start = end + 1;
   }
   std::string label = to_upper_ascii(core.display_name.empty() ? core.id : core.display_name);
   return label.empty() ? "CORE" : label;
}

bool LibraryUi::settings_active() const
{
   return active_tab_ < tabs_.size() && tabs_[active_tab_].settings;
}

std::string LibraryUi::active_tab_label() const
{
   return active_tab_ < tabs_.size() ? tabs_[active_tab_].label : std::string{};
}

void LibraryUi::rebuild_tabs(const std::vector<CoreInfo> &cores,
                             const std::vector<GameEntry> &games)
{
   std::string current_core_id;
   bool current_settings = false;
   bool current_other = false;
   const bool had_tabs = active_tab_ < tabs_.size();
   if (had_tabs) {
      const Tab &current = tabs_[active_tab_];
      current_core_id = current.core_id;
      current_settings = current.settings;
      current_other = current.other;
   }

   cores_ = cores;
   tabs_.clear();
   for (const auto &core : cores) {
      Tab tab;
      tab.label = tab_label_for_core(core);
      tab.core_id = core.id;
      tabs_.push_back(std::move(tab));
   }

   // Games bound to a core that is no longer installed stay reachable in an
   // "OTHER" tab instead of disappearing silently.
   bool has_other = false;
   for (const auto &game : games) {
      if (game.core_id.empty()) {
         continue;
      }
      const bool known = std::any_of(cores.begin(), cores.end(), [&](const CoreInfo &core) {
         return core.id == game.core_id;
      });
      if (!known) {
         has_other = true;
         break;
      }
   }
   if (has_other) {
      Tab tab;
      tab.label = "OTHER";
      tab.other = true;
      tabs_.push_back(std::move(tab));
   }

   Tab settings;
   settings.label = "SETTINGS";
   settings.settings = true;
   tabs_.push_back(std::move(settings));

   active_tab_ = 0;
   if (had_tabs) {
      for (size_t i = 0; i < tabs_.size(); ++i) {
         const Tab &tab = tabs_[i];
         if ((current_settings && tab.settings) ||
             (!current_settings && !tab.settings && tab.other == current_other &&
              tab.core_id == current_core_id)) {
            active_tab_ = i;
            break;
         }
      }
   }
}

void LibraryUi::open(const std::vector<CoreInfo> &cores,
                     const std::vector<GameEntry> &games,
                     const std::string &initial_core_id)
{
   rebuild_tabs(cores, games);
   if (!initial_core_id.empty()) {
      for (size_t i = 0; i < tabs_.size(); ++i) {
         if (!tabs_[i].settings && !tabs_[i].other && tabs_[i].core_id == initial_core_id) {
            active_tab_ = i;
            break;
         }
      }
   }
   focus_ = settings_active() ? Focus::Settings : Focus::Grid;
   search_.clear();
   search_buf_[0] = '\0';
   search_focused_ = false;
   focus_search_request_ = false;
   status_.clear();
   grid_selected_ = 0;
   settings_selected_ = 0;
   layout_ = Layout{};
   tile_rects_.clear();
   clamp_grid(games);
}

void LibraryUi::refresh(const std::vector<CoreInfo> &cores,
                        const std::vector<GameEntry> &games)
{
   rebuild_tabs(cores, games);
   if (settings_active()) {
      focus_ = Focus::Settings;
   } else if (focus_ == Focus::Settings) {
      focus_ = Focus::Grid;
   }
   clamp_grid(games);
}

int LibraryUi::tile_count(const std::vector<GameEntry> &games) const
{
   if (settings_active()) {
      return 0;
   }
   const int games_count = static_cast<int>(visible_games(games).size());
   return games_count + (trim(search_).empty() ? 1 : 0); // trailing "ADD GAME" tile
}

void LibraryUi::clamp_grid(const std::vector<GameEntry> &games)
{
   const int count = tile_count(games);
   if (count <= 0) {
      grid_selected_ = 0;
      return;
   }
   if (grid_selected_ >= static_cast<size_t>(count)) {
      grid_selected_ = static_cast<size_t>(count - 1);
   }
}

void LibraryUi::select_tab_internal(size_t index, const std::vector<GameEntry> &games)
{
   if (tabs_.empty()) {
      return;
   }
   active_tab_ = index % tabs_.size();
   grid_selected_ = 0;
   settings_selected_ = 0;
   focus_ = settings_active() ? Focus::Settings : Focus::Grid;
   clamp_grid(games);
}

void LibraryUi::select_tab(size_t index, const std::vector<GameEntry> &games)
{
   select_tab_internal(index, games);
}

LibraryAction LibraryUi::activate_setting(size_t index) const
{
   LibraryAction action;
   switch (index) {
   case 0: action.type = LibraryAction::Type::ScaleCycle; break;
   case 1: action.type = LibraryAction::Type::FullscreenToggle; break;
   case 2: action.type = LibraryAction::Type::Rescan; break;
   case 3: action.type = LibraryAction::Type::Exit; break;
   default: break;
   }
   return action;
}

std::vector<size_t> LibraryUi::visible_games(const std::vector<GameEntry> &games) const
{
   std::vector<size_t> out;
   if (active_tab_ >= tabs_.size() || tabs_[active_tab_].settings) {
      return out;
   }
   const Tab &tab = tabs_[active_tab_];
   const std::string query = utf8::lower_ascii(trim(search_));
   for (size_t i = 0; i < games.size(); ++i) {
      const GameEntry &game = games[i];
      bool in_tab = false;
      if (tab.other) {
         in_tab = game.core_id.empty() ||
                  std::none_of(cores_.begin(), cores_.end(), [&](const CoreInfo &core) {
                     return core.id == game.core_id;
                  });
      } else {
         in_tab = game.core_id == tab.core_id;
      }
      if (!in_tab) {
         continue;
      }
      if (!query.empty()) {
         // Match real UTF-8 names (Chinese included); ASCII is case-insensitive.
         const std::string haystack =
             utf8::lower_ascii(game.name + " " + game.extension + " " + game.core_id);
         if (haystack.find(query) == std::string::npos) {
            continue;
         }
      }
      out.push_back(i);
   }
   return out;
}

int LibraryUi::selected_game(const std::vector<GameEntry> &games) const
{
   const auto visible = visible_games(games);
   if (grid_selected_ < visible.size()) {
      return static_cast<int>(visible[grid_selected_]);
   }
   return -1;
}

SDL_FRect LibraryUi::tile_rect(size_t tile_index) const
{
   if (tile_index < tile_rects_.size()) {
      return tile_rects_[tile_index];
   }
   return SDL_FRect{};
}

LibraryAction LibraryUi::render(UiLayer &ui,
                                const std::vector<GameEntry> &games,
                                int game_scale, bool fullscreen,
                                const std::string &import_dir,
                                CoverResolver &covers, CoverCache &cover_cache,
                                SafeInsets safe)
{
   LibraryAction action;
   ImGuiIO &io = ImGui::GetIO();
   const float win_w = io.DisplaySize.x;
   const float win_h = io.DisplaySize.y;
   if (win_w <= 0.0f || win_h <= 0.0f || tabs_.empty()) {
      return action;
   }

   ImFont *small = ui.font_small();
   ImFont *body = ui.font_body();
   ImFont *title = ui.font_title();

   ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
   ImGui::SetNextWindowSize(ImVec2(win_w, win_h));
   ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kWindowPad, 12.0f));
   ImGui::Begin("##fonetro_library", nullptr,
                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
   ImDrawList *dl = ImGui::GetWindowDrawList();

   // The background fills the whole window (edge-to-edge on Android), while
   // all interactive/visible content stays inside the OS safe area so the
   // status bar, navigation bar and cutouts can never cover the tab bar or
   // the bottom search bar.
   const float safe_left = std::max(0.0f, safe.left) + kWindowPad;
   const float safe_right = win_w - std::max(0.0f, safe.right) - kWindowPad;
   const float safe_top = std::max(0.0f, safe.top);
   const float safe_bottom = win_h - std::max(0.0f, safe.bottom);
   const float content_w = std::max(40.0f, safe_right - safe_left);

   layout_.tab_rects.clear();
   tile_rects_.clear();
   layout_.status_area = SDL_FRect{safe_left, safe_bottom - 76.0f, content_w, kStatusHeight};
   layout_.search_rect = SDL_FRect{safe_left, safe_bottom - 46.0f, content_w, kSearchHeight};
   const float tabs_y = safe_top + 12.0f;
   const float tabs_h = 36.0f;
   const float content_top = tabs_y + tabs_h + 10.0f;
   const float content_bottom = layout_.status_area.y - 8.0f;

   // --- Top tab bar ---------------------------------------------------------
   float tab_x = safe_left;
   for (size_t i = 0; i < tabs_.size(); ++i) {
      const std::string &label = tabs_[i].label;
      const ImVec2 label_size = UiLayer::text_size(body, UiLayer::kBodyPx, label);
      const float tab_w = std::clamp(label_size.x + 28.0f, 64.0f, 170.0f);
      ImGui::SetCursorScreenPos(ImVec2(tab_x, tabs_y));
      ImGui::PushID(static_cast<int>(i));
      const bool active = i == active_tab_;
      ImGui::PushStyleColor(ImGuiCol_Button,
                            active ? ImVec4(46 / 255.0f, 78 / 255.0f, 128 / 255.0f, 1.0f)
                                   : ImVec4(26 / 255.0f, 30 / 255.0f, 42 / 255.0f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                            ImVec4(56 / 255.0f, 84 / 255.0f, 134 / 255.0f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                            ImVec4(66 / 255.0f, 100 / 255.0f, 156 / 255.0f, 1.0f));
      const bool clicked = ImGui::Button("##tab", ImVec2(tab_w, tabs_h));
      ImGui::PopStyleColor(3);
      const ImVec2 rmin = ImGui::GetItemRectMin();
      const ImVec2 rmax = ImGui::GetItemRectMax();
      layout_.tab_rects.push_back(SDL_FRect{rmin.x, rmin.y, rmax.x - rmin.x, rmax.y - rmin.y});
      if (clicked) {
         select_tab_internal(i, games);
      }
      const bool is_active = i == active_tab_;
      if (is_active) {
         dl->AddRectFilled(ImVec2(rmin.x, rmax.y - 3.0f), rmax, kSelection);
      }
      dl->PushClipRect(rmin, rmax, true);
      draw_text_centered(dl, body, UiLayer::kBodyPx, rmin, rmax,
                         is_active ? kTextPrimary : kTextDim, label);
      dl->PopClipRect();
      ImGui::PopID();
      tab_x += tab_w + kTabGap;
   }

   if (settings_active()) {
      // --- Settings tab -----------------------------------------------------
      layout_.grid_area = SDL_FRect{};
      layout_.empty_state = false;
      layout_.settings_area = SDL_FRect{safe_left, content_top, content_w,
                                        std::max(40.0f, content_bottom - content_top)};
      layout_.settings_row_h = 46.0f;
      layout_.settings_row_height = 40.0f;
      const std::string labels[kLibrarySettingRows] = {"GAME SCALE", "FULLSCREEN",
                                                       "RESCAN LIBRARY", "EXIT FONETRO"};
      const std::string values[kLibrarySettingRows] = {
          is_auto_game_scale(game_scale) ? "AUTO" : std::to_string(game_scale) + "X",
          fullscreen ? "ON" : "OFF", "RUN", ""};
      for (size_t i = 0; i < kLibrarySettingRows; ++i) {
         const float row_y = layout_.settings_area.y + static_cast<float>(i) *
                                                            layout_.settings_row_h;
         ImGui::SetCursorScreenPos(ImVec2(layout_.settings_area.x, row_y));
         ImGui::PushID(static_cast<int>(1000 + i));
         const bool selected = settings_selected_ == i;
         ImGui::PushStyleColor(ImGuiCol_Header,
                               selected ? ImVec4(42 / 255.0f, 68 / 255.0f, 112 / 255.0f, 1.0f)
                                        : ImVec4(26 / 255.0f, 30 / 255.0f, 42 / 255.0f, 1.0f));
         ImGui::PushStyleColor(ImGuiCol_HeaderHovered,
                               ImVec4(50 / 255.0f, 78 / 255.0f, 124 / 255.0f, 1.0f));
         ImGui::PushStyleColor(ImGuiCol_HeaderActive,
                               ImVec4(60 / 255.0f, 92 / 255.0f, 148 / 255.0f, 1.0f));
         const bool clicked = ImGui::Selectable(
             "##setting", selected, ImGuiSelectableFlags_None,
             ImVec2(layout_.settings_area.w, layout_.settings_row_height));
         ImGui::PopStyleColor(3);
         if (ImGui::IsItemHovered() || ImGui::IsItemFocused()) {
            settings_selected_ = i;
         }
         const bool now_selected = settings_selected_ == i;
         const ImVec2 rmin = ImGui::GetItemRectMin();
         const ImVec2 rmax = ImGui::GetItemRectMax();
         dl->AddRect(rmin, rmax, now_selected ? kSelection : kBorder);
         const std::string label = (now_selected ? "> " : "  ") + labels[i];
         const float value_w = 100.0f;
         const float label_max_w = std::max(20.0f, (rmax.x - rmin.x) - value_w - 24.0f);
         const ImVec2 ts = UiLayer::text_size(body, UiLayer::kBodyPx, label);
         draw_text_left(dl, body, UiLayer::kBodyPx,
                        ImVec2(rmin.x + 12.0f, rmin.y + (rmax.y - rmin.y - ts.y) * 0.5f),
                        now_selected ? kTextPrimary : kTextDim,
                        UiLayer::ellipsize(body, UiLayer::kBodyPx, label, label_max_w));
         if (!values[i].empty()) {
            const std::string value =
                UiLayer::ellipsize(body, UiLayer::kBodyPx, values[i], value_w);
            const ImVec2 vs = UiLayer::text_size(body, UiLayer::kBodyPx, value);
            draw_text_left(dl, body, UiLayer::kBodyPx,
                           ImVec2(rmax.x - 14.0f - vs.x, rmin.y + (rmax.y - rmin.y - vs.y) * 0.5f),
                           kTextPrimary, value);
         }
         ImGui::PopID();
         if (clicked) {
            settings_selected_ = i;
            action = activate_setting(i);
         }
      }

      float info_y = layout_.settings_area.y +
                     static_cast<float>(kLibrarySettingRows) * layout_.settings_row_h + 12.0f;
      const float info_w = layout_.settings_area.w;
      {
         const std::string line =
             UiLayer::ellipsize(small, UiLayer::kSmallPx, "IMPORT DIR: " + import_dir, info_w);
         draw_text_left(dl, small, UiLayer::kSmallPx, ImVec2(layout_.settings_area.x, info_y),
                        kTextDim, line);
      }
      info_y += 24.0f;
      draw_text_left(dl, body, UiLayer::kBodyPx, ImVec2(layout_.settings_area.x, info_y),
                     kTextPrimary, "CORES");
      info_y += 28.0f;
      for (const auto &core : cores_) {
         if (info_y + 18.0f > layout_.search_rect.y) {
            break;
         }
         const std::string line = to_upper_ascii(core.id) + "  " + core.display_name + "  [" +
                                  core.supported_extensions + "]";
         draw_text_left(dl, small, UiLayer::kSmallPx,
                        ImVec2(layout_.settings_area.x + 8.0f, info_y), kTextDim,
                        UiLayer::ellipsize(small, UiLayer::kSmallPx, line, info_w - 8.0f));
         info_y += 20.0f;
      }
      if (cores_.empty()) {
         draw_text_left(dl, small, UiLayer::kSmallPx,
                        ImVec2(layout_.settings_area.x + 8.0f, info_y), kTextAccent,
                        UiLayer::ellipsize(small, UiLayer::kSmallPx,
                                           "NO CORES FOUND IN cores/", info_w - 8.0f));
      }
   } else {
      // --- Library grid -----------------------------------------------------
      layout_.settings_area = SDL_FRect{};
      layout_.grid_area = SDL_FRect{safe_left, content_top, content_w,
                                    std::max(40.0f, content_bottom - content_top)};
      const auto visible = visible_games(games);
      const std::string query = trim(search_);
      const int total = tile_count(games);
      const float gap = kTileGap;

      if (visible.empty() && !query.empty()) {
         layout_.empty_state = false;
         const SDL_FRect area = layout_.grid_area;
         const ImVec2 line_min(area.x + 8.0f, area.y + area.h * 0.32f);
         const ImVec2 line_max(area.x + area.w - 8.0f, line_min.y + 36.0f);
         draw_text_centered(
             dl, title, UiLayer::kTitlePx, line_min, line_max, kTextPrimary,
             UiLayer::ellipsize(title, UiLayer::kTitlePx, "NO RESULTS FOR \"" + query + "\"",
                                area.w - 16.0f));
         draw_text_centered(dl, small, UiLayer::kSmallPx, ImVec2(line_min.x, line_max.y + 4.0f),
                            ImVec2(line_max.x, line_max.y + 28.0f), kTextDim,
                            "ESC = CLEAR SEARCH");
      } else if (visible.empty() && query.empty()) {
         layout_.empty_state = true;
         layout_.cols = 1;
         layout_.gap = gap;
         layout_.tile_w = std::min(260.0f, layout_.grid_area.w * 0.75f);
         layout_.tile_h = 104.0f;
         layout_.grid_scroll_y = 0.0f;
         layout_.empty_tile_rect = SDL_FRect{
             layout_.grid_area.x + (layout_.grid_area.w - layout_.tile_w) * 0.5f,
             layout_.grid_area.y + layout_.grid_area.h * 0.56f, layout_.tile_w, layout_.tile_h};
         const SDL_FRect area = layout_.grid_area;
         draw_text_centered(dl, title, UiLayer::kTitlePx,
                            ImVec2(area.x + 8.0f, area.y + area.h * 0.18f),
                            ImVec2(area.x + area.w - 8.0f, area.y + area.h * 0.18f + 40.0f),
                            kTextPrimary, "NO GAMES YET");
         draw_text_centered(dl, body, UiLayer::kBodyPx,
                            ImVec2(area.x + 8.0f, area.y + area.h * 0.18f + 46.0f),
                            ImVec2(area.x + area.w - 8.0f, area.y + area.h * 0.18f + 76.0f),
                            kTextDim, "PUT .JAR / .JAD / .MRP INTO:");
         draw_text_centered(
             dl, small, UiLayer::kSmallPx,
             ImVec2(area.x + 8.0f, area.y + area.h * 0.18f + 80.0f),
             ImVec2(area.x + area.w - 8.0f, area.y + area.h * 0.18f + 106.0f), kTextDim,
             UiLayer::ellipsize(small, UiLayer::kSmallPx, "IMPORT DIR: " + import_dir,
                                area.w - 16.0f));
      } else {
         layout_.empty_state = false;
      }

      static const ImU32 palette[] = {IM_COL32(58, 92, 148, 255), IM_COL32(132, 76, 62, 255),
                                      IM_COL32(58, 118, 98, 255), IM_COL32(108, 82, 142, 255),
                                      IM_COL32(140, 112, 56, 255), IM_COL32(64, 100, 128, 255)};

      auto draw_tile = [&](ImDrawList *tdl, size_t index, const GameEntry *game,
                           size_t game_index, const ImVec2 &size) {
         const bool activated = ImGui::InvisibleButton("##tile", size);
         const ImVec2 rmin = ImGui::GetItemRectMin();
         const ImVec2 rmax = ImGui::GetItemRectMax();
         if (tile_rects_.size() <= index) {
            tile_rects_.resize(index + 1);
         }
         tile_rects_[index] = SDL_FRect{rmin.x, rmin.y, rmax.x - rmin.x, rmax.y - rmin.y};
         const bool focused = ImGui::IsItemFocused();
         const bool hovered = ImGui::IsItemHovered();
         if (focused || hovered) {
            grid_selected_ = index;
         }
         const bool selected = grid_selected_ == index;
         const ImVec2 icon_min = rmin;
         const ImVec2 icon_max(rmax.x, rmax.y - 26.0f);
         if (game != nullptr) {
            const uint32_t h = hash_text(game->core_id.empty() ? game->extension : game->core_id);
            const ImU32 base = palette[h % 6];
            tdl->AddRectFilled(icon_min, icon_max, base);

            // Real cover when resolvable, otherwise built-in pixel-art icon.
            bool drew_cover = false;
            if (auto cover_path = covers.resolve(*game)) {
               if (SDL_Texture *texture = cover_cache.acquire(ui.renderer(), *cover_path)) {
                  float tw = 0.0f;
                  float th = 0.0f;
                  if (SDL_GetTextureSize(texture, &tw, &th) && tw > 0.0f && th > 0.0f) {
                     const float scale = std::min((icon_max.x - icon_min.x) / tw,
                                                  (icon_max.y - icon_min.y) / th);
                     const float dw = tw * scale;
                     const float dh = th * scale;
                     const ImVec2 dmin(icon_min.x + (icon_max.x - icon_min.x - dw) * 0.5f,
                                       icon_min.y + (icon_max.y - icon_min.y - dh) * 0.5f);
                     tdl->AddImage(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(texture)),
                                   dmin, ImVec2(dmin.x + dw, dmin.y + dh));
                     drew_cover = true;
                  }
               }
            }
            if (!drew_cover) {
               draw_pixel_icon(tdl, icon_min, icon_max, (h & 1u) != 0, kTextPrimary,
                               scale_color(base, 0.42f), IM_COL32(214, 224, 240, 255),
                               scale_color(base, 1.45f));
               const std::string badge = to_upper_ascii(utf8::ascii_fold(game->extension));
               if (!badge.empty()) {
                  const float bw = std::min((icon_max.x - icon_min.x) * 0.5f, 56.0f);
                  const ImVec2 bmin(icon_max.x - bw - 4.0f, icon_min.y + 4.0f);
                  const ImVec2 bmax(icon_max.x - 4.0f, icon_min.y + 24.0f);
                  tdl->AddRectFilled(bmin, bmax, IM_COL32(16, 20, 30, 255));
                  tdl->AddRect(bmin, bmax, kBorder);
                  draw_text_centered(tdl, small, UiLayer::kSmallPx, bmin, bmax, kTextPrimary,
                                     badge);
               }
            }
            tdl->AddRect(icon_min, icon_max, selected ? kSelection : kBorder, 0.0f, 0,
                         selected ? 2.0f : 1.0f);
            if (selected) {
               tdl->AddRect(ImVec2(icon_min.x + 3.0f, icon_min.y + 3.0f),
                            ImVec2(icon_max.x - 3.0f, icon_max.y - 3.0f), kSelection);
            }
            const ImVec2 nmin(rmin.x + 2.0f, icon_max.y + 2.0f);
            const ImVec2 nmax(rmax.x - 2.0f, rmax.y);
            const std::string name = UiLayer::ellipsize(small, UiLayer::kSmallPx, game->name,
                                                        nmax.x - nmin.x);
            tdl->PushClipRect(nmin, nmax, true);
            draw_text_centered(tdl, small, UiLayer::kSmallPx, nmin, nmax,
                               selected ? kTextPrimary : kTextDim, name);
            tdl->PopClipRect();
            if (activated) {
               action.type = LibraryAction::Type::Launch;
               action.game_index = game_index;
            }
         } else {
            // "ADD GAME" tile: rescans configured import directories.
            tdl->AddRectFilled(icon_min, icon_max, IM_COL32(30, 58, 50, 255));
            tdl->AddRect(icon_min, icon_max, selected ? kSelection : kBorder, 0.0f, 0,
                         selected ? 2.0f : 1.0f);
            if (selected) {
               tdl->AddRect(ImVec2(icon_min.x + 3.0f, icon_min.y + 3.0f),
                            ImVec2(icon_max.x - 3.0f, icon_max.y - 3.0f), kSelection);
            }
            draw_text_centered(tdl, title, UiLayer::kTitlePx, icon_min, icon_max, kTextPrimary,
                               "+");
            const ImVec2 nmin(rmin.x + 2.0f, icon_max.y + 2.0f);
            const ImVec2 nmax(rmax.x - 2.0f, rmax.y);
            tdl->PushClipRect(nmin, nmax, true);
            draw_text_centered(tdl, small, UiLayer::kSmallPx, nmin, nmax,
                               selected ? kTextPrimary : kTextDim, "ADD GAME");
            tdl->PopClipRect();
            if (activated) {
               action.type = LibraryAction::Type::Rescan;
            }
         }
      };

      if (total > 0) {
         if (layout_.empty_state) {
            ImGui::SetCursorScreenPos(
                ImVec2(layout_.empty_tile_rect.x, layout_.empty_tile_rect.y));
            ImGui::PushID(2000);
            draw_tile(dl, 0, nullptr, 0, ImVec2(layout_.tile_w, layout_.tile_h));
            ImGui::PopID();
         } else {
            ImGui::SetCursorScreenPos(
                ImVec2(layout_.grid_area.x, layout_.grid_area.y));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::BeginChild("##grid", ImVec2(layout_.grid_area.w, layout_.grid_area.h), 0,
                              ImGuiWindowFlags_NoBackground);
            ImDrawList *gdl = ImGui::GetWindowDrawList();
            const float avail_w = std::max(80.0f, ImGui::GetContentRegionAvail().x);
            const int cols = std::clamp(static_cast<int>(std::floor(avail_w / 140.0f)), 2, 6);
            const float tile_w = (avail_w - gap * static_cast<float>(cols - 1)) /
                                 static_cast<float>(cols);
            const float tile_h = std::clamp(tile_w * 0.80f + 30.0f, 96.0f, 200.0f);
            layout_.cols = cols;
            layout_.gap = gap;
            layout_.tile_w = tile_w;
            layout_.tile_h = tile_h;
            for (int i = 0; i < total; ++i) {
               const int row = i / cols;
               const int col = i % cols;
               ImGui::SetCursorPos(ImVec2(static_cast<float>(col) * (tile_w + gap),
                                          static_cast<float>(row) * (tile_h + gap)));
               ImGui::PushID(static_cast<int>(i));
               const bool is_game = i < static_cast<int>(visible.size());
               const GameEntry *game = is_game ? &games[visible[static_cast<size_t>(i)]] : nullptr;
               const size_t game_index = is_game ? visible[static_cast<size_t>(i)] : 0;
               draw_tile(gdl, static_cast<size_t>(i), game, game_index, ImVec2(tile_w, tile_h));
               ImGui::PopID();
            }
            layout_.grid_scroll_y = ImGui::GetScrollY();
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
         }
      }
   }

   // --- Status line ---------------------------------------------------------
   std::string status_text = status_;
   if (status_text.empty()) {
      if (settings_active()) {
         status_text = "SYSTEM SETTINGS";
      } else {
         const auto visible = visible_games(games);
         const int selected = selected_game(games);
         if (!trim(search_).empty()) {
            status_text = "RESULTS: " + std::to_string(visible.size()) + " IN " +
                          active_tab_label();
         } else if (selected >= 0) {
            const GameEntry &game = games[static_cast<size_t>(selected)];
            status_text = game.name + " | " + game.extension + " | " +
                          (game.core_id.empty() ? std::string("NO-CORE") : game.core_id);
         } else if (tile_count(games) > 0) {
            status_text = "ADD GAME / RESCAN IMPORT DIR";
         }
      }
   }
   if (!status_text.empty()) {
      const SDL_FRect &sa = layout_.status_area;
      const std::string line = UiLayer::ellipsize(body, UiLayer::kBodyPx, status_text, sa.w);
      const ImVec2 ts = UiLayer::text_size(body, UiLayer::kBodyPx, line);
      draw_text_left(dl, body, UiLayer::kBodyPx,
                     ImVec2(sa.x, sa.y + (sa.h - ts.y) * 0.5f),
                     status_.empty() ? kTextDim : kTextAccent, line);
   }

   // --- Bottom bar: search field on core tabs, key hints on settings ---------
   const SDL_FRect &bar = layout_.search_rect;
   if (settings_active()) {
      dl->AddRectFilled(ImVec2(bar.x, bar.y), ImVec2(bar.x + bar.w, bar.y + bar.h),
                        IM_COL32(24, 27, 38, 255), 6.0f);
      dl->AddRect(ImVec2(bar.x, bar.y), ImVec2(bar.x + bar.w, bar.y + bar.h), kBorder, 6.0f);
      const std::string hint =
          "UP/DOWN SELECT   ENTER APPLY   LEFT/RIGHT SWITCH   F5 EXIT";
      draw_text_centered(dl, small, UiLayer::kSmallPx, ImVec2(bar.x, bar.y),
                         ImVec2(bar.x + bar.w, bar.y + bar.h), kTextDim,
                         UiLayer::ellipsize(small, UiLayer::kSmallPx, hint, bar.w - 20.0f));
   } else {
      dl->AddRectFilled(ImVec2(bar.x, bar.y), ImVec2(bar.x + bar.w, bar.y + bar.h),
                        IM_COL32(26, 30, 42, 255), 6.0f);
      const std::string prefix = "SEARCH:";
      const ImVec2 prefix_size = UiLayer::text_size(body, UiLayer::kBodyPx, prefix);
      draw_text_left(dl, body, UiLayer::kBodyPx,
                     ImVec2(bar.x + 12.0f, bar.y + (bar.h - prefix_size.y) * 0.5f), kTextDim,
                     prefix);
      const float input_x = bar.x + 12.0f + prefix_size.x + 10.0f;
      const float suffix_w = 40.0f;
      const float input_w = std::max(40.0f, bar.x + bar.w - suffix_w - input_x);

      // "/" focuses the search box from anywhere on the library screen.
      if (!search_focused_ && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Slash, false)) {
         focus_search_request_ = true;
      }
      ImGui::SetCursorScreenPos(ImVec2(input_x, bar.y + (bar.h - 30.0f) * 0.5f));
      ImGui::SetNextItemWidth(input_w);
      ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(26 / 255.0f, 30 / 255.0f, 42 / 255.0f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_FrameBgHovered,
                            ImVec4(32 / 255.0f, 38 / 255.0f, 52 / 255.0f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_FrameBgActive,
                            ImVec4(34 / 255.0f, 40 / 255.0f, 56 / 255.0f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
      if (focus_search_request_) {
         ImGui::SetKeyboardFocusHere();
         focus_search_request_ = false;
      }
      const bool entered = ImGui::InputTextWithHint(
          "##search", "type to filter...", search_buf_, sizeof(search_buf_),
          ImGuiInputTextFlags_EscapeClearsAll | ImGuiInputTextFlags_EnterReturnsTrue);
      search_focused_ = ImGui::IsItemActive();
      const bool edited = ImGui::IsItemEdited();
      ImGui::PopStyleColor(4);
      search_.assign(search_buf_);
      if (edited) {
         grid_selected_ = 0;
         clamp_grid(games);
      }
      if (entered) {
         const auto results = visible_games(games);
         if (!results.empty()) {
            action.type = LibraryAction::Type::Launch;
            action.game_index = results.front();
         }
      }
      dl->AddRect(ImVec2(bar.x, bar.y), ImVec2(bar.x + bar.w, bar.y + bar.h),
                  search_focused_ ? kSelection : kBorder, 6.0f, 0,
                  search_focused_ ? 2.0f : 1.0f);
      const std::string suffix = "[/]";
      const ImVec2 suffix_size = UiLayer::text_size(small, UiLayer::kSmallPx, suffix);
      draw_text_left(dl, small, UiLayer::kSmallPx,
                     ImVec2(bar.x + bar.w - 12.0f - suffix_size.x,
                            bar.y + (bar.h - suffix_size.y) * 0.5f),
                     kTextDim, suffix);
   }

   if (ImGui::IsKeyPressed(ImGuiKey_F5, false)) {
      action.type = LibraryAction::Type::Exit;
   }

   ImGui::End();
   ImGui::PopStyleVar();
   return action;
}

} // namespace fonetro
