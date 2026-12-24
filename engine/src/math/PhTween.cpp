#include "math/PhTween.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

// Each as it eases in; the other two are made of that.
using EaseIn = double (*)(double);

double power(double t, int n) {
  double result = t;
  while (--n > 0)
    result *= t;
  return result;
}

double sineIn(double t) { return 1.0 - std::cos(t * std::numbers::pi / 2.0); }
double quartIn(double t) { return power(t, 4); }
double quintIn(double t) { return power(t, 5); }
// Moved a little to be nothing at 0.
double expoIn(double t) {
  constexpr double kLeast = 1.0 / 1024.0;
  return (std::exp2(10.0 * (t - 1.0)) - kLeast) / (1.0 - kLeast);
}
double circIn(double t) { return 1.0 - std::sqrt(1.0 - t * t); }
// A tenth of the way back at its furthest.
double backIn(double t) {
  constexpr double kBack = 1.70158;
  return t * t * ((kBack + 1.0) * t - kBack);
}
double elasticIn(double t) {
  return -expoIn(t) * std::sin((t - 1.075) * 2.0 * std::numbers::pi / 0.3);
}
double bounceOut(double t) {
  constexpr double kFall = 7.5625;
  constexpr double kPart = 1.0 / 2.75;
  if (t < kPart)
    return kFall * t * t;
  if (t < 2.0 * kPart) {
    t -= 1.5 * kPart;
    return kFall * t * t + 0.75;
  }
  if (t < 2.5 * kPart) {
    t -= 2.25 * kPart;
    return kFall * t * t + 0.9375;
  }
  t -= 2.625 * kPart;
  return kFall * t * t + 0.984375;
}
double bounceIn(double t) { return 1.0 - bounceOut(1.0 - t); }

double out(EaseIn in, double t) { return 1.0 - in(1.0 - t); }
double inOut(EaseIn in, double t) {
  return t < 0.5 ? in(2.0 * t) / 2.0 : 1.0 - in(2.0 - 2.0 * t) / 2.0;
}

} // namespace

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
  case PhTweenEasing::EaseInSine:
    return sineIn(t);
  case PhTweenEasing::EaseOutSine:
    return out(sineIn, t);
  case PhTweenEasing::EaseInOutSine:
    return inOut(sineIn, t);
  case PhTweenEasing::EaseInQuart:
    return quartIn(t);
  case PhTweenEasing::EaseOutQuart:
    return out(quartIn, t);
  case PhTweenEasing::EaseInOutQuart:
    return inOut(quartIn, t);
  case PhTweenEasing::EaseInQuint:
    return quintIn(t);
  case PhTweenEasing::EaseOutQuint:
    return out(quintIn, t);
  case PhTweenEasing::EaseInOutQuint:
    return inOut(quintIn, t);
  case PhTweenEasing::EaseInExpo:
    return expoIn(t);
  case PhTweenEasing::EaseOutExpo:
    return out(expoIn, t);
  case PhTweenEasing::EaseInOutExpo:
    return inOut(expoIn, t);
  case PhTweenEasing::EaseInCirc:
    return circIn(t);
  case PhTweenEasing::EaseOutCirc:
    return out(circIn, t);
  case PhTweenEasing::EaseInOutCirc:
    return inOut(circIn, t);
  case PhTweenEasing::EaseInBack:
    return backIn(t);
  case PhTweenEasing::EaseOutBack:
    return out(backIn, t);
  case PhTweenEasing::EaseInOutBack:
    return inOut(backIn, t);
  case PhTweenEasing::EaseInElastic:
    return elasticIn(t);
  case PhTweenEasing::EaseOutElastic:
    return out(elasticIn, t);
  case PhTweenEasing::EaseInOutElastic:
    return inOut(elasticIn, t);
  case PhTweenEasing::EaseInBounce:
    return bounceIn(t);
  case PhTweenEasing::EaseOutBounce:
    return out(bounceIn, t);
  case PhTweenEasing::EaseInOutBounce:
    return inOut(bounceIn, t);
  }
  return t;
}

double PhTween::bezier(double t, const PhVector2f &leave,
                       const PhVector2f &arrive) {
  t = clamp01(t);
  const auto along = [](double s, double a, double b) {
    const double r = 1.0 - s;
    return 3.0 * r * r * s * a + 3.0 * r * s * s * b + s * s * s;
  };
  // Where on the curve that time is: it goes forward all the way, so between
  // what is before and what is after.
  const double x1 = clamp01(leave.x()), x2 = clamp01(arrive.x());
  double low = 0.0, high = 1.0, s = t;
  for (int i = 0; i < 40; ++i) {
    const double off = along(s, x1, x2) - t;
    if (std::abs(off) < 1e-9)
      break;
    (off > 0.0 ? high : low) = s;
    const double r = 1.0 - s;
    const double slope =
        3.0 * r * r * x1 + 6.0 * r * s * (x2 - x1) + 3.0 * s * s * (1.0 - x2);
    const double next = slope > 1e-6 ? s - off / slope : low;
    s = next > low && next < high ? next : (low + high) / 2.0;
  }
  return along(s, leave.y(), arrive.y());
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
      .value("EaseInOutCubic", PhTweenEasing::EaseInOutCubic)
      .value("EaseInSine", PhTweenEasing::EaseInSine)
      .value("EaseOutSine", PhTweenEasing::EaseOutSine)
      .value("EaseInOutSine", PhTweenEasing::EaseInOutSine)
      .value("EaseInQuart", PhTweenEasing::EaseInQuart)
      .value("EaseOutQuart", PhTweenEasing::EaseOutQuart)
      .value("EaseInOutQuart", PhTweenEasing::EaseInOutQuart)
      .value("EaseInQuint", PhTweenEasing::EaseInQuint)
      .value("EaseOutQuint", PhTweenEasing::EaseOutQuint)
      .value("EaseInOutQuint", PhTweenEasing::EaseInOutQuint)
      .value("EaseInExpo", PhTweenEasing::EaseInExpo)
      .value("EaseOutExpo", PhTweenEasing::EaseOutExpo)
      .value("EaseInOutExpo", PhTweenEasing::EaseInOutExpo)
      .value("EaseInCirc", PhTweenEasing::EaseInCirc)
      .value("EaseOutCirc", PhTweenEasing::EaseOutCirc)
      .value("EaseInOutCirc", PhTweenEasing::EaseInOutCirc)
      .value("EaseInBack", PhTweenEasing::EaseInBack)
      .value("EaseOutBack", PhTweenEasing::EaseOutBack)
      .value("EaseInOutBack", PhTweenEasing::EaseInOutBack)
      .value("EaseInElastic", PhTweenEasing::EaseInElastic)
      .value("EaseOutElastic", PhTweenEasing::EaseOutElastic)
      .value("EaseInOutElastic", PhTweenEasing::EaseInOutElastic)
      .value("EaseInBounce", PhTweenEasing::EaseInBounce)
      .value("EaseOutBounce", PhTweenEasing::EaseOutBounce)
      .value("EaseInOutBounce", PhTweenEasing::EaseInOutBounce);
}
