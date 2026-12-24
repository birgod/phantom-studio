#pragma once

#include "math/PhTween.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <vector>

// How the segment starting at a keyframe is interpolated toward the next key.
// The left key of a segment owns its outgoing interpolation.
enum class PhKeyInterp {
  Constant, // hold the left value until the next key
  Linear,   // straight line between the two key values
  Bezier,   // cubic Hermite using the keys' out/in tangents
  Auto,    // cubic Hermite with tangents derived from neighbours (no overshoot)
  Eased,   // by the function PhKeyEase::easing names
  Handles, // along the curve PhKeyEase::leave and arrive bend
};

// The way from a key to the next, for an Eased one and one with Handles: how
// much of it is done by how much of the time. The values have no part in it, so
// it is the same for a number, a rotation and a path.
struct PH_API PhKeyEase {
  PhTweenEasing easing = PhTweenEasing::EaseInOutCubic;
  // PhTween::bezier's. As they are it eases in and out, as SmoothStep does.
  PhVector2f leave{1.0f / 3.0f, 0.0f};
  PhVector2f arrive{2.0f / 3.0f, 1.0f};

  bool operator==(const PhKeyEase &) const = default;

  // As every key has it that nobody eased: a file has nothing of it.
  bool isUnset() const;
  // The handles nearest to one of the functions; those of SmoothStep for
  // Elastic and Bounce, which no two are like.
  static PhKeyEase like(PhTweenEasing easing);
};

// All of a value that no fixed count of numbers makes: a path, of any number of
// points. What they mean is its adapter's (PhAnimationValueAdapter::isWhole).
// Keys are copied a lot and these never change, so the copies share them.
class PH_API PhKeyNumbers {
public:
  PhKeyNumbers() = default;
  explicit PhKeyNumbers(std::vector<float> values);

  const std::vector<float> &values() const;
  void setValues(std::vector<float> values);
  bool isEmpty() const { return !_values; }

private:
  std::shared_ptr<const std::vector<float>> _values; // none, or some
};

// One scalar keyframe. Tangents are slopes in value-per-second and are only
// consulted by Bezier; Auto derives them from the neighbouring keys.
struct PH_API PhKeyframe {
  double time = 0.0; // seconds
  double value = 0.0;
  double inTangent = 0.0;  // value/second
  double outTangent = 0.0; // value/second
  PhKeyInterp interp = PhKeyInterp::Auto;
  PhKeyEase ease;
  PhKeyNumbers numbers; // of a whole value, whose keys have no `value`

  PhKeyframe() = default;
  PhKeyframe(double t, double v, PhKeyInterp i = PhKeyInterp::Auto)
      : time(t), value(v), interp(i) {}

  // How much of the way to the next key is done after `part` of the time, both
  // 0..1. For Bezier and Auto, whose way depends on the values, just `part`.
  double progress(double part) const;
};