#include "input/KeyboardMap.hpp"
#include "libretro.h"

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
   // Arrow keys and WASD produce the same libretro directional keycodes.
   check(sdl_key_to_retrok(SDLK_UP) == RETROK_UP &&
             sdl_key_to_retrok(SDLK_W) == RETROK_UP,
         "UP and W map to RETROK_UP");
   check(sdl_key_to_retrok(SDLK_DOWN) == RETROK_DOWN &&
             sdl_key_to_retrok(SDLK_S) == RETROK_DOWN,
         "DOWN and S map to RETROK_DOWN");
   check(sdl_key_to_retrok(SDLK_LEFT) == RETROK_LEFT &&
             sdl_key_to_retrok(SDLK_A) == RETROK_LEFT,
         "LEFT and A map to RETROK_LEFT");
   check(sdl_key_to_retrok(SDLK_RIGHT) == RETROK_RIGHT &&
             sdl_key_to_retrok(SDLK_D) == RETROK_RIGHT,
         "RIGHT and D map to RETROK_RIGHT");

   // And the same RetroPad directional bits (single-path input, no duplicates).
   const uint16_t up_bit = 1u << RETRO_DEVICE_ID_JOYPAD_UP;
   const uint16_t down_bit = 1u << RETRO_DEVICE_ID_JOYPAD_DOWN;
   const uint16_t left_bit = 1u << RETRO_DEVICE_ID_JOYPAD_LEFT;
   const uint16_t right_bit = 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT;
   check(sdl_key_to_pad_bit(SDLK_UP) == up_bit &&
             sdl_key_to_pad_bit(SDLK_W) == up_bit,
         "UP and W map to RetroPad UP");
   check(sdl_key_to_pad_bit(SDLK_DOWN) == down_bit &&
             sdl_key_to_pad_bit(SDLK_S) == down_bit,
         "DOWN and S map to RetroPad DOWN");
   check(sdl_key_to_pad_bit(SDLK_LEFT) == left_bit &&
             sdl_key_to_pad_bit(SDLK_A) == left_bit,
         "LEFT and A map to RetroPad LEFT");
   check(sdl_key_to_pad_bit(SDLK_RIGHT) == right_bit &&
             sdl_key_to_pad_bit(SDLK_D) == right_bit,
         "RIGHT and D map to RetroPad RIGHT");

   check(sdl_key_to_retrok(SDLK_5) == RETROK_5 &&
             sdl_key_to_retrok(SDLK_Q) == RETROK_q &&
             sdl_key_to_retrok(SDLK_E) == RETROK_e &&
             sdl_key_to_retrok(SDLK_RETURN) == RETROK_RETURN,
         "T9 / softkey / return keycodes preserved");
   check(sdl_key_to_retrok(SDLK_Z) == RETROK_z &&
             sdl_key_to_retrok(SDLK_X) == RETROK_x,
         "ordinary letters outside WASD preserved");
   check(sdl_modifiers_to_retro(SDL_KMOD_SHIFT | SDL_KMOD_CTRL) ==
             (RETROKMOD_SHIFT | RETROKMOD_CTRL),
         "modifiers converted");

   // Physical keyboard events must never set retro_key and pad_bit together:
   // a core consuming both callbacks and RetroPad would act on one press twice.
   const InputEvent cb_down =
       make_physical_key_event(SDLK_DOWN, true, SDL_KMOD_NUM, true);
   check(cb_down.down && cb_down.retro_key == RETROK_DOWN &&
             cb_down.pad_bit == 0 && cb_down.modifiers == RETROKMOD_NUMLOCK,
         "callback core gets keyboard-only DOWN with modifiers");
   const InputEvent pad_down =
       make_physical_key_event(SDLK_DOWN, true, SDL_KMOD_NUM, false);
   check(pad_down.down && pad_down.retro_key == 0 &&
             pad_down.pad_bit == down_bit,
         "joypad core gets RetroPad-only DOWN");
   const InputEvent digit =
       make_physical_key_event(SDLK_5, true, 0, false);
   check(digit.retro_key == RETROK_5 && digit.pad_bit == 0,
         "digits fall back to keyboard polling path");
   const InputEvent shift =
       make_physical_key_event(SDLK_LSHIFT, true, 0, true);
   check(shift.retro_key == 0 &&
             shift.pad_bit == (1u << RETRO_DEVICE_ID_JOYPAD_L),
         "keys without a RETROK code fall back to RetroPad");
   const SDL_Keycode all_keys[] = {SDLK_UP,    SDLK_DOWN,   SDLK_LEFT,
                                   SDLK_RIGHT, SDLK_W,      SDLK_S,
                                   SDLK_A,     SDLK_D,      SDLK_RETURN,
                                   SDLK_5,     SDLK_LSHIFT, SDLK_Z};
   for (SDL_Keycode k : all_keys) {
      for (bool cb : {false, true}) {
         const InputEvent ev = make_physical_key_event(k, true, 0, cb);
         check((ev.retro_key != 0) != (ev.pad_bit != 0) ||
                   (ev.retro_key == 0 && ev.pad_bit == 0),
               "physical key uses at most one libretro input path");
      }
   }

   // Physical key -> virtual keypad key mapping for on-screen feedback.
   check(sdl_key_to_virtual_key(SDLK_0) == VirtualKey::KEY_0 &&
             sdl_key_to_virtual_key(SDLK_9) == VirtualKey::KEY_9 &&
             sdl_key_to_virtual_key(SDLK_KP_5) == VirtualKey::KEY_5,
         "top-row and numpad digits map to KEY_0..KEY_9");
   check(sdl_key_to_virtual_key(SDLK_UP) == VirtualKey::UP &&
             sdl_key_to_virtual_key(SDLK_W) == VirtualKey::UP &&
             sdl_key_to_virtual_key(SDLK_DOWN) == VirtualKey::DOWN &&
             sdl_key_to_virtual_key(SDLK_S) == VirtualKey::DOWN &&
             sdl_key_to_virtual_key(SDLK_LEFT) == VirtualKey::LEFT &&
             sdl_key_to_virtual_key(SDLK_A) == VirtualKey::LEFT &&
             sdl_key_to_virtual_key(SDLK_RIGHT) == VirtualKey::RIGHT &&
             sdl_key_to_virtual_key(SDLK_D) == VirtualKey::RIGHT,
         "arrows and WASD map to virtual D-pad keys");
   check(sdl_key_to_virtual_key(SDLK_RETURN) == VirtualKey::OK &&
             sdl_key_to_virtual_key(SDLK_KP_ENTER) == VirtualKey::OK &&
             sdl_key_to_virtual_key(SDLK_BACKSPACE) == VirtualKey::CLEAR &&
             sdl_key_to_virtual_key(SDLK_TAB) == VirtualKey::SEND &&
             sdl_key_to_virtual_key(SDLK_Q) == VirtualKey::SOFT_LEFT &&
             sdl_key_to_virtual_key(SDLK_E) == VirtualKey::SOFT_RIGHT,
         "Enter/Backspace/Tab/Q/E map to OK/CLEAR/SEND/soft keys");
   check(sdl_key_to_virtual_key(SDLK_ASTERISK) == VirtualKey::STAR &&
             sdl_key_to_virtual_key(SDLK_KP_MULTIPLY) == VirtualKey::STAR &&
             sdl_key_to_virtual_key(SDLK_HASH) == VirtualKey::POUND,
         "*/# map to STAR/POUND");
   check(!sdl_key_to_virtual_key(SDLK_ESCAPE).has_value() &&
             !sdl_key_to_virtual_key(SDLK_F5).has_value() &&
             !sdl_key_to_virtual_key(SDLK_Z).has_value(),
         "host keys and unmapped letters have no virtual keypad feedback");
   check(virtual_key_bit(VirtualKey::KEY_0) == 1u &&
             virtual_key_bit(VirtualKey::CLEAR) == (1u << 22),
         "virtual_key_bit assigns distinct single bits (23 keys fit uint32)");

   if (g_failures == 0) {
      std::cout << "PASS: host keyboard map (arrows + WASD + T9 + virtual keypad feedback)\n";
   }
   return g_failures == 0 ? 0 : 1;
}
