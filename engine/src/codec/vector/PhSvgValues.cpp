#include "codec/vector/PhSvgValues.hpp"

#include "core/PhString.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <unordered_map>

namespace {

using PhVectorTransforms::joined;
using PhVectorTransforms::kIdentity;
using PhVectorTransforms::moved;

constexpr float kLargest = 1e9f; // what is calculated with it stays a number

void skipSpace(std::string_view &text) { text = PhString::ltrim(text); }

void skipSeparator(std::string_view &text) {
  skipSpace(text);
  if (text.starts_with(',')) {
    text.remove_prefix(1);
    skipSpace(text);
  }
}

const std::unordered_map<std::string_view, uint32_t> &names() {
  static const std::unordered_map<std::string_view, uint32_t> kNames = {
      {"aliceblue", 0xf0f8ff},
      {"antiquewhite", 0xfaebd7},
      {"aqua", 0x00ffff},
      {"aquamarine", 0x7fffd4},
      {"azure", 0xf0ffff},
      {"beige", 0xf5f5dc},
      {"bisque", 0xffe4c4},
      {"black", 0x000000},
      {"blanchedalmond", 0xffebcd},
      {"blue", 0x0000ff},
      {"blueviolet", 0x8a2be2},
      {"brown", 0xa52a2a},
      {"burlywood", 0xdeb887},
      {"cadetblue", 0x5f9ea0},
      {"chartreuse", 0x7fff00},
      {"chocolate", 0xd2691e},
      {"coral", 0xff7f50},
      {"cornflowerblue", 0x6495ed},
      {"cornsilk", 0xfff8dc},
      {"crimson", 0xdc143c},
      {"cyan", 0x00ffff},
      {"darkblue", 0x00008b},
      {"darkcyan", 0x008b8b},
      {"darkgoldenrod", 0xb8860b},
      {"darkgray", 0xa9a9a9},
      {"darkgreen", 0x006400},
      {"darkgrey", 0xa9a9a9},
      {"darkkhaki", 0xbdb76b},
      {"darkmagenta", 0x8b008b},
      {"darkolivegreen", 0x556b2f},
      {"darkorange", 0xff8c00},
      {"darkorchid", 0x9932cc},
      {"darkred", 0x8b0000},
      {"darksalmon", 0xe9967a},
      {"darkseagreen", 0x8fbc8f},
      {"darkslateblue", 0x483d8b},
      {"darkslategray", 0x2f4f4f},
      {"darkslategrey", 0x2f4f4f},
      {"darkturquoise", 0x00ced1},
      {"darkviolet", 0x9400d3},
      {"deeppink", 0xff1493},
      {"deepskyblue", 0x00bfff},
      {"dimgray", 0x696969},
      {"dimgrey", 0x696969},
      {"dodgerblue", 0x1e90ff},
      {"firebrick", 0xb22222},
      {"floralwhite", 0xfffaf0},
      {"forestgreen", 0x228b22},
      {"fuchsia", 0xff00ff},
      {"gainsboro", 0xdcdcdc},
      {"ghostwhite", 0xf8f8ff},
      {"gold", 0xffd700},
      {"goldenrod", 0xdaa520},
      {"gray", 0x808080},
      {"green", 0x008000},
      {"greenyellow", 0xadff2f},
      {"grey", 0x808080},
      {"honeydew", 0xf0fff0},
      {"hotpink", 0xff69b4},
      {"indianred", 0xcd5c5c},
      {"indigo", 0x4b0082},
      {"ivory", 0xfffff0},
      {"khaki", 0xf0e68c},
      {"lavender", 0xe6e6fa},
      {"lavenderblush", 0xfff0f5},
      {"lawngreen", 0x7cfc00},
      {"lemonchiffon", 0xfffacd},
      {"lightblue", 0xadd8e6},
      {"lightcoral", 0xf08080},
      {"lightcyan", 0xe0ffff},
      {"lightgoldenrodyellow", 0xfafad2},
      {"lightgray", 0xd3d3d3},
      {"lightgreen", 0x90ee90},
      {"lightgrey", 0xd3d3d3},
      {"lightpink", 0xffb6c1},
      {"lightsalmon", 0xffa07a},
      {"lightseagreen", 0x20b2aa},
      {"lightskyblue", 0x87cefa},
      {"lightslategray", 0x778899},
      {"lightslategrey", 0x778899},
      {"lightsteelblue", 0xb0c4de},
      {"lightyellow", 0xffffe0},
      {"lime", 0x00ff00},
      {"limegreen", 0x32cd32},
      {"linen", 0xfaf0e6},
      {"magenta", 0xff00ff},
      {"maroon", 0x800000},
      {"mediumaquamarine", 0x66cdaa},
      {"mediumblue", 0x0000cd},
      {"mediumorchid", 0xba55d3},
      {"mediumpurple", 0x9370db},
      {"mediumseagreen", 0x3cb371},
      {"mediumslateblue", 0x7b68ee},
      {"mediumspringgreen", 0x00fa9a},
      {"mediumturquoise", 0x48d1cc},
      {"mediumvioletred", 0xc71585},
      {"midnightblue", 0x191970},
      {"mintcream", 0xf5fffa},
      {"mistyrose", 0xffe4e1},
      {"moccasin", 0xffe4b5},
      {"navajowhite", 0xffdead},
      {"navy", 0x000080},
      {"oldlace", 0xfdf5e6},
      {"olive", 0x808000},
      {"olivedrab", 0x6b8e23},
      {"orange", 0xffa500},
      {"orangered", 0xff4500},
      {"orchid", 0xda70d6},
      {"palegoldenrod", 0xeee8aa},
      {"palegreen", 0x98fb98},
      {"paleturquoise", 0xafeeee},
      {"palevioletred", 0xdb7093},
      {"papayawhip", 0xffefd5},
      {"peachpuff", 0xffdab9},
      {"peru", 0xcd853f},
      {"pink", 0xffc0cb},
      {"plum", 0xdda0dd},
      {"powderblue", 0xb0e0e6},
      {"purple", 0x800080},
      {"rebeccapurple", 0x663399},
      {"red", 0xff0000},
      {"rosybrown", 0xbc8f8f},
      {"royalblue", 0x4169e1},
      {"saddlebrown", 0x8b4513},
      {"salmon", 0xfa8072},
      {"sandybrown", 0xf4a460},
      {"seagreen", 0x2e8b57},
      {"seashell", 0xfff5ee},
      {"sienna", 0xa0522d},
      {"silver", 0xc0c0c0},
      {"skyblue", 0x87ceeb},
      {"slateblue", 0x6a5acd},
      {"slategray", 0x708090},
      {"slategrey", 0x708090},
      {"snow", 0xfffafa},
      {"springgreen", 0x00ff7f},
      {"steelblue", 0x4682b4},
      {"tan", 0xd2b48c},
      {"teal", 0x008080},
      {"thistle", 0xd8bfd8},
      {"tomato", 0xff6347},
      {"turquoise", 0x40e0d0},
      {"violet", 0xee82ee},
      {"wheat", 0xf5deb3},
      {"white", 0xffffff},
      {"whitesmoke", 0xf5f5f5},
      {"yellow", 0xffff00},
      {"yellowgreen", 0x9acd32},
  };
  return kNames;
}

PhColor colorOf(uint32_t rgb, float alpha = 1.0f) {
  const auto part = [&](int shift) {
    return static_cast<float>((rgb >> shift) & 0xffu) / 255.0f;
  };
  return {part(16), part(8), part(0), alpha};
}

std::optional<PhColor> hexColor(std::string_view digits) {
  const size_t count = digits.size();
  if (count != 3 && count != 4 && count != 6 && count != 8)
    return std::nullopt;
  uint32_t value = 0;
  for (const char c : digits) {
    const char low = PhString::toAsciiLower(c);
    int digit = 0;
    if (PhString::isAsciiDigit(low))
      digit = low - '0';
    else if (low >= 'a' && low <= 'f')
      digit = low - 'a' + 10;
    else
      return std::nullopt;
    value = value << 4 | static_cast<uint32_t>(digit);
    if (count <= 4) // each stands for two
      value = value << 4 | static_cast<uint32_t>(digit);
  }
  if (count == 4 || count == 8)
    return colorOf(value >> 8, static_cast<float>(value & 0xffu) / 255.0f);
  return colorOf(value);
}

PhColor hslColor(float hue, float saturation, float lightness, float alpha) {
  hue = hue / 360.0f - std::floor(hue / 360.0f);
  const float most = saturation * std::min(lightness, 1.0f - lightness);
  const auto part = [&](float n) {
    const float k = std::fmod(n + hue * 12.0f, 12.0f);
    return lightness -
           most * std::max(-1.0f, std::min({k - 3.0f, 9.0f - k, 1.0f}));
  };
  return {part(0.0f), part(8.0f), part(4.0f), alpha};
}

// The part of an ellipse from `from` to `to`, as cubics. As the specification
// has it worked out (Implementation notes, "Conversion from endpoint to center
// parameterization").
void arc(PhVectorPath &path, const PhVector2f &from, float rx, float ry,
         float degrees, bool isLarge, bool sweeps, const PhVector2f &to) {
  if (from == to)
    return;
  double a = std::abs(rx), b = std::abs(ry);
  if (!(a > 0.0) || !(b > 0.0)) {
    path.lineTo(to);
    return;
  }
  const double turn = degrees * std::numbers::pi / 180.0;
  const double c = std::cos(turn), s = std::sin(turn);
  const double hx = (double(from.x()) - to.x()) * 0.5,
               hy = (double(from.y()) - to.y()) * 0.5;
  const double x = c * hx + s * hy, y = c * hy - s * hx;
  // One too small to reach is made as large as it takes.
  const double reach = x * x / (a * a) + y * y / (b * b);
  if (reach > 1.0) {
    a *= std::sqrt(reach);
    b *= std::sqrt(reach);
  }
  const double over = a * a * y * y + b * b * x * x;
  double off = over > 0.0
                   ? std::sqrt(std::max((a * a * b * b - over) / over, 0.0))
                   : 0.0;
  if (isLarge == sweeps)
    off = -off;
  const double mx = off * a * y / b, my = -off * b * x / a;
  const double centerX = c * mx - s * my + (double(from.x()) + to.x()) * 0.5,
               centerY = s * mx + c * my + (double(from.y()) + to.y()) * 0.5;
  const double first = std::atan2((y - my) / b, (x - mx) / a);
  double all = std::atan2((-y - my) / b, (-x - mx) / a) - first;
  if (sweeps && all < 0.0)
    all += 2.0 * std::numbers::pi;
  else if (!sweeps && all > 0.0)
    all -= 2.0 * std::numbers::pi;
  if (!std::isfinite(all) || !std::isfinite(centerX) ||
      !std::isfinite(centerY)) {
    path.lineTo(to);
    return;
  }

  const int count =
      std::clamp(static_cast<int>(std::ceil(
                     std::abs(all) / (std::numbers::pi * 0.5) - 1e-6)),
                 1, 4);
  const double step = all / count;
  const double handle = 4.0 / 3.0 * std::tan(step * 0.25);
  const auto at = [&](double u, double v) {
    return PhVector2f(static_cast<float>(centerX + c * a * u - s * b * v),
                      static_cast<float>(centerY + s * a * u + c * b * v));
  };
  for (int i = 0; i < count; ++i) {
    const double p = first + step * i, q = p + step;
    const double cp = std::cos(p), sp = std::sin(p);
    const double cq = std::cos(q), sq = std::sin(q);
    path.cubicTo(at(cp - handle * sp, sp + handle * cp),
                 at(cq + handle * sq, sq - handle * cq),
                 i + 1 == count ? to : at(cq, sq));
  }
}

} // namespace

