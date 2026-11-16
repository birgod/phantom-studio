#include "physics/PhPhysicsMuscle.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr float minimum = 1e-8f;

float activeLengthGain(float length, float lower, float upper) {
  if (length < lower || length > upper)
    return 0.0f;
  const float a = 0.5f * (lower + 1.0f);
  const float b = 0.5f * (1.0f + upper);
  if (length <= a) {
    const float x = (length - lower) / std::max(minimum, a - lower);
    return 0.5f * x * x;
  }
  if (length <= 1.0f) {
    const float x = (1.0f - length) / std::max(minimum, 1.0f - a);
    return 1.0f - 0.5f * x * x;
  }
  if (length <= b) {
    const float x = (length - 1.0f) / std::max(minimum, b - 1.0f);
    return 1.0f - 0.5f * x * x;
  }
  const float x = (upper - length) / std::max(minimum, upper - b);
  return 0.5f * x * x;
}
} // namespace

float phPhysicsMuscleActivation(const PhPhysicsMuscleDesc &muscle,
                                float control, float activation,
                                float timestep) {
  control = std::clamp(control, 0.0f, 1.0f);
  activation = std::clamp(activation, 0.0f, 1.0f);
  const float scale = 0.5f + 1.5f * activation;
  const float activationTime = muscle.activationTimeConstant * scale;
  const float deactivationTime =
      muscle.deactivationTimeConstant / std::max(minimum, scale);
  float timeConstant = control > activation ? activationTime : deactivationTime;
  if (muscle.smoothingWidth > minimum) {
    const float x = std::clamp(
        (control - activation) / muscle.smoothingWidth + 0.5f, 0.0f, 1.0f);
    const float sigmoid = x * x * x * (3.0f * x * (2.0f * x - 5.0f) + 10.0f);
    timeConstant =
        deactivationTime + (activationTime - deactivationTime) * sigmoid;
  }
  if (timeConstant <= 0.0f)
    return control;
  const float blend = 1.0f - std::exp(-timestep / timeConstant);
  return std::clamp(activation + (control - activation) * blend, 0.0f, 1.0f);
}

float phPhysicsMuscleTension(const PhPhysicsMuscleDesc &muscle, float length,
                             float velocity, float activation) {
  const float operatingSpan =
      muscle.operatingRangeMax - muscle.operatingRangeMin;
  const float lengthSpan = muscle.lengthRangeMax - muscle.lengthRangeMin;
  if (operatingSpan <= minimum || lengthSpan <= minimum)
    return std::max(0.0f, muscle.peakForce * activation);

  const float optimumLength = lengthSpan / operatingSpan;
  const float normalizedLength =
      muscle.operatingRangeMin +
      (length - muscle.lengthRangeMin) / std::max(minimum, optimumLength);
  const float normalizedVelocity =
      velocity /
      std::max(minimum, optimumLength * muscle.normalizedVelocityMax);

  const float lengthGain = activeLengthGain(
      normalizedLength, muscle.normalizedLengthMin, muscle.normalizedLengthMax);
  const float velocityGain = [&] {
    if (normalizedVelocity <= -1.0f)
      return 0.0f;
    if (normalizedVelocity <= 0.0f) {
      const float x = normalizedVelocity + 1.0f;
      return x * x;
    }
    const float y = muscle.activeForceMax - 1.0f;
    if (normalizedVelocity <= y)
      return muscle.activeForceMax - (y - normalizedVelocity) *
                                         (y - normalizedVelocity) /
                                         std::max(minimum, y);
    return muscle.activeForceMax;
  }();

  float passive = 0.0f;
  const float b = 0.5f * (1.0f + muscle.normalizedLengthMax);
  if (normalizedLength > 1.0f && normalizedLength <= b) {
    const float x = (normalizedLength - 1.0f) / std::max(minimum, b - 1.0f);
    passive = muscle.passiveForceMax * 0.5f * x * x;
  } else if (normalizedLength > b) {
    const float x = (normalizedLength - b) / std::max(minimum, b - 1.0f);
    passive = muscle.passiveForceMax * (0.5f + x);
  }

  return std::max(0.0f, muscle.peakForce *
                            (lengthGain * velocityGain * activation + passive));
}
