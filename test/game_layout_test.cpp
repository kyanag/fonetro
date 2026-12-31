#include "ui/GameLayout.hpp"

#include <iostream>
#include <string>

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

} // namespace

int main()
{
   // Portrait core 240x320 at default 2x: game is 480x640, shell height is extra.
   const auto [win_w, win_h] = compute_window_size(240, 320, 2, true, "classic");
   check(win_w == 480 && win_h == 640 + 269,
         "window = 2x game (480x640) + 269px shell");

   const auto portrait = compute_game_layout(win_w, win_h, 240, 320, 2, true, "classic");
   check(!portrait.keypad_on_side, "portrait layout puts keypad below game");
   check(portrait.viewport.x == 0 && portrait.viewport.y == 0 &&
             portrait.viewport.w == 480 && portrait.viewport.h == 640,
         "game viewport is exactly 2x native, not full window height");
   check(portrait.keypad_area.y == 640 && portrait.keypad_area.h == 269,
         "shell height added below game area");

   // Extra window height goes to the shell, never stretches the game.
   const auto tall = compute_game_layout(480, 1100, 240, 320, 2, true, "classic");
   check(tall.viewport.h == 640 && tall.keypad_area.y == 640 &&
             tall.keypad_area.h == 460,
         "resizing taller expands only the shell");

   const auto no_keypad = compute_window_size(240, 320, 2, false, "classic");
   check(no_keypad.first == 480 && no_keypad.second == 640,
         "hiding keypad leaves exactly the 2x game window");
   const auto hidden = compute_game_layout(480, 640, 240, 320, 2, false, "classic");
   check(hidden.viewport.h == 640 && hidden.keypad_area.w == 0 &&
             hidden.keypad_area.h == 0,
         "hidden keypad yields zero shell area");

   const auto compact = compute_window_size(240, 320, 2, true, "compact");
   check(compact.first == 480 && compact.second == 640 + 218,
         "compact preset has its own extra shell height");

   // Landscape core 320x240 at 2x: shell takes extra width on the right.
   const auto [land_w, land_h] = compute_window_size(320, 240, 2, true, "classic");
   check(land_w == 640 + 243 && land_h == 480,
         "landscape window = 2x game (640x480) + 243px side shell");
   const auto landscape = compute_game_layout(land_w, land_h, 320, 240, 2, true, "classic");
   check(landscape.keypad_on_side && landscape.viewport.w == 640 &&
             landscape.viewport.h == 480 && landscape.keypad_area.x == 640 &&
             landscape.keypad_area.w == 243,
         "landscape shell is outside game width");

   check(compute_game_scale(960, 1280, 240, 320, 2) == 2,
         "game scale capped at 2 even when window is much larger");
   check(compute_game_scale(240, 320, 240, 320, 2) == 1,
         "game scale falls back to 1x when window is small");

   check(is_auto_game_scale(kAutoGameScale) && !is_auto_game_scale(1) &&
             !is_auto_game_scale(2),
         "auto scale sentinel recognized");

   // Auto scale: largest integer multiple whose game + keypad footprint fits.
   // Phone portrait 1200x2670 with a 240x320 game + classic keypad below:
   // 5x -> 1200x1600 game + 672px shell = 1200x2272, 6x would exceed both.
   check(compute_auto_scale(1200, 2670, 240, 320, true, "classic") == 5,
         "portrait phone auto scale picks 5x (game + bottom keypad)");
   // Same phone, landscape game 320x240: 5x -> 1600x1200 + 608px side shell.
   check(compute_auto_scale(2670, 1200, 320, 240, true, "classic") == 5,
         "landscape phone auto scale picks 5x (game + side keypad)");
   // Virtual keypad reserve actually constrains the choice: 480x800 fits 2x
   // without the keypad but only 1x with the classic bottom shell.
   check(compute_auto_scale(480, 800, 240, 320, true, "classic") == 1,
         "portrait auto scale reserves room for the bottom keypad");
   check(compute_auto_scale(480, 800, 240, 320, false, "classic") == 2,
         "hiding the keypad lets portrait auto scale grow");
   // Landscape 2400x1440: keypad on the side limits 6x to 5x.
   check(compute_auto_scale(2400, 1440, 320, 240, true, "classic") == 5,
         "landscape auto scale reserves room for the side keypad");
   check(compute_auto_scale(2400, 1440, 320, 240, false, "classic") == 6,
         "hiding the keypad lets landscape auto scale grow");
   // Compact preset reserves less shell height, so 480x880 fits 2x there
   // (858px total) while the classic preset needs 909px and stays at 1x.
   check(compute_auto_scale(480, 880, 240, 320, true, "classic") == 1 &&
             compute_auto_scale(480, 880, 240, 320, true, "compact") == 2,
         "compact keypad preset changes portrait auto-fit footprint");
   // Tiny area still yields at least 1x.
   check(compute_auto_scale(100, 100, 240, 320, true, "classic") == 1,
         "auto scale falls back to 1x in a tiny area");

   if (g_failures == 0) {
      std::cout << "PASS: fixed native scaling + auto-fit with keypad reserve\n";
   }
   return g_failures == 0 ? 0 : 1;
}