std::optional<float> PhSvgValues::takeNumber(std::string_view &text) {
  std::string_view rest = text;
  skipSeparator(rest);
  if (rest.starts_with('+'))
    rest.remove_prefix(1);
  // It would read "inf" and "nan" as well.
  const size_t first = rest.starts_with('-') ? 1 : 0;
  if (rest.size() <= first ||
      (!PhString::isAsciiDigit(rest[first]) && rest[first] != '.'))
    return std::nullopt;
  double value = 0.0;
  const size_t taken = PhString::parseDouble(rest, value);
  if (taken == 0)
    return std::nullopt;
  rest.remove_prefix(taken);
  text = rest;
  return static_cast<float>(
      std::clamp(value, -double(kLargest), double(kLargest)));
}

std::vector<float> PhSvgValues::numbers(std::string_view text) {
  std::vector<float> result;
  while (const auto number = takeNumber(text))
    result.push_back(*number);
  return result;
}

std::optional<float> PhSvgValues::length(std::string_view text,
                                         const Lengths &of) {
  const auto number = takeNumber(text);
  if (!number)
    return std::nullopt;
  const std::string unit = PhString::toLower(PhString::trim(text));
  if (unit == "%")
    return *number / 100.0f * of.whole;
  if (unit == "em")
    return *number * of.fontSize;
  if (unit == "ex")
    return *number * of.fontSize * 0.5f;
  static constexpr std::pair<std::string_view, float> kUnits[] = {
      {"pt", 96.0f / 72.0f}, {"pc", 16.0f},         {"mm", 96.0f / 25.4f},
      {"cm", 96.0f / 2.54f}, {"q", 96.0f / 101.6f}, {"in", 96.0f},
      {"rem", 16.0f},
  };
  for (const auto &[name, pixels] : kUnits)
    if (unit == name)
      return *number * pixels;
  return *number;
}

