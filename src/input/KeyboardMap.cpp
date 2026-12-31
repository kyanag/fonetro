#include "KeyboardMap.hpp"

#include "libretro.h"

#include <unordered_map>

namespace fonetro {

namespace {

const std::unordered_map<SDL_Keycode, unsigned> k_pad_map = {
    {SDLK_UP, RETRO_DEVICE_ID_JOYPAD_UP},
    {SDLK_DOWN, RETRO_DEVICE_ID_JOYPAD_DOWN},
    {SDLK_LEFT, RETRO_DEVICE_ID_JOYPAD_LEFT},
    {SDLK_RIGHT, RETRO_DEVICE_ID_JOYPAD_RIGHT},
    {SDLK_W, RETRO_DEVICE_ID_JOYPAD_UP},
    {SDLK_S, RETRO_DEVICE_ID_JOYPAD_DOWN},
    {SDLK_A, RETRO_DEVICE_ID_JOYPAD_LEFT},
    {SDLK_D, RETRO_DEVICE_ID_JOYPAD_RIGHT},
    {SDLK_Z, RETRO_DEVICE_ID_JOYPAD_B},
    {SDLK_X, RETRO_DEVICE_ID_JOYPAD_A},
    {SDLK_RETURN, RETRO_DEVICE_ID_JOYPAD_START},
    {SDLK_BACKSPACE, RETRO_DEVICE_ID_JOYPAD_SELECT},
    {SDLK_LSHIFT, RETRO_DEVICE_ID_JOYPAD_L},
    {SDLK_RSHIFT, RETRO_DEVICE_ID_JOYPAD_R},
};

} // namespace

unsigned sdl_key_to_retrok(SDL_Keycode key)
{
   switch (key) {
   case SDLK_UP: return RETROK_UP;
   case SDLK_DOWN: return RETROK_DOWN;
   case SDLK_LEFT: return RETROK_LEFT;
   case SDLK_RIGHT: return RETROK_RIGHT;
   case SDLK_W: return RETROK_UP;
   case SDLK_A: return RETROK_LEFT;
   case SDLK_S: return RETROK_DOWN;
   case SDLK_D: return RETROK_RIGHT;
   default: break;
   }
   if (key >= SDLK_0 && key <= SDLK_9) {
      return RETROK_0 + static_cast<unsigned>(key - SDLK_0);
   }
   if (key >= SDLK_A && key <= SDLK_Z) {
      return RETROK_a + static_cast<unsigned>(key - SDLK_A);
   }
   switch (key) {
   case SDLK_KP_0: return RETROK_KP0;
   case SDLK_KP_1: return RETROK_KP1;
   case SDLK_KP_2: return RETROK_KP2;
   case SDLK_KP_3: return RETROK_KP3;
   case SDLK_KP_4: return RETROK_KP4;
   case SDLK_KP_5: return RETROK_KP5;
   case SDLK_KP_6: return RETROK_KP6;
   case SDLK_KP_7: return RETROK_KP7;
   case SDLK_KP_8: return RETROK_KP8;
   case SDLK_KP_9: return RETROK_KP9;
   case SDLK_KP_MULTIPLY: return RETROK_KP_MULTIPLY;
   case SDLK_KP_PLUS: return RETROK_KP_PLUS;
   case SDLK_KP_MINUS: return RETROK_KP_MINUS;
   case SDLK_BACKSPACE: return RETROK_BACKSPACE;
   case SDLK_RETURN: return RETROK_RETURN;
   case SDLK_ESCAPE: return RETROK_ESCAPE;
   case SDLK_SPACE: return RETROK_SPACE;
   default: return RETROK_UNKNOWN;
   }
}

uint16_t sdl_key_to_pad_bit(SDL_Keycode key)
{
   const auto it = k_pad_map.find(key);
   return it != k_pad_map.end() ? static_cast<uint16_t>(1u << it->second) : 0;
}

InputEvent make_physical_key_event(SDL_Keycode key, bool down, SDL_Keymod mod,
                                   bool keyboard_callback_registered)
{
   const uint32_t retro_key = sdl_key_to_retrok(key);
   const uint16_t pad_bit = sdl_key_to_pad_bit(key);
   const bool use_keyboard = keyboard_callback_registered
                                 ? retro_key != 0
                                 : (pad_bit == 0 && retro_key != 0);
   InputEvent event;
   event.down = down;
   if (use_keyboard) {
      event.retro_key = retro_key;
      event.modifiers = sdl_modifiers_to_retro(mod);
   } else {
      event.pad_bit = pad_bit;
   }
   return event;
}

std::optional<VirtualKey> sdl_key_to_virtual_key(SDL_Keycode key)
{
   if (key >= SDLK_0 && key <= SDLK_9) {
      return static_cast<VirtualKey>(static_cast<unsigned>(VirtualKey::KEY_0) +
                                     static_cast<unsigned>(key - SDLK_0));
   }
   switch (key) {
   case SDLK_KP_0: return VirtualKey::KEY_0;
   case SDLK_KP_1: return VirtualKey::KEY_1;
   case SDLK_KP_2: return VirtualKey::KEY_2;
   case SDLK_KP_3: return VirtualKey::KEY_3;
   case SDLK_KP_4: return VirtualKey::KEY_4;
   case SDLK_KP_5: return VirtualKey::KEY_5;
   case SDLK_KP_6: return VirtualKey::KEY_6;
   case SDLK_KP_7: return VirtualKey::KEY_7;
   case SDLK_KP_8: return VirtualKey::KEY_8;
   case SDLK_KP_9: return VirtualKey::KEY_9;
   case SDLK_UP:
   case SDLK_W: return VirtualKey::UP;
   case SDLK_DOWN:
   case SDLK_S: return VirtualKey::DOWN;
   case SDLK_LEFT:
   case SDLK_A: return VirtualKey::LEFT;
   case SDLK_RIGHT:
   case SDLK_D: return VirtualKey::RIGHT;
   case SDLK_RETURN:
   case SDLK_KP_ENTER: return VirtualKey::OK;
   case SDLK_BACKSPACE: return VirtualKey::CLEAR;
   case SDLK_TAB: return VirtualKey::SEND;
   case SDLK_Q: return VirtualKey::SOFT_LEFT;
   case SDLK_E: return VirtualKey::SOFT_RIGHT;
   case SDLK_ASTERISK:
   case SDLK_KP_MULTIPLY: return VirtualKey::STAR;
   case SDLK_HASH: return VirtualKey::POUND;
   default: return std::nullopt;
   }
}

uint16_t sdl_modifiers_to_retro(uint32_t mod)
{
   uint16_t out = 0;
   if (mod & SDL_KMOD_SHIFT) out |= RETROKMOD_SHIFT;
   if (mod & SDL_KMOD_CTRL) out |= RETROKMOD_CTRL;
   if (mod & SDL_KMOD_ALT) out |= RETROKMOD_ALT;
   if (mod & SDL_KMOD_GUI) out |= RETROKMOD_META;
   if (mod & SDL_KMOD_NUM) out |= RETROKMOD_NUMLOCK;
   if (mod & SDL_KMOD_CAPS) out |= RETROKMOD_CAPSLOCK;
   if (mod & SDL_KMOD_SCROLL) out |= RETROKMOD_SCROLLOCK;
   return out;
}

} // namespace fonetro
