#include "PhColor.hpp"
#include "meta/PhReflection.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

PhColor::PhColor(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
    : r(byteToFloat(r)), g(byteToFloat(g)), b(byteToFloat(b)),
      a(byteToFloat(a)) {}

PhColor::PhColor(uint32_t rgba)
    : r(byteToFloat((rgba >> 24) & 0xFF)), g(byteToFloat((rgba >> 16) & 0xFF)),
      b(byteToFloat((rgba >> 8) & 0xFF)), a(byteToFloat(rgba & 0xFF)) {}

PhColor::PhColor(const char *hex) {
  std::string str(hex);
  if (str[0] == '#')
    str = str.substr(1);

  uint32_t value = std::stoul(str, nullptr, 16);

  if (str.length() == 6) {
    r = byteToFloat((value >> 16) & 0xFF);
    g = byteToFloat((value >> 8) & 0xFF);
    b = byteToFloat(value & 0xFF);
    a = 1.0f;
  } else if (str.length() == 8) {
    r = byteToFloat((value >> 24) & 0xFF);
    g = byteToFloat((value >> 16) & 0xFF);
    b = byteToFloat((value >> 8) & 0xFF);
    a = byteToFloat(value & 0xFF);
  } else {
    r = g = b = 0.0f;
    a = 1.0f;
  }
}

uint32_t PhColor::toRGBA8() const {
  return (floatToByte(r) << 24) | (floatToByte(g) << 16) |
         (floatToByte(b) << 8) | floatToByte(a);
}

std::string PhColor::toHex(bool includeAlpha) const {
  std::stringstream ss;
  ss << "#" << std::hex << std::uppercase << std::setfill('0');
  ss << std::setw(2) << static_cast<int>(floatToByte(r));
  ss << std::setw(2) << static_cast<int>(floatToByte(g));
  ss << std::setw(2) << static_cast<int>(floatToByte(b));
  if (includeAlpha) {
    ss << std::setw(2) << static_cast<int>(floatToByte(a));
  }
  return ss.str();
}

PhColor::HSV PhColor::toHSV() const {
  float max = std::max({r, g, b});
  float min = std::min({r, g, b});
  float delta = max - min;

  HSV hsv;
  hsv.v = max;

  if (max == 0.0f) {
    hsv.s = 0.0f;
    hsv.h = 0.0f;
    return hsv;
  }

  hsv.s = delta / max;

  if (delta == 0.0f) {
    hsv.h = 0.0f;
  } else {
    if (r == max) {
      hsv.h = 60.0f * (g - b) / delta;
    } else if (g == max) {
      hsv.h = 60.0f * (2.0f + (b - r) / delta);
    } else {
      hsv.h = 60.0f * (4.0f + (r - g) / delta);
    }
    if (hsv.h < 0.0f)
      hsv.h += 360.0f;
  }

  return hsv;
}

PhColor PhColor::fromHSV(float h, float s, float v, float a) {
  while (h < 0.0f)
    h += 360.0f;
  while (h >= 360.0f)
    h -= 360.0f;

  s = clampValue(s);
  v = clampValue(v);

  float c = v * s;
  float x = c * (1.0f - std::abs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
  float m = v - c;

  float r, g, b;
  if (h < 60.0f) {
    r = c;
    g = x;
    b = 0.0f;
  } else if (h < 120.0f) {
    r = x;
    g = c;
    b = 0.0f;
  } else if (h < 180.0f) {
    r = 0.0f;
    g = c;
    b = x;
  } else if (h < 240.0f) {
    r = 0.0f;
    g = x;
    b = c;
  } else if (h < 300.0f) {
    r = x;
    g = 0.0f;
    b = c;
  } else {
    r = c;
    g = 0.0f;
    b = x;
  }

  return PhColor(r + m, g + m, b + m, a);
}

PhColor PhColor::lerp(const PhColor &other, float t) const {
  t = clampValue(t);
  return PhColor(r + (other.r - r) * t, g + (other.g - g) * t,
                 b + (other.b - b) * t, a + (other.a - a) * t);
}

PhColor PhColor::multiply(const PhColor &other) const {
  return PhColor(r * other.r, g * other.g, b * other.b, a * other.a);
}

PhColor PhColor::add(const PhColor &other) const {
  return PhColor(std::min(r + other.r, 1.0f), std::min(g + other.g, 1.0f),
                 std::min(b + other.b, 1.0f), std::min(a + other.a, 1.0f));
}

PhColor PhColor::clamp() const {
  return PhColor(clampValue(r), clampValue(g), clampValue(b), clampValue(a));
}

PhColor PhColor::withAlpha(float alpha) const {
  return PhColor(r, g, b, alpha);
}

PhColor PhColor::operator*(float scalar) const {
  return PhColor(r * scalar, g * scalar, b * scalar, a);
}

PhColor PhColor::operator+(const PhColor &other) const { return add(other); }

PhColor PhColor::operator*(const PhColor &other) const {
  return multiply(other);
}

PhColor &PhColor::operator*=(float scalar) {
  r *= scalar;
  g *= scalar;
  b *= scalar;
  return *this;
}

PhColor &PhColor::operator+=(const PhColor &other) {
  *this = add(other);
  return *this;
}

PhColor &PhColor::operator*=(const PhColor &other) {
  *this = multiply(other);
  return *this;
}

bool PhColor::operator==(const PhColor &other) const {
  constexpr float epsilon = 1e-6f;
  return std::abs(r - other.r) < epsilon && std::abs(g - other.g) < epsilon &&
         std::abs(b - other.b) < epsilon && std::abs(a - other.a) < epsilon;
}

bool PhColor::operator!=(const PhColor &other) const {
  return !(*this == other);
}

float PhColor::clampValue(float value) { return std::clamp(value, 0.0f, 1.0f); }

uint8_t PhColor::floatToByte(float value) {
  return static_cast<uint8_t>(clampValue(value) * 255.0f + 0.5f);
}

float PhColor::byteToFloat(uint8_t value) {
  return static_cast<float>(value) / 255.0f;
}

// Predefined colors
const PhColor PhColor::Transparent(0.0f, 0.0f, 0.0f, 0.0f);
const PhColor PhColor::White(1.0f, 1.0f, 1.0f, 1.0f);
const PhColor PhColor::Black(0.0f, 0.0f, 0.0f, 1.0f);
const PhColor PhColor::Red(1.0f, 0.0f, 0.0f, 1.0f);
const PhColor PhColor::Green(0.0f, 1.0f, 0.0f, 1.0f);
const PhColor PhColor::Blue(0.0f, 0.0f, 1.0f, 1.0f);
const PhColor PhColor::Yellow(1.0f, 1.0f, 0.0f, 1.0f);
const PhColor PhColor::Cyan(0.0f, 1.0f, 1.0f, 1.0f);
const PhColor PhColor::Magenta(1.0f, 0.0f, 1.0f, 1.0f);
const PhColor PhColor::Gray(0.5f, 0.5f, 0.5f, 1.0f);
const PhColor PhColor::Orange(1.0f, 0.5f, 0.0f, 1.0f);
const PhColor PhColor::Purple(0.5f, 0.0f, 0.5f, 1.0f);

// Registration
PH_REGISTRATION {
  PhType<PhColor>("PhColor")
      .constructor<>()
      .constructor<float, float, float>()
      .constructor<float, float, float, float>()
      .constructor<uint8_t, uint8_t, uint8_t>()
      .constructor<uint8_t, uint8_t, uint8_t, uint8_t>()
      .property("r", &PhColor::r)
      .property("g", &PhColor::g)
      .property("b", &PhColor::b)
      .property("a", &PhColor::a)
      .method("toRGBA8", &PhColor::toRGBA8)
      .method("toHex", &PhColor::toHex)
      .method("lerp", &PhColor::lerp)
      .method("multiply", &PhColor::multiply)
      .method("add", &PhColor::add)
      .method("clamp", &PhColor::clamp)
      .method("withAlpha", &PhColor::withAlpha);
}
