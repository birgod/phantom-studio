#pragma once

#include <cstdint>

// How a character stands in a line that goes down (UAX #50).
enum class PhVerticalOrientation : uint8_t {
  Upright,
  // Lies on its side, the line read with the head to the right: Latin letters.
  Sideways,
  // The font has one for such lines, as of a bracket. With none it lies.
  Transformed,
};

PhVerticalOrientation phVerticalOrientation(char32_t codepoint);
