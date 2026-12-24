#include "core/PhLightCurve.hpp"

#include <algorithm>
#include <cmath>

PhRgbF PhLightCurve::operator()(const PhRgbF &signal) const {
  if (entries.size() < 2)
    return {};
  const auto along = [&](float value, float PhRgbF::*channel) {
    const float at =
        std::clamp(value, 0.0f, 1.0f) * static_cast<float>(entries.size() - 1);
    const size_t below = std::min(static_cast<size_t>(at), entries.size() - 2);
    return std::lerp(entries[below].*channel, entries[below + 1].*channel,
                     at - static_cast<float>(below));
  };
  const float r = along(signal.r, &PhRgbF::r);
  const float g = along(signal.g, &PhRgbF::g);
  const float b = along(signal.b, &PhRgbF::b);
  const auto row = [&](size_t i) {
    return toLight[i][0] * r + toLight[i][1] * g + toLight[i][2] * b +
           toLight[i][3];
  };
  return {row(0), row(1), row(2)};
}
