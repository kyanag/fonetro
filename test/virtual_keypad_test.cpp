#include "input/VirtualKeypad.hpp"

#include <iostream>
#include <string>
#include <vector>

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

bool overlaps(const KeyRect &a, const KeyRect &b)
{
   return a.x < b.x + b.w && b.x < a.x + a.w &&
          a.y < b.y + b.h && b.y < a.y + a.h;
}

void check_layout(const std::string &preset, bool landscape)
{
   const auto layout = make_keypad_layout(preset, landscape);
   check(layout.keys.size() >= 20, "layout has full feature-phone key set: " + preset);
   for (size_t i = 0; i < layout.keys.size(); ++i) {
      const auto &k = layout.keys[i];
      if (!(k.x >= 0.0f && k.y >= 0.0f && k.x + k.w <= 1.0f && k.y + k.h <= 1.0f)) {
         std::cerr << "  out-of-bounds key " << virtual_key_label(k.key)
                   << " rect=(" << k.x << ',' << k.y << ',' << k.w << ',' << k.h << ")\n";
      }
      check(k.x >= 0.0f && k.y >= 0.0f && k.x + k.w <= 1.0f && k.y + k.h <= 1.0f,
            "key rect inside [0,1]: " + preset);
      const auto hit = hit_test_keypad(layout, k.x + k.w * 0.5f, k.y + k.h * 0.5f);
      check(hit.has_value() && *hit == k.key, "hit_test returns the key at its center");
      for (size_t j = i + 1; j < layout.keys.size(); ++j) {
         check(!overlaps(k, layout.keys[j]), "key rects do not overlap");
      }
   }
   check(!hit_test_keypad(layout, -0.1f, -0.1f).has_value(), "hit_test outside returns nullopt");
}

} // namespace

int main()
{
   for (const std::string &preset : {"classic", "smart", "compact"}) {
      check_layout(preset, false);
      check_layout(preset, true);
   }

   check(virtual_key_to_retrok(VirtualKey::KEY_0) == RETROK_0 &&
             virtual_key_to_retrok(VirtualKey::KEY_9) == RETROK_9,
         "digit keys map to RETROK_0..9");
   check(virtual_key_to_retrok(VirtualKey::STAR) == RETROK_ASTERISK &&
             virtual_key_to_retrok(VirtualKey::POUND) == RETROK_HASH,
         "star/pound map to RETROK_ASTERISK/HASH");
   check(virtual_key_to_retrok(VirtualKey::SOFT_LEFT) == RETROK_q &&
             virtual_key_to_retrok(VirtualKey::SOFT_RIGHT) == RETROK_e &&
             virtual_key_to_retrok(VirtualKey::OK) == RETROK_RETURN,
         "softkeys and OK map to libretro keyboard codes");

   const auto kb_event = make_virtual_input_event(VirtualKey::KEY_5, true,
                                                  KeypadMode::Keyboard);
   check(kb_event.retro_key == RETROK_5 && kb_event.pad_bit == 0,
         "keyboard mode injects keyboard path only");
   const auto pad_event = make_virtual_input_event(VirtualKey::OK, true,
                                                   KeypadMode::RetroPad);
   check(pad_event.pad_bit == (1u << RETRO_DEVICE_ID_JOYPAD_A) && pad_event.retro_key == 0,
         "RetroPad mode injects pad path only");
   const auto unmapped = make_virtual_input_event(VirtualKey::KEY_7, true,
                                                  KeypadMode::RetroPad);
   check(unmapped.pad_bit == 0 && unmapped.retro_key == 0,
         "no duplicate/invalid injection for pad-unmapped digit");

   if (g_failures == 0) {
      std::cout << "PASS: virtual keypad layouts, hit-testing and single-path input mapping\n";
   }
   return g_failures == 0 ? 0 : 1;
}
