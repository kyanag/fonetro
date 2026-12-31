#pragma once

#include "host/CoreThread.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fonetro {

// Feature-phone keypad buttons drawn by the host in the SDL3 render layer.
// They never modify the core's video surface, preserving deterministic frames.
enum class VirtualKey {
   KEY_0, KEY_1, KEY_2, KEY_3, KEY_4,
   KEY_5, KEY_6, KEY_7, KEY_8, KEY_9,
   STAR, POUND,
   SOFT_LEFT, SOFT_RIGHT,
   UP, DOWN, LEFT, RIGHT, OK,
   VOL_UP, VOL_DOWN, SEND, CLEAR,
};

// Normalized [0,1] rectangle inside the keypad overlay area.
struct KeyRect {
   VirtualKey key;
   float x;
   float y;
   float w;
   float h;
};

struct KeypadLayout {
   std::string preset;
   bool landscape = false;
   std::vector<KeyRect> keys;
};

// Never inject a virtual key through both RetroPad and keyboard paths.
enum class KeypadMode { Keyboard, RetroPad };

// Bit mask helper for UI feedback (one bit per VirtualKey, 23 keys fit in 32).
constexpr uint32_t virtual_key_bit(VirtualKey key)
{
   return 1u << static_cast<unsigned>(key);
}

const char *virtual_key_label(VirtualKey key);
uint32_t virtual_key_to_retrok(VirtualKey key);
uint16_t virtual_key_to_pad_bit(VirtualKey key);
InputEvent make_virtual_input_event(VirtualKey key, bool down, KeypadMode mode);

KeypadLayout make_keypad_layout(const std::string &preset, bool landscape);
std::optional<VirtualKey> hit_test_keypad(const KeypadLayout &layout,
                                          float nx, float ny);

} // namespace fonetro
