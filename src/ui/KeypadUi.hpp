#pragma once

#include "input/VirtualKeypad.hpp"

#include <SDL3/SDL.h>

#include <optional>

namespace fonetro {

class UiLayer;

struct KeypadInteraction {
   std::optional<VirtualKey> pressed;
   std::optional<VirtualKey> released;
};

// Renders the virtual feature-phone keypad overlay as ImGui hit-targets
// (mouse/touch down = press, up = release). The keypad never modifies the
// core's video surface. Main forwards pressed/released keys to the core input
// queue and suppresses pointer events that land inside the keypad area.
// highlight_mask: bit mask (virtual_key_bit) of keys currently pressed on a
// physical keyboard, so physical input mirrors onto the on-screen keypad even
// when the keypad is operated by mouse/touch.
KeypadInteraction render_keypad(UiLayer &ui, const SDL_FRect &area,
                                const KeypadLayout &layout, KeypadMode mode,
                                const std::optional<VirtualKey> &active_key,
                                uint32_t highlight_mask = 0, bool interactive = true);

} // namespace fonetro
