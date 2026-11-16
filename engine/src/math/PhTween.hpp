#pragma once

#include "reflection/PhApi.hpp"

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
};

class PH_API PhTween {
public:
  static double clamp01(double t);
  static double ease(double t, PhTweenEasing easing);
  static double evaluate(double from, double to, double progress,
                         PhTweenEasing easing = PhTweenEasing::Linear);
};
