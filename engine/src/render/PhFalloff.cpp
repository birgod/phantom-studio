#include "render/PhFalloff.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

PhFalloff::Curve PhFalloff::curve() const {
  Curve curve{};
  if (falloffCurve.empty())
    return curve;
  for (int i = 0; i < Samples; ++i) {
    const double value = falloffCurve.evaluate(double(i) / double(Samples - 1));
    curve[i] = std::isfinite(value)
                   ? static_cast<float>(std::clamp(value, 0.0, 1.0))
                   : 0.0f;
  }
  return curve;
}

float PhFalloff::areaCode() const {
  return static_cast<float>(area) +
         (area == PhFalloffArea::Linear ? static_cast<float>(direction) : 0.0f);
}

float PhFalloff::howCode() const {
  return (outside ? 1.0f : 0.0f) + (falloffCurve.empty() ? 0.0f : 2.0f);
}

bool PhFalloff::hasCurve(const PhAnimationChannel &curve) const {
  return std::ranges::equal(falloffCurve.keys(), curve.keys(),
                            [](const PhKeyframe &a, const PhKeyframe &b) {
                              return a.time == b.time && a.value == b.value &&
                                     a.inTangent == b.inTangent &&
                                     a.outTangent == b.outTangent &&
                                     a.interp == b.interp && a.ease == b.ease;
                            });
}

PH_REGISTRATION {
  PhEnum<PhFalloffArea>("FalloffArea")
      .module("Render")
      .value("Everywhere", PhFalloffArea::Everywhere)
      .value("Sphere", PhFalloffArea::Sphere)
      .value("Box", PhFalloffArea::Box)
      .value("Linear", PhFalloffArea::Linear);

  PhEnum<PhFalloffAxis>("FalloffAxis")
      .module("Render")
      .value("X", PhFalloffAxis::X)
      .value("Y", PhFalloffAxis::Y)
      .value("Z", PhFalloffAxis::Z);
}
