#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"

#include <vector>

struct PhGradientStop {
  float position = 0.0f; // 0..1
  PhColor color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);

  bool operator==(const PhGradientStop &) const = default;
};

// Colours along a line from 0 to 1, blended from each stop to the next and
// held beyond the first and the last. The alpha is one of the channels.
class PH_API PhGradient {
public:
  PhGradient() = default;
  explicit PhGradient(std::vector<PhGradientStop> stops);

  // In the order of their positions, whatever order they are given in.
  const std::vector<PhGradientStop> &stops() const { return _stops; }
  void setStops(std::vector<PhGradientStop> stops);

  // White where there are no stops at all.
  PhColor color(float position) const;

  bool operator==(const PhGradient &) const = default;

private:
  std::vector<PhGradientStop> _stops;
};
