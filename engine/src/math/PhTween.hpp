#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

// How something gets from one value to another: slowly off the first (In), onto
// the second (Out), or both. Back goes a little the other way first, or past
// its end; Elastic swings about it; Bounce falls onto it.
enum class PhTweenEasing {
  Linear,
  SmoothStep,
  SmootherStep,
  EaseInQuad,
  EaseOutQuad,
  EaseInOutQuad,
  EaseInCubic,
  EaseOutCubic,
  EaseInOutCubic,
  EaseInSine,
  EaseOutSine,
  EaseInOutSine,
  EaseInQuart,
  EaseOutQuart,
  EaseInOutQuart,
  EaseInQuint,
  EaseOutQuint,
  EaseInOutQuint,
  EaseInExpo,
  EaseOutExpo,
  EaseInOutExpo,
  EaseInCirc,
  EaseOutCirc,
  EaseInOutCirc,
  EaseInBack,
  EaseOutBack,
  EaseInOutBack,
  EaseInElastic,
  EaseOutElastic,
  EaseInOutElastic,
  EaseInBounce,
  EaseOutBounce,
  EaseInOutBounce,
};

class PH_API PhTween {
public:
  static double clamp01(double t);
  // 0 at 0 and 1 at 1; Back and Elastic go past both in between.
  static double ease(double t, PhTweenEasing easing);
  // Along the cubic Bezier from (0, 0) to (1, 1) with these two handles, time
  // across and value up: cubic-bezier() of CSS. Time only goes forward, so
  // across they are held to 0..1.
  static double bezier(double t, const PhVector2f &leave,
                       const PhVector2f &arrive);
  static double evaluate(double from, double to, double progress,
                         PhTweenEasing easing = PhTweenEasing::Linear);
};