#include "VirtualKeypad.hpp"

#include <algorithm>

namespace fonetro {

const char *virtual_key_label(VirtualKey key)
{
   switch (key) {
   case VirtualKey::KEY_0: return "0";
   case VirtualKey::KEY_1: return "1";
   case VirtualKey::KEY_2: return "2";
   case VirtualKey::KEY_3: return "3";
   case VirtualKey::KEY_4: return "4";
   case VirtualKey::KEY_5: return "5";
   case VirtualKey::KEY_6: return "6";
   case VirtualKey::KEY_7: return "7";
   case VirtualKey::KEY_8: return "8";
   case VirtualKey::KEY_9: return "9";
   case VirtualKey::STAR: return "*";
   case VirtualKey::POUND: return "#";
   case VirtualKey::SOFT_LEFT: return "L";
   case VirtualKey::SOFT_RIGHT: return "R";
   case VirtualKey::UP: return "^";
   case VirtualKey::DOWN: return "v";
   case VirtualKey::LEFT: return "<";
   case VirtualKey::RIGHT: return ">";
   case VirtualKey::OK: return "OK";
   case VirtualKey::VOL_UP: return "V+";
   case VirtualKey::VOL_DOWN: return "V-";
   case VirtualKey::SEND: return "S";
   case VirtualKey::CLEAR: return "C";
   }
   return "";
}

uint32_t virtual_key_to_retrok(VirtualKey key)
{
   if (key >= VirtualKey::KEY_0 && key <= VirtualKey::KEY_9) {
      return RETROK_0 + (static_cast<uint32_t>(key) - static_cast<uint32_t>(VirtualKey::KEY_0));
   }
   switch (key) {
   case VirtualKey::STAR: return RETROK_ASTERISK;
   case VirtualKey::POUND: return RETROK_HASH;
   case VirtualKey::SOFT_LEFT: return RETROK_q;
   case VirtualKey::SOFT_RIGHT: return RETROK_e;
   case VirtualKey::UP: return RETROK_UP;
   case VirtualKey::DOWN: return RETROK_DOWN;
   case VirtualKey::LEFT: return RETROK_LEFT;
   case VirtualKey::RIGHT: return RETROK_RIGHT;
   case VirtualKey::OK: return RETROK_RETURN;
   case VirtualKey::VOL_UP: return RETROK_F1;
   case VirtualKey::VOL_DOWN: return RETROK_F2;
   case VirtualKey::SEND: return RETROK_TAB;
   case VirtualKey::CLEAR: return RETROK_BACKSPACE;
   default: return 0;
   }
}

uint16_t virtual_key_to_pad_bit(VirtualKey key)
{
   unsigned id = 16;
   switch (key) {
   case VirtualKey::UP: id = RETRO_DEVICE_ID_JOYPAD_UP; break;
   case VirtualKey::DOWN: id = RETRO_DEVICE_ID_JOYPAD_DOWN; break;
   case VirtualKey::LEFT: id = RETRO_DEVICE_ID_JOYPAD_LEFT; break;
   case VirtualKey::RIGHT: id = RETRO_DEVICE_ID_JOYPAD_RIGHT; break;
   case VirtualKey::OK: id = RETRO_DEVICE_ID_JOYPAD_A; break;
   case VirtualKey::SOFT_LEFT: id = RETRO_DEVICE_ID_JOYPAD_X; break;
   case VirtualKey::SOFT_RIGHT: id = RETRO_DEVICE_ID_JOYPAD_B; break;
   case VirtualKey::STAR: id = RETRO_DEVICE_ID_JOYPAD_SELECT; break;
   case VirtualKey::POUND: id = RETRO_DEVICE_ID_JOYPAD_START; break;
   case VirtualKey::SEND: id = RETRO_DEVICE_ID_JOYPAD_L; break;
   case VirtualKey::CLEAR: id = RETRO_DEVICE_ID_JOYPAD_Y; break;
   default: break; // digits / volume have no RetroPad equivalent in this mapping
   }
   return id < 16 ? static_cast<uint16_t>(1u << id) : 0;
}

InputEvent make_virtual_input_event(VirtualKey key, bool down, KeypadMode mode)
{
   InputEvent event;
   event.down = down;
   if (mode == KeypadMode::Keyboard) {
      event.retro_key = virtual_key_to_retrok(key);
   } else {
      event.pad_bit = virtual_key_to_pad_bit(key);
   }
   return event;
}

namespace {

void add_digit_grid(std::vector<KeyRect> &keys, float x0, float y0,
                    float cell_w, float cell_h, float gap)
{
   const VirtualKey grid[4][3] = {
      {VirtualKey::KEY_1, VirtualKey::KEY_2, VirtualKey::KEY_3},
      {VirtualKey::KEY_4, VirtualKey::KEY_5, VirtualKey::KEY_6},
      {VirtualKey::KEY_7, VirtualKey::KEY_8, VirtualKey::KEY_9},
      {VirtualKey::STAR, VirtualKey::KEY_0, VirtualKey::POUND},
   };
   for (int row = 0; row < 4; ++row) {
      for (int col = 0; col < 3; ++col) {
         keys.push_back({grid[row][col],
                         x0 + col * (cell_w + gap),
                         y0 + row * (cell_h + gap),
                         cell_w, cell_h});
      }
   }
}

void add_dpad(std::vector<KeyRect> &keys, float x0, float y0, float cell, float gap)
{
   keys.push_back({VirtualKey::UP, x0 + cell + gap, y0, cell, cell});
   keys.push_back({VirtualKey::LEFT, x0, y0 + cell + gap, cell, cell});
   keys.push_back({VirtualKey::OK, x0 + cell + gap, y0 + cell + gap, cell, cell});
   keys.push_back({VirtualKey::RIGHT, x0 + 2 * (cell + gap), y0 + cell + gap, cell, cell});
   keys.push_back({VirtualKey::DOWN, x0 + cell + gap, y0 + 2 * (cell + gap), cell, cell});
}

} // namespace

KeypadLayout make_keypad_layout(const std::string &preset, bool landscape)
{
   KeypadLayout layout;
   layout.preset = preset;
   layout.landscape = landscape;
   const float scale = (preset == "compact") ? 0.85f : 1.0f;

   if (landscape) {
      // Overlay occupies a right-side strip; pack controls vertically.
      const float cell = 0.24f * scale;
      const float gap = 0.015f;
      add_digit_grid(layout.keys, 0.05f, 0.04f, cell, 0.16f * scale, gap);
      add_dpad(layout.keys, 0.05f, 0.73f, 0.075f * scale, 0.008f);
      layout.keys.push_back({VirtualKey::SOFT_LEFT, 0.40f, 0.76f, 0.14f, 0.10f});
      layout.keys.push_back({VirtualKey::SOFT_RIGHT, 0.58f, 0.76f, 0.14f, 0.10f});
      layout.keys.push_back({VirtualKey::OK, 0.76f, 0.76f, 0.14f, 0.10f});
      layout.keys.push_back({VirtualKey::CLEAR, 0.40f, 0.88f, 0.14f, 0.09f});
      layout.keys.push_back({VirtualKey::SEND, 0.58f, 0.88f, 0.14f, 0.09f});
      layout.keys.push_back({VirtualKey::VOL_UP, 0.76f, 0.88f, 0.14f, 0.09f});
      return layout;
   }

   // Portrait overlay below the game viewport.
   const float top = (preset == "smart") ? 0.02f : 0.04f;
   const float soft_w = 0.28f * scale;
   const float soft_h = 0.13f * scale;
   layout.keys.push_back({VirtualKey::SOFT_LEFT, 0.03f, top, soft_w, soft_h});
   layout.keys.push_back({VirtualKey::CLEAR, 0.36f, top, soft_w, soft_h});
   layout.keys.push_back({VirtualKey::SOFT_RIGHT, 0.69f, top, soft_w, soft_h});

   const float dpad_cell = 0.115f * scale;
   add_dpad(layout.keys, 0.06f, 0.22f, dpad_cell, 0.012f);
   layout.keys.push_back({VirtualKey::VOL_UP, 0.06f, 0.62f, dpad_cell, 0.11f});
   layout.keys.push_back({VirtualKey::SEND, 0.06f + dpad_cell + 0.012f, 0.62f,
                          dpad_cell, 0.11f});
   layout.keys.push_back({VirtualKey::VOL_DOWN, 0.06f + 2 * (dpad_cell + 0.012f), 0.62f,
                          dpad_cell, 0.11f});

   add_digit_grid(layout.keys, 0.48f, 0.20f, 0.15f * scale, 0.17f * scale, 0.015f);
   return layout;
}

std::optional<VirtualKey> hit_test_keypad(const KeypadLayout &layout,
                                          float nx, float ny)
{
   for (const auto &key : layout.keys) {
      if (nx >= key.x && nx <= key.x + key.w && ny >= key.y && ny <= key.y + key.h) {
         return key.key;
      }
   }
   return std::nullopt;
}

} // namespace fonetro