std::optional<float> PhSvgValues::share(std::string_view text) {
  const auto number = length(text, {.whole = 1.0f});
  return number ? std::optional(std::clamp(*number, 0.0f, 1.0f)) : std::nullopt;
}

std::optional<PhColor> PhSvgValues::color(std::string_view text) {
  text = PhString::trim(text);
  if (text.starts_with('#'))
    return hexColor(text.substr(1));
  const std::string lower = PhString::toLower(text);
  const size_t open = lower.find('(');
  if (open == lower.npos) {
    const auto found = names().find(lower);
    return found == names().end() ? std::nullopt
                                  : std::optional(colorOf(found->second));
  }

  const std::string_view kind =
      PhString::rtrim(std::string_view(lower).substr(0, open));
  const bool isRgb = kind == "rgb" || kind == "rgba";
  if (!isRgb && kind != "hsl" && kind != "hsla")
    return std::nullopt;
  std::string_view rest = std::string_view(lower).substr(open + 1);
  std::array<float, 4> part{0.0f, 0.0f, 0.0f, 1.0f};
  size_t count = 0;
  for (; count < part.size(); ++count) {
    skipSpace(rest);
    if (rest.starts_with('/'))
      rest.remove_prefix(1);
    const auto number = takeNumber(rest);
    if (!number)
      break;
    part[count] = *number;
    skipSpace(rest);
    const bool isPercent = rest.starts_with('%');
    if (isPercent)
      rest.remove_prefix(1);
    if (rest.starts_with("deg"))
      rest.remove_prefix(3);
    if (isPercent)
      part[count] /= 100.0f;
    else if (isRgb && count < 3)
      part[count] /= 255.0f;
    if (isRgb || count > 0)
      part[count] = std::clamp(part[count], 0.0f, 1.0f);
  }
  if (count < 3)
    return std::nullopt;
  return isRgb ? PhColor(part[0], part[1], part[2], part[3])
               : hslColor(part[0], part[1], part[2], part[3]);
}

