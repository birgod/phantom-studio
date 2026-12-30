#pragma once

#include "font/PhFontFace.hpp"

#include <memory>

// What a text is set in: the font, and what the letters are of that it has not,
// as PhTextSettings has it.
struct PhFontChoice {
  std::shared_ptr<const PhFontFace> face;
  std::shared_ptr<const PhFontFace> fallback; // null for none
  float fallbackSize = 1.0f;
  float fallbackOffset = 0.0f;

  bool isReady() const { return face && face->isReady(); }
  bool operator==(const PhFontChoice &) const = default;
};
