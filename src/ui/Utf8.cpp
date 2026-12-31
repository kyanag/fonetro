#include "Utf8.hpp"

namespace fonetro::utf8 {

std::vector<uint32_t> decode(std::string_view text)
{
   std::vector<uint32_t> out;
   out.reserve(text.size());
   size_t i = 0;
   while (i < text.size()) {
      const auto b0 = static_cast<unsigned char>(text[i]);
      if (b0 < 0x80) {
         out.push_back(b0);
         ++i;
         continue;
      }
      int extra = 0;
      uint32_t cp = 0;
      uint32_t min_cp = 0;
      if ((b0 & 0xE0) == 0xC0) {
         extra = 1;
         cp = b0 & 0x1Fu;
         min_cp = 0x80;
      } else if ((b0 & 0xF0) == 0xE0) {
         extra = 2;
         cp = b0 & 0x0Fu;
         min_cp = 0x800;
      } else if ((b0 & 0xF8) == 0xF0) {
         extra = 3;
         cp = b0 & 0x07u;
         min_cp = 0x10000;
      } else {
         out.push_back(0xFFFDu);
         ++i;
         continue;
      }
      if (i + static_cast<size_t>(extra) >= text.size()) {
         out.push_back(0xFFFDu);
         break;
      }
      bool valid = true;
      for (int k = 1; k <= extra; ++k) {
         const auto b = static_cast<unsigned char>(text[i + static_cast<size_t>(k)]);
         if ((b & 0xC0) != 0x80) {
            valid = false;
            break;
         }
         cp = (cp << 6) | (b & 0x3Fu);
      }
      if (!valid || cp < min_cp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
         out.push_back(0xFFFDu);
         ++i;
         continue;
      }
      out.push_back(cp);
      i += static_cast<size_t>(extra) + 1;
   }
   return out;
}

std::string encode(uint32_t cp)
{
   std::string out;
   if (cp <= 0x7F) {
      out.push_back(static_cast<char>(cp));
   } else if (cp <= 0x7FF) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
   } else if (cp <= 0xFFFF) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
   } else if (cp <= 0x10FFFF) {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
   } else {
      return encode(0xFFFDu);
   }
   return out;
}

std::string encode(const std::vector<uint32_t> &codepoints)
{
   std::string out;
   for (const uint32_t cp : codepoints) {
      out += encode(cp);
   }
   return out;
}

std::string from_codepoints(std::string_view text, size_t count)
{
   const auto cps = decode(text);
   if (count >= cps.size()) {
      return encode(cps);
   }
   return encode(std::vector<uint32_t>(cps.begin(), cps.begin() + static_cast<ptrdiff_t>(count)));
}

size_t count(std::string_view text)
{
   size_t n = 0;
   for (size_t i = 0; i < text.size();) {
      const auto b = static_cast<unsigned char>(text[i]);
      size_t step = 1;
      if ((b & 0xE0) == 0xC0) step = 2;
      else if ((b & 0xF0) == 0xE0) step = 3;
      else if ((b & 0xF8) == 0xF0) step = 4;
      if (i + step > text.size()) step = 1;
      i += step;
      ++n;
   }
   return n;
}

std::string lower_ascii(std::string text)
{
   for (char &c : text) {
      if (c >= 'A' && c <= 'Z') {
         c = static_cast<char>(c - 'A' + 'a');
      }
   }
   return text;
}

std::string ascii_fold(std::string_view text)
{
   std::string out;
   out.reserve(text.size());
   for (const uint32_t cp : decode(text)) {
      out.push_back(cp < 0x80 ? static_cast<char>(cp) : '?');
   }
   return out;
}

} // namespace fonetro::utf8
