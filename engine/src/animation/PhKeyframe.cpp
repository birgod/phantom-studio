#include "animation/PhKeyframe.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

bool PhKeyEase::isUnset() const { return *this == PhKeyEase(); }

PhKeyEase PhKeyEase::like(PhTweenEasing easing) {
  PhKeyEase made;
  made.easing = easing;
  const auto handles = [&made](float x1, float y1, float x2, float y2) {
    made.leave = {x1, y1};
    made.arrive = {x2, y2};
    return made;
  };
  constexpr float kThird = 1.0f / 3.0f;
  switch (easing) {
  case PhTweenEasing::Linear:
    return handles(kThird, kThird, 2.0f * kThird, 2.0f * kThird);
  case PhTweenEasing::SmootherStep:
    return handles(0.45f, 0.0f, 0.55f, 1.0f);
  // These four are cubics of the time, which handles do exactly.
  case PhTweenEasing::EaseInQuad:
    return handles(kThird, 0.0f, 2.0f * kThird, kThird);
  case PhTweenEasing::EaseOutQuad:
    return handles(kThird, 2.0f * kThird, 2.0f * kThird, 1.0f);
  case PhTweenEasing::EaseInCubic:
    return handles(kThird, 0.0f, 2.0f * kThird, 0.0f);
  case PhTweenEasing::EaseOutCubic:
    return handles(kThird, 1.0f, 2.0f * kThird, 1.0f);
  // The rest are the ones CSS is commonly written with.
  case PhTweenEasing::EaseInOutQuad:
    return handles(0.45f, 0.0f, 0.55f, 1.0f);
  case PhTweenEasing::EaseInOutCubic:
    return handles(0.65f, 0.0f, 0.35f, 1.0f);
  case PhTweenEasing::EaseInSine:
    return handles(0.12f, 0.0f, 0.39f, 0.0f);
  case PhTweenEasing::EaseOutSine:
    return handles(0.61f, 1.0f, 0.88f, 1.0f);
  case PhTweenEasing::EaseInOutSine:
    return handles(0.37f, 0.0f, 0.63f, 1.0f);
  case PhTweenEasing::EaseInQuart:
    return handles(0.5f, 0.0f, 0.75f, 0.0f);
  case PhTweenEasing::EaseOutQuart:
    return handles(0.25f, 1.0f, 0.5f, 1.0f);
  case PhTweenEasing::EaseInOutQuart:
    return handles(0.76f, 0.0f, 0.24f, 1.0f);
  case PhTweenEasing::EaseInQuint:
    return handles(0.64f, 0.0f, 0.78f, 0.0f);
  case PhTweenEasing::EaseOutQuint:
    return handles(0.22f, 1.0f, 0.36f, 1.0f);
  case PhTweenEasing::EaseInOutQuint:
    return handles(0.83f, 0.0f, 0.17f, 1.0f);
  case PhTweenEasing::EaseInExpo:
    return handles(0.7f, 0.0f, 0.84f, 0.0f);
  case PhTweenEasing::EaseOutExpo:
    return handles(0.16f, 1.0f, 0.3f, 1.0f);
  case PhTweenEasing::EaseInOutExpo:
    return handles(0.87f, 0.0f, 0.13f, 1.0f);
  case PhTweenEasing::EaseInCirc:
    return handles(0.55f, 0.0f, 1.0f, 0.45f);
  case PhTweenEasing::EaseOutCirc:
    return handles(0.0f, 0.55f, 0.45f, 1.0f);
  case PhTweenEasing::EaseInOutCirc:
    return handles(0.85f, 0.0f, 0.15f, 1.0f);
  case PhTweenEasing::EaseInBack:
    return handles(0.36f, 0.0f, 0.66f, -0.56f);
  case PhTweenEasing::EaseOutBack:
    return handles(0.34f, 1.56f, 0.64f, 1.0f);
  case PhTweenEasing::EaseInOutBack:
    return handles(0.68f, -0.6f, 0.32f, 1.6f);
  default:
    return made;
  }
}

PhKeyNumbers::PhKeyNumbers(std::vector<float> values) {
  setValues(std::move(values));
}

const std::vector<float> &PhKeyNumbers::values() const {
  static const std::vector<float> none;
  return _values ? *_values : none;
}

void PhKeyNumbers::setValues(std::vector<float> values) {
  _values = values.empty()
                ? nullptr
                : std::make_shared<const std::vector<float>>(std::move(values));
}

double PhKeyframe::progress(double part) const {
  switch (interp) {
  case PhKeyInterp::Constant:
    return 0.0;
  case PhKeyInterp::Eased:
    return PhTween::ease(part, ease.easing);
  case PhKeyInterp::Handles:
    return PhTween::bezier(part, ease.leave, ease.arrive);
  case PhKeyInterp::Linear:
  case PhKeyInterp::Bezier:
  case PhKeyInterp::Auto:
    break;
  }
  return part;
}

PH_REGISTRATION {
  PhEnum<PhKeyInterp>("KeyInterp")
      .module("Animation")
      .value("Constant", PhKeyInterp::Constant)
      .value("Linear", PhKeyInterp::Linear)
      .value("Bezier", PhKeyInterp::Bezier)
      .value("Auto", PhKeyInterp::Auto)
      .value("Eased", PhKeyInterp::Eased)
      .value("Handles", PhKeyInterp::Handles);
}

PH_REGISTRATION {
  PhType<PhKeyEase>("KeyEase")
      .module("Animation")
      .constructor<>()
      .property("easing", &PhKeyEase::easing)
      .property("leave", &PhKeyEase::leave)
      .property("arrive", &PhKeyEase::arrive)
      .readOnlyProperty("unset", &PhKeyEase::isUnset);
}

PH_REGISTRATION {
  PhType<PhKeyNumbers>("KeyNumbers")
      .module("Animation")
      .constructor<>()
      .property("values", &PhKeyNumbers::values, &PhKeyNumbers::setValues)
      .readOnlyProperty("empty", &PhKeyNumbers::isEmpty);
}

PH_REGISTRATION {
  PhType<PhKeyframe>("Keyframe")
      .module("Animation")
      .constructor<>()
      .property("time", &PhKeyframe::time)
      .property("value", &PhKeyframe::value)
      .property("inTangent", &PhKeyframe::inTangent)
      .property("outTangent", &PhKeyframe::outTangent)
      .property("interp", &PhKeyframe::interp)
      .property("ease", &PhKeyframe::ease)
      .meta(PhMeta::OmitWhen, "unset")
      .property("numbers", &PhKeyframe::numbers)
      .meta(PhMeta::OmitWhen, "empty");
}