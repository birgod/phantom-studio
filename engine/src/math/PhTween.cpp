#include "math/PhTween.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

double PhTween::clamp01(double t) { return std::clamp(t, 0.0, 1.0); }

double PhTween::ease(double t, PhTweenEasing easing) {
  t = clamp01(t);

  switch (easing) {
  case PhTweenEasing::Linear:
    return t;
  case PhTweenEasing::SmoothStep:
    return t * t * (3.0 - 2.0 * t);
  case PhTweenEasing::SmootherStep:
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
  case PhTweenEasing::EaseInQuad:
    return t * t;
  case PhTweenEasing::EaseOutQuad:
    return 1.0 - (1.0 - t) * (1.0 - t);
  case PhTweenEasing::EaseInOutQuad:
    return t < 0.5 ? 2.0 * t * t : 1.0 - std::pow(-2.0 * t + 2.0, 2.0) / 2.0;
  case PhTweenEasing::EaseInCubic:
    return t * t * t;
  case PhTweenEasing::EaseOutCubic:
    return 1.0 - std::pow(1.0 - t, 3.0);
  case PhTweenEasing::EaseInOutCubic:
    return t < 0.5 ? 4.0 * t * t * t
                   : 1.0 - std::pow(-2.0 * t + 2.0, 3.0) / 2.0;
  }
  return t;
}

double PhTween::evaluate(double from, double to, double progress,
                         PhTweenEasing easing) {
  const double t = ease(progress, easing);
  return from + (to - from) * t;
}

PH_REGISTRATION {
  PhEnum<PhTweenEasing>("TweenEasing")
      .module("Math")
      .value("Linear", PhTweenEasing::Linear)
      .value("SmoothStep", PhTweenEasing::SmoothStep)
      .value("SmootherStep", PhTweenEasing::SmootherStep)
      .value("EaseInQuad", PhTweenEasing::EaseInQuad)
      .value("EaseOutQuad", PhTweenEasing::EaseOutQuad)
      .value("EaseInOutQuad", PhTweenEasing::EaseInOutQuad)
      .value("EaseInCubic", PhTweenEasing::EaseInCubic)
      .value("EaseOutCubic", PhTweenEasing::EaseOutCubic)
      .value("EaseInOutCubic", PhTweenEasing::EaseInOutCubic);
}
