#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>

class PH_API PhColor {
public:
  float r, g, b, a;

  // Constructors
  constexpr PhColor() : r(0.0f), g(0.0f), b(0.0f), a(1.0f) {}
  constexpr PhColor(float r, float g, float b, float a = 1.0f)
      : r(r), g(g), b(b), a(a) {}

  PhColor(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255);
  explicit PhColor(uint32_t rgba);
  explicit PhColor(const char *hex);

  // Conversions
  uint32_t toRGBA8() const;
  std::string toHex(bool includeAlpha = true) const;

  // HSV conversion
  struct HSV {
    float h, s, v;
  };
  HSV toHSV() const;
  static PhColor fromHSV(float h, float s, float v, float a = 1.0f);

  // Color operations
  PhColor lerp(const PhColor &other, float t) const;
  PhColor multiply(const PhColor &other) const;
  PhColor add(const PhColor &other) const;
  PhColor clamp() const;
  PhColor withAlpha(float alpha) const;

  // Operators
  PhColor operator*(float scalar) const;
  PhColor operator+(const PhColor &other) const;
  PhColor operator*(const PhColor &other) const;
  PhColor &operator*=(float scalar);
  PhColor &operator+=(const PhColor &other);
  PhColor &operator*=(const PhColor &other);
  bool operator==(const PhColor &other) const;
  bool operator!=(const PhColor &other) const;

  // Predefined colors
  static const PhColor Transparent;
  static const PhColor White;
  static const PhColor Black;
  static const PhColor Red;
  static const PhColor Green;
  static const PhColor Blue;
  static const PhColor Yellow;
  static const PhColor Cyan;
  static const PhColor Magenta;
  static const PhColor Gray;
  static const PhColor Orange;
  static const PhColor Purple;

  static float clampValue(float value);
  static uint8_t floatToByte(float value);
  static float byteToFloat(uint8_t value);

private:
};
