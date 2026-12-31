#pragma once

#include "host/CoreThread.hpp"
#include "input/VirtualKeypad.hpp"

#include <SDL3/SDL_keycode.h>
#include <cstdint>
#include <optional>

namespace fonetro {

// Physical keyboard -> libretro keyboard keycode.
// Both arrow keys and WASD map to RETROK_UP/DOWN/LEFT/RIGHT so feature-phone
// cores that only understand directional keycodes (e.g. embed_mrp) work with
// either layout. UTF-32 text input is delivered separately via TEXT_INPUT.
unsigned sdl_key_to_retrok(SDL_Keycode key);

// Physical keyboard -> RetroPad button bit (1u << RETRO_DEVICE_ID_JOYPAD_*).
uint16_t sdl_key_to_pad_bit(SDL_Keycode key);

uint16_t sdl_modifiers_to_retro(uint32_t mod);

// Physical keyboard key -> virtual feature-phone keypad key, used to mirror
// physical presses on the on-screen keypad (visual input feedback). Returns
// nullopt for keys with no virtual counterpart (letters outside the mapped
// softkeys, host keys, modifiers, ...).
std::optional<VirtualKey> sdl_key_to_virtual_key(SDL_Keycode key);

// Build a physical-key InputEvent that uses exactly ONE libretro input path.
// Cores such as embed_mrp consume both SET_KEYBOARD_CALLBACK and
// RETRO_DEVICE_JOYPAD, so setting retro_key and pad_bit on the same event
// would deliver one physical press twice (e.g. move a menu two rows).
// With a keyboard-callback core the keyboard path is used; otherwise mapped
// keys go through RetroPad and keys without a pad equivalent (digits, etc.)
// go through the keyboard polling path.
InputEvent make_physical_key_event(SDL_Keycode key, bool down, SDL_Keymod mod,
                                   bool keyboard_callback_registered);

} // namespace fonetro
