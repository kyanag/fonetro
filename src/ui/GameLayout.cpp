#include "GameLayout.hpp"

#include <algorithm>
#include <cmath>

namespace fonetro {

namespace {

constexpr float kSideShellFraction = 0.38f;

float shell_fraction(const std::string &preset)
{
   return (preset == "compact") ? 0.34f : 0.42f;
}

} // namespace

bool is_auto_game_scale(int scale)
{
   return scale <= kAutoGameScale;
}

int compute_auto_scale(int avail_w, int avail_h, int base_w, int base_h,
                       bool keypad_visible, const std::string &preset)
{
   if (base_w <= 0 || base_h <= 0 || avail_w <= 0 || avail_h <= 0) {
      return 1;
   }
   // Window size grows monotonically with scale, so probe upward from 2x and
   // keep the last scale whose total footprint (game + keypad shell) fits.
   // Using compute_window_size() keeps the rounding identical to the actual
   // window sizing path, avoiding off-by-one-pixel rejections.
   int best = 1;
   constexpr int kMaxAutoScale = 64;
   for (int scale = 2; scale <= kMaxAutoScale; ++scale) {
      const auto [win_w, win_h] =
          compute_window_size(base_w, base_h, scale, keypad_visible, preset);
      if (win_w > avail_w || win_h > avail_h) {
         break;
      }
      best = scale;
   }
   return best;
}

std::pair<int, int> compute_window_size(int base_w, int base_h, int scale,
                                        bool keypad_visible, const std::string &preset)
{
   const int game_w = base_w * scale;
   const int game_h = base_h * scale;
   if (!keypad_visible) {
      return {game_w, game_h};
   }
   if (base_w > base_h) {
      return {game_w + static_cast<int>(std::lround(game_w * kSideShellFraction)), game_h};
   }
   return {game_w, game_h + static_cast<int>(std::lround(game_h * shell_fraction(preset)))};
}

GameLayoutResult compute_game_layout(int win_w, int win_h, int base_w, int base_h,
                                     int scale, bool keypad_visible,
                                     const std::string &preset)
{
   (void)preset;
   GameLayoutResult result;
   result.keypad_on_side = base_w > base_h;
   const float game_w = static_cast<float>(base_w * scale);
   const float game_h = static_cast<float>(base_h * scale);
   const float vp_w = std::min(game_w, static_cast<float>(win_w));
   const float vp_h = std::min(game_h, static_cast<float>(win_h));

   if (result.keypad_on_side) {
      result.viewport = {0.0f, (win_h - vp_h) / 2.0f, vp_w, vp_h};
      result.keypad_area = keypad_visible
                               ? RectF{vp_w, 0.0f, std::max(0.0f, win_w - vp_w),
                                       static_cast<float>(win_h)}
                               : RectF{};
   } else {
      result.viewport = {(win_w - vp_w) / 2.0f, 0.0f, vp_w, vp_h};
      result.keypad_area = keypad_visible
                               ? RectF{0.0f, vp_h, static_cast<float>(win_w),
                                       std::max(0.0f, win_h - vp_h)}
                               : RectF{};
   }
   return result;
}

int compute_game_scale(int viewport_w, int viewport_h, int base_w, int base_h,
                       int max_scale)
{
   const int fit = std::max(1, std::min(viewport_w / base_w, viewport_h / base_h));
   return std::max(1, std::min(max_scale, fit));
}

} // namespace fonetro