PhVectorTransform PhSvgValues::transform(std::string_view text) {
  PhVectorTransform result = kIdentity;
  while (true) {
    skipSeparator(text);
    const size_t open = text.find('(');
    const size_t close = text.find(')', open == text.npos ? 0 : open);
    if (open == text.npos || close == text.npos)
      return result;
    const std::string_view kind = PhString::rtrim(text.substr(0, open));
    const std::vector<float> n =
        numbers(text.substr(open + 1, close - open - 1));
    text.remove_prefix(close + 1);
    const auto at = [&](size_t i, float otherwise) {
      return i < n.size() ? n[i] : otherwise;
    };
    const auto radians = [](float degrees) {
      return degrees * std::numbers::pi_v<float> / 180.0f;
    };
    if (n.empty())
      return result;
    PhVectorTransform one = kIdentity;
    if (kind == "matrix" && n.size() == 6) {
      std::ranges::copy(n, one.begin());
    } else if (kind == "translate") {
      one = {1.0f, 0.0f, 0.0f, 1.0f, n[0], at(1, 0.0f)};
    } else if (kind == "scale") {
      one = {n[0], 0.0f, 0.0f, at(1, n[0]), 0.0f, 0.0f};
    } else if (kind == "rotate") {
      const float c = std::cos(radians(n[0])), s = std::sin(radians(n[0]));
      const float x = at(1, 0.0f), y = at(2, 0.0f);
      one = {c, s, -s, c, x - c * x + s * y, y - s * x - c * y};
    } else if (kind == "skewX") {
      one = {1.0f, 0.0f, std::tan(radians(n[0])), 1.0f, 0.0f, 0.0f};
    } else if (kind == "skewY") {
      one = {1.0f, std::tan(radians(n[0])), 0.0f, 1.0f, 0.0f, 0.0f};
    } else {
      return result;
    }
    result = joined(one, result);
  }
}

