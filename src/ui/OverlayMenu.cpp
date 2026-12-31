#include "OverlayMenu.hpp"

#include "ui/UiLayer.hpp"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace fonetro {

void OverlayMenu::open(MenuScreen screen, std::vector<MenuRow> rows)
{
   screen_ = screen;
   rows_ = std::move(rows);
   selected_ = 0;
}

void OverlayMenu::close()
{
   screen_ = MenuScreen::None;
   rows_.clear();
   status_.clear();
}

const std::string &OverlayMenu::selected_id() const
{
   static const std::string empty;
   return rows_.empty() ? empty : rows_[selected_].id;
}

void OverlayMenu::move(int delta)
{
   if (rows_.empty()) {
      return;
   }
   const int count = static_cast<int>(rows_.size());
   int next = static_cast<int>(selected_) + delta;
   while (next < 0) next += count;
   while (next >= count) next -= count;
   selected_ = static_cast<size_t>(next);
}

std::string OverlayMenu::render(UiLayer &ui, int win_w, int win_h, SafeInsets safe)
{
   std::string activated;
   if (screen_ == MenuScreen::None) {
      return activated;
   }
   const float full_w = win_w > 0 ? static_cast<float>(win_w) : ImGui::GetIO().DisplaySize.x;
   const float full_h = win_h > 0 ? static_cast<float>(win_h) : ImGui::GetIO().DisplaySize.y;
   // The dimmer covers the whole edge-to-edge window, while the panel itself
   // stays inside the OS safe area (status/navigation bars, cutouts, gestures).
   const float inset_left = std::clamp(safe.left, 0.0f, full_w);
   const float inset_top = std::clamp(safe.top, 0.0f, full_h);
   const float inset_right = std::clamp(safe.right, 0.0f, std::max(0.0f, full_w - inset_left));
   const float inset_bottom = std::clamp(safe.bottom, 0.0f, std::max(0.0f, full_h - inset_top));
   const float w = std::max(0.0f, full_w - inset_left - inset_right);
   const float h = std::max(0.0f, full_h - inset_top - inset_bottom);
   const bool library = screen_ == MenuScreen::Library;
   const float panel_w = w * (library ? 0.92f : 0.80f);
   const float panel_h = h * (library ? 0.88f : 0.72f);
   const ImVec2 panel_pos(inset_left + (w - panel_w) * 0.5f,
                          inset_top + (h - panel_h) * 0.5f);

   ImFont *body = ui.font_body();
   ImFont *small = ui.font_small();
   ImDrawList *fg = ImGui::GetForegroundDrawList();

   ImGuiIO &io = ImGui::GetIO();
   const bool menu_focused = !io.WantTextInput;
   if (menu_focused) {
      if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true) || ImGui::IsKeyPressed(ImGuiKey_W, true)) {
         move(-1);
      }
      if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true) || ImGui::IsKeyPressed(ImGuiKey_S, true)) {
         move(1);
      }
      if (!rows_.empty() &&
          (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
           ImGui::IsKeyPressed(ImGuiKey_Space, false) ||
           ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) {
         activated = rows_[selected_].id;
      }
   }

   // Dim the game behind the panel, then draw the panel with normal widgets.
   fg->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(full_w, full_h), IM_COL32(6, 8, 12, 140));

   ImGui::SetNextWindowPos(panel_pos);
   ImGui::SetNextWindowSize(ImVec2(panel_w, panel_h));
   ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 16.0f));
   ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(12 / 255.0f, 14 / 255.0f, 20 / 255.0f, 0.94f));
   ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(90 / 255.0f, 110 / 255.0f, 140 / 255.0f, 1.0f));
   ImGui::Begin("##fonetro_overlay_menu", nullptr,
                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse |
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNavInputs |
                    ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoBringToFrontOnFocus);

   ImDrawList *dl = ImGui::GetWindowDrawList();
   const ImVec2 content_min = ImGui::GetCursorScreenPos();
   const float content_w = ImGui::GetContentRegionAvail().x;
   const std::string title = library ? "FONETRO - GAME LIBRARY (Enter=launch, F5=quit)"
                                     : "FONETRO - MENU (Enter=select, F5=resume)";
   const ImVec2 title_size = UiLayer::text_size(body, UiLayer::kBodyPx, title);
   dl->AddText(body, UiLayer::kBodyPx, content_min, IM_COL32(220, 230, 245, 255), title.c_str(),
               title.c_str() + title.size());
   float y = content_min.y + title_size.y + 10.0f;
   dl->AddLine(ImVec2(content_min.x, y), ImVec2(content_min.x + content_w, y),
               IM_COL32(60, 70, 94, 255));
   y += 10.0f;

   const float row_h = 30.0f;
   const float status_h = status_.empty() ? 0.0f : 30.0f;
   const float rows_bottom = panel_pos.y + panel_h - 16.0f - status_h;
   const size_t max_rows =
       static_cast<size_t>(std::max(1.0f, std::floor((rows_bottom - y + 2.0f) / row_h)));
   const size_t first = (selected_ >= max_rows) ? (selected_ - max_rows + 1) : 0;
   for (size_t i = first; i < rows_.size() && i - first < max_rows; ++i) {
      const float row_y = y + static_cast<float>(i - first) * row_h;
      ImGui::SetCursorScreenPos(ImVec2(content_min.x, row_y));
      ImGui::PushID(static_cast<int>(i));
      ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
      const bool selected = i == selected_;
      ImGui::PushStyleColor(ImGuiCol_Header,
                            selected ? ImVec4(45 / 255.0f, 75 / 255.0f, 120 / 255.0f, 1.0f)
                                     : ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
      ImGui::PushStyleColor(ImGuiCol_HeaderHovered,
                            ImVec4(45 / 255.0f, 75 / 255.0f, 120 / 255.0f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_HeaderActive,
                            ImVec4(56 / 255.0f, 92 / 255.0f, 148 / 255.0f, 1.0f));
      const bool clicked =
          ImGui::Selectable("##row", selected, ImGuiSelectableFlags_AllowDoubleClick,
                            ImVec2(content_w, row_h - 2.0f));
      ImGui::PopStyleColor(3);
      ImGui::PopItemFlag();
      if (ImGui::IsItemHovered()) {
         selected_ = i;
      }
      const ImVec2 rmin = ImGui::GetItemRectMin();
      const ImVec2 rmax = ImGui::GetItemRectMax();
      const bool now_selected = selected_ == i;
      const std::string text =
          UiLayer::ellipsize(body, UiLayer::kBodyPx, rows_[i].text, rmax.x - rmin.x - 20.0f);
      const ImVec2 ts = UiLayer::text_size(body, UiLayer::kBodyPx, text);
      dl->PushClipRect(rmin, rmax, true);
      dl->AddText(body, UiLayer::kBodyPx,
                  ImVec2(rmin.x + 10.0f, rmin.y + (rmax.y - rmin.y - ts.y) * 0.5f),
                  now_selected ? IM_COL32(255, 255, 255, 255) : IM_COL32(190, 200, 220, 255),
                  text.c_str(), text.c_str() + text.size());
      dl->PopClipRect();
      ImGui::PopID();
      if (clicked) {
         selected_ = i;
         activated = rows_[i].id;
      }
   }

   if (!status_.empty()) {
      const std::string line =
          UiLayer::ellipsize(small, UiLayer::kSmallPx, status_, content_w);
      const ImVec2 ts = UiLayer::text_size(small, UiLayer::kSmallPx, line);
      const float sy = panel_pos.y + panel_h - 16.0f - ts.y;
      dl->PushClipRect(ImVec2(content_min.x, sy), ImVec2(content_min.x + content_w, sy + ts.y + 2.0f),
                       true);
      dl->AddText(small, UiLayer::kSmallPx, ImVec2(content_min.x, sy),
                  IM_COL32(255, 220, 130, 255), line.c_str(), line.c_str() + line.size());
      dl->PopClipRect();
   }

   ImGui::End();
   ImGui::PopStyleColor(2);
   ImGui::PopStyleVar();
   return activated;
}

} // namespace fonetro
