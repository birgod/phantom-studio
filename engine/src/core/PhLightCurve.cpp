#include "core/PhLightCurve.hpp"

#include <algorithm>
#include <cmath>

namespace {

// One channel of the curve at `signal`.
float along(const std::vector<PhRgbF> &entries, float signal,
            float PhRgbF::*channel) {
  const float at =
      std::clamp(signal, 0.0f, 1.0f) * static_cast<float>(entries.size() - 1);
  const size_t below = std::min(static_cast<size_t>(at), entries.size() - 2);
  return std::lerp(entries[below].*channel, entries[below + 1].*channel,
                   at - static_cast<float>(below));
}

} // namespace

PhRgbF PhLightCurve::operator()(const PhRgbF &signal) const {
  if (entries.size() < 2)
    return {};
  const float r = along(entries, signal.r, &PhRgbF::r);
  const float g = along(entries, signal.g, &PhRgbF::g);
  const float b = along(entries, signal.b, &PhRgbF::b);
  const auto row = [&](size_t i) {
    return toLight[i][0] * r + toLight[i][1] * g + toLight[i][2] * b +
           toLight[i][3];
  };
  return {row(0), row(1), row(2)};
}

PhLightCurve PhLightCurve::ofExpanded() const {
  PhLightCurve expanded = *this;
  if (entries.size() < 2)
    return expanded;
  const float last = static_cast<float>(entries.size() - 1);
  for (size_t i = 0; i < entries.size(); ++i) {
    const float code = (16.0f + 219.0f * static_cast<float>(i) / last) / 255.0f;
    expanded.entries[i] = {along(entries, code, &PhRgbF::r),
                           along(entries, code, &PhRgbF::g),
                           along(entries, code, &PhRgbF::b)};
  }
  return expanded;
}
