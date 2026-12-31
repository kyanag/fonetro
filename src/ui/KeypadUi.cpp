#include "KeypadUi.hpp"

#include "ui/UiLayer.hpp"

#include <imgui.h>

#include <algorithm>
#include <cfloat>

namespace fonetro {

KeypadInteraction render_keypad(UiLayer &ui, const SDL_FRect &area,
                                const KeypadLayout &layout, KeypadMode mode,
                                const std::optional<VirtualKey> &active_key,
                                uint32_t highlight_mask, bool interactive)
{
   KeypadInteraction interaction;
   if (area.w <= 0.0f || area.h <= 0.0f || layout.keys.empty()) {
      return interaction;
   }
   (void)mode;
   ImGui::SetNextWindowPos(ImVec2(area.x, area.y));
   ImGui::SetNextWindowSize(ImVec2(area.w, area.h));
   ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
   ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
   ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(18 / 255.0f, 20 / 255.0f, 26 / 255.0f, 0.94f));
   ImGui::Begin("##fonetro_keypad", nullptr,
                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                    ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNavInputs |
                    ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoFocusOnAppearing |
                    ImGuiWindowFlags_NoBringToFrontOnFocus);
   ImDrawList *dl = ImGui::GetWindowDrawList();
   ImFont *body = ui.font_body();
   ImFont *small = ui.font_small();
   const float legend_h = 0.0f;
   (void)legend_h;

   for (const KeyRect &key : layout.keys) {
      const ImVec2 pmin(area.x + key.x * area.w, area.y + key.y * area.h);
      const ImVec2 pmax(area.x + (key.x + key.w) * area.w, area.y + (key.y + key.h) * area.h);
      const float w = std::max(1.0f, pmax.x - pmin.x - 4.0f);
      const float h = std::max(1.0f, pmax.y - pmin.y - 4.0f);
      ImGui::SetCursorScreenPos(ImVec2(pmin.x + 2.0f, pmin.y + 2.0f));
      ImGui::PushID(static_cast<int>(key.key));
      const bool pressed = ImGui::InvisibleButton("##key", ImVec2(w, h));
      (void)pressed;
      const bool physical_highlight = (highlight_mask & virtual_key_bit(key.key)) != 0;
      const bool is_active = ImGui::IsItemActive() || physical_highlight ||
                             (active_key.has_value() && *active_key == key.key);
      if (interactive) {
         if (ImGui::IsItemActivated()) {
            interaction.pressed = key.key;
         }
         if (ImGui::IsItemDeactivated()) {
            interaction.released = key.key;
         }
      }
      const ImVec2 rmin = ImGui::GetItemRectMin();
      const ImVec2 rmax = ImGui::GetItemRectMax();
      dl->AddRectFilled(rmin, rmax,
                        is_active ? IM_COL32(90, 130, 180, 255) : IM_COL32(48, 56, 72, 255), 6.0f);
      dl->AddRect(rmin, rmax, is_active ? IM_COL32(255, 205, 80, 255) : IM_COL32(120, 140, 170, 255),
                  6.0f);
      const char *label = virtual_key_label(key.key);
      const std::string text(label != nullptr ? label : "");
      ImFont *font = body;
      float px = UiLayer::kBodyPx;
      ImVec2 ts = UiLayer::text_size(font, px, text);
      if (ts.x > (rmax.x - rmin.x) - 8.0f || ts.y > (rmax.y - rmin.y) - 4.0f) {
         font = small;
         px = UiLayer::kSmallPx;
         ts = UiLayer::text_size(font, px, text);
      }
      dl->AddText(font, px,
                  ImVec2(rmin.x + (rmax.x - rmin.x - ts.x) * 0.5f,
                         rmin.y + (rmax.y - rmin.y - ts.y) * 0.5f),
                  IM_COL32(235, 240, 250, 255), text.c_str(), text.c_str() + text.size());
      ImGui::PopID();
   }

   ImGui::End();
   ImGui::PopStyleColor();
   ImGui::PopStyleVar(2);
   return interaction;
}

} // namespace fonetro