PhVectorPath PhSvgValues::path(std::string_view text) {
  PhVectorPath path;
  PhVector2f at{0.0f, 0.0f}, start = at;
  PhVector2f handle = at; // of the curve before, which S and T go on with
  char before = 0;        // what that was: C or Q, or neither
  // A place it only moved to is none that is drawn.
  bool isOpen = false;
  const auto begin = [&] {
    if (!isOpen)
      path.moveTo(start);
    isOpen = true;
  };

  char command = 0;
  while (true) {
    skipSeparator(text);
    if (text.empty())
      return path;
    if (PhString::isAsciiAlpha(text.front())) {
      command = text.front();
      text.remove_prefix(1);
    } else if (command == 0 || command == 'Z' || command == 'z') {
      return path;
    }
    const bool isRelative = PhString::isAsciiLower(command);
    const char kind = PhString::toAsciiUpper(command);
    if (kind == 'Z') {
      begin();
      path.close();
      isOpen = false;
      at = start;
      before = 0;
      continue;
    }

    static constexpr std::pair<char, size_t> kTakes[] = {
        {'M', 2}, {'L', 2}, {'H', 1}, {'V', 1}, {'C', 6},
        {'S', 4}, {'Q', 4}, {'T', 2}, {'A', 7}};
    const auto takes =
        std::ranges::find(kTakes, kind, &std::pair<char, size_t>::first);
    if (takes == std::end(kTakes))
      return path;
    std::array<float, 7> n{};
    for (size_t i = 0; i < takes->second; ++i) {
      if (kind == 'A' && (i == 3 || i == 4)) {
        // One digit, which the next number may follow at once.
        skipSeparator(text);
        if (!text.starts_with('0') && !text.starts_with('1'))
          return path;
        n[i] = text.front() == '1' ? 1.0f : 0.0f;
        text.remove_prefix(1);
        continue;
      }
      const auto number = takeNumber(text);
      if (!number)
        return path;
      n[i] = *number;
    }
    const PhVector2f from = isRelative ? at : PhVector2f(0.0f, 0.0f);
    const auto place = [&](size_t i) {
      return PhVector2f(from.x() + n[i], from.y() + n[i + 1]);
    };
    const auto mirrored = [&](char of) {
      return before == of ? PhVector2f(at * 2.0f - handle) : at;
    };
    const auto quadratic = [&](const PhVector2f &by, const PhVector2f &to) {
      path.cubicTo(PhVector2f(at + (by - at) * (2.0f / 3.0f)),
                   PhVector2f(to + (by - to) * (2.0f / 3.0f)), to);
      handle = by;
      at = to;
    };

    if (kind == 'M') {
      at = start = place(0);
      isOpen = false;
      before = 0;
      // Further places are lines to them.
      command = isRelative ? 'l' : 'L';
      continue;
    }
    begin();
    char now = 0;
    switch (kind) {
    case 'L':
      path.lineTo(at = place(0));
      break;
    case 'H':
      path.lineTo(at = {from.x() + n[0], at.y()});
      break;
    case 'V':
      path.lineTo(at = {at.x(), from.y() + n[0]});
      break;
    case 'C':
      handle = place(2);
      path.cubicTo(place(0), handle, place(4));
      at = place(4);
      now = 'C';
      break;
    case 'S': {
      const PhVector2f first = mirrored('C');
      handle = place(0);
      path.cubicTo(first, handle, place(2));
      at = place(2);
      now = 'C';
      break;
    }
    case 'Q':
      quadratic(place(0), place(2));
      now = 'Q';
      break;
    case 'T':
      quadratic(mirrored('Q'), place(0));
      now = 'Q';
      break;
    case 'A':
      arc(path, at, n[0], n[1], n[2], n[3] != 0.0f, n[4] != 0.0f, place(5));
      at = place(5);
      break;
    default:
      break;
    }
    before = now;
  }
}

PhVectorTransform PhSvgValues::fitted(const std::array<float, 4> &view,
                                      const PhVector2f &size,
                                      std::string_view preserve) {
  float across = size.x() / view[2], down = size.y() / view[3];
  const auto says = [&](std::string_view word) {
    return preserve.find(word) != preserve.npos;
  };
  if (!says("none"))
    across = down =
        says("slice") ? std::max(across, down) : std::min(across, down);
  const auto share = [&](std::string_view least, std::string_view most) {
    return says(least) ? 0.0f : says(most) ? 1.0f : 0.5f;
  };
  return {across,
          0.0f,
          0.0f,
          down,
          (size.x() - view[2] * across) * share("xMin", "xMax") -
              view[0] * across,
          (size.y() - view[3] * down) * share("YMin", "YMax") - view[1] * down};
}

std::vector<std::string_view> PhSvgValues::parts(std::string_view text,
                                                 char separator) {
  std::vector<std::string_view> result;
  while (true) {
    const size_t at = text.find(separator);
    if (const auto part = PhString::trim(text.substr(0, at)); !part.empty())
      result.push_back(part);
    if (at == text.npos)
      return result;
    text.remove_prefix(at + 1);
  }
}

std::string_view PhSvgValues::idIn(std::string_view text) {
  const size_t from = text.find('#');
  if (from == text.npos)
    return {};
  text.remove_prefix(from + 1);
  return text.substr(0, text.find_first_of("\"')"));
}
