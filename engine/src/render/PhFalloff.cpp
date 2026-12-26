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

float PhFalloff::share(const PhVector3f &at, const PhVector3f &half,
                       const Curve &curve) const {
  if (area == PhFalloffArea::Everywhere)
    return 1.0f;
  const PhVector3f size(std::max(half.x(), 1e-4f), std::max(half.y(), 1e-4f),
                        std::max(half.z(), 1e-4f));
  float far = 0.0f;
  if (area == PhFalloffArea::Linear) {
    const int axis = static_cast<int>(direction);
    far = 0.5f - 0.5f * at[axis] / size[axis];
  } else {
    const auto q = at.toEigen().cwiseAbs().cwiseQuotient(size.toEigen()).eval();
    far = area == PhFalloffArea::Sphere ? q.norm() : q.maxCoeff();
  }
  const float soft = std::clamp(falloff, 0.0f, 1.0f);
  const float way = soft > 0.0f   ? std::clamp((1.0f - far) / soft, 0.0f, 1.0f)
                    : far <= 1.0f ? 1.0f
                                  : 0.0f;
  float share = way * way * (3.0f - 2.0f * way);
  if (!falloffCurve.empty()) {
    const float place = way * static_cast<float>(Samples - 1);
    const int from = std::min(static_cast<int>(place), Samples - 2);
    share = far <= 1.0f ? std::lerp(curve[from], curve[from + 1],
                                    place - static_cast<float>(from))
                        : 0.0f;
  }
  return outside ? 1.0f - share : share;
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
