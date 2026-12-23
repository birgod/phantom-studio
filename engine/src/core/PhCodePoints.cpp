#include "core/PhCodePoints.hpp"

#include "core/PhCharset.hpp"

namespace {

// Letters whose two cases are the same distance apart, or lie side by side.
struct Letters {
  char32_t firstUpper;
  char32_t lastUpper;
  char32_t apart; // 1: by turns, an upper case and then its lower
};
constexpr Letters kLetters[] = {
    {U'A', U'Z', 32},     {0x00C0, 0x00D6, 32}, // À to Ö
    {0x00D8, 0x00DE, 32},                       // Ø to Þ
    {0x0100, 0x012E, 1},                        // Ā to Į
    {0x0132, 0x0136, 1},  {0x0139, 0x0147, 1},  // from an odd one on
    {0x014A, 0x0176, 1},  {0x0179, 0x017D, 1},
    {0x0391, 0x03A1, 32}, // Α to Ρ
    {0x03A3, 0x03AB, 32}, // Σ to Ϋ
    {0x0400, 0x040F, 80}, // Ѐ to Џ
    {0x0410, 0x042F, 32}, // А to Я
    {0x0460, 0x0480, 1},  {0x048A, 0x04BE, 1},
    {0xFF21, 0xFF3A, 32}, // full width
};

} // namespace

std::u32string phCodePoints(std::string_view text) {
  const std::string valid = phValidUtf8(text);
  std::u32string points;
  points.reserve(valid.size());
  for (size_t i = 0; i < valid.size();) {
    const auto byte = static_cast<unsigned char>(valid[i]);
    const int length = byte < 0x80 ? 1 : byte < 0xE0 ? 2 : byte < 0xF0 ? 3 : 4;
    char32_t point = length == 1 ? byte : byte & (0x7Fu >> length);
    for (int k = 1; k < length; ++k)
      point = (point << 6) |
              (static_cast<unsigned char>(valid[i + static_cast<size_t>(k)]) &
               0x3Fu);
    points += point;
    i += static_cast<size_t>(length);
  }
  return points;
}

std::string phFromCodePoints(std::u32string_view points) {
  std::string text;
  text.reserve(points.size());
  const auto add = [&](char32_t byte) { text += static_cast<char>(byte); };
  for (char32_t point : points) {
    if (point > 0x10FFFF || (point >= 0xD800 && point < 0xE000))
      point = 0xFFFD;
    if (point < 0x80) {
      add(point);
    } else if (point < 0x800) {
      add(0xC0 | (point >> 6));
      add(0x80 | (point & 0x3F));
    } else if (point < 0x10000) {
      add(0xE0 | (point >> 12));
      add(0x80 | ((point >> 6) & 0x3F));
      add(0x80 | (point & 0x3F));
    } else {
      add(0xF0 | (point >> 18));
      add(0x80 | ((point >> 12) & 0x3F));
      add(0x80 | ((point >> 6) & 0x3F));
      add(0x80 | (point & 0x3F));
    }
  }
  return text;
}

char32_t phLowerCase(char32_t point) {
  for (const Letters &each : kLetters)
    if (point >= each.firstUpper && point <= each.lastUpper)
      return each.apart > 1 || (point - each.firstUpper) % 2 == 0
                 ? point + each.apart
                 : point;
  return point == 0x0178 ? 0x00FF : point; // Ÿ
}

char32_t phUpperCase(char32_t point) {
  if (point == 0x00FF)
    return 0x0178;
  if (point == 0x03C2) // the sigma at the end of a word
    return 0x03A3;
  for (const Letters &each : kLetters)
    if (point >= each.firstUpper + each.apart &&
        point <= each.lastUpper + each.apart)
      return each.apart > 1 || (point - each.firstUpper) % 2 == 1
                 ? point - each.apart
                 : point;
  return point;
}

bool phIsSpace(char32_t point) {
  return point == U' ' || (point >= U'\t' && point <= U'\r') ||
         point == 0x00A0 || (point >= 0x2000 && point <= 0x200A) ||
         point == 0x2028 || point == 0x2029 || point == 0x202F ||
         point == 0x205F || point == 0x3000;
}
