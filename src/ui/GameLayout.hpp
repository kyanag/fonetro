#pragma once

#include <string>
#include <utility>

namespace fonetro {

struct RectF {
   float x = 0.0f;
   float y = 0.0f;
   float w = 0.0f;
   float h = 0.0f;
};

struct GameLayoutResult {
   RectF viewport;    // game area only, integer scaled at the effective scale
   RectF keypad_area; // software shell, added outside the game area
   bool keypad_on_side = false;
};

// Value of the game-scale setting that asks the host to derive the largest
// integer scale that fits the available area together with the virtual keypad.
constexpr int kAutoGameScale = 0;

bool is_auto_game_scale(int scale);

// Picks the largest integer scale (>= 1) whose game area plus the virtual
// keypad shell fits inside avail_w x avail_h pixels. Accounts for game aspect
// (portrait stacks the keypad below, landscape puts it on the side), keypad
// visibility and preset shell proportions.
int compute_auto_scale(int avail_w, int avail_h, int base_w, int base_h,
                       bool keypad_visible, const std::string &preset);

// Window size = game at scale x native resolution + extra shell size.
std::pair<int, int> compute_window_size(int base_w, int base_h, int scale,
                                        bool keypad_visible, const std::string &preset);

// Window surplus beyond the fixed game area belongs to the shell, never to the game.
GameLayoutResult compute_game_layout(int win_w, int win_h, int base_w, int base_h,
                                     int scale, bool keypad_visible,
                                     const std::string &preset);

// Integer scale capped at max_scale (default 2): never fill available height.
int compute_game_scale(int viewport_w, int viewport_h, int base_w, int base_h,
                       int max_scale);

} // namespace fonetro
