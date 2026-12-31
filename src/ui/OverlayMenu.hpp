#pragma once

#include "ui/UiLayer.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace fonetro {

struct MenuRow {
   std::string text;
   std::string id;
};

enum class MenuScreen { None, Library, InGame };

// In-game / library overlay menu rendered with Dear ImGui (T5.4). Main owns the
// action dispatch: render() returns the activated row id when the user clicks a
// row or presses Enter/Space; Up/Down (and W/S) / hover move the selection.
class OverlayMenu {
public:
   void open(MenuScreen screen, std::vector<MenuRow> rows);
   void close();
   bool visible() const { return screen_ != MenuScreen::None; }
   MenuScreen screen() const { return screen_; }
   size_t selected() const { return selected_; }
   const std::string &selected_id() const;
   void move(int delta);
   void set_status(const std::string &status) { status_ = status; }
   const std::string &status() const { return status_; }

   std::string render(UiLayer &ui, int win_w, int win_h, SafeInsets safe = {});

private:
   MenuScreen screen_ = MenuScreen::None;
   std::vector<MenuRow> rows_;
   size_t selected_ = 0;
   std::string status_;
};

} // namespace fonetro
