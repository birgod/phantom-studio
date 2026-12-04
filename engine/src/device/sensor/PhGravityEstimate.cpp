#include "device/sensor/PhGravityEstimate.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

void PhGravityEstimate::update(const PhVector3f &gyro, const PhVector3f &accel,
                               float dt) {
  constexpr float kOneG = 9.81f;
  // How fast the accelerometer pulls the estimate back, per second.
  constexpr float kPull = 2.0f;
  const float g = accel.norm();
  const bool trusted = std::abs(g - kOneG) < 0.2f * kOneG;
  if (!_valid) {
    if (!trusted)
      return;
    _gravity = -accel / g;
    _valid = true;
    return;
  }
  // The body turns by gyro; gravity, fixed in the world, turns the other way.
  _gravity -= gyro.cross(_gravity) * dt;
  if (trusted)
    _gravity += (-accel / g - _gravity) * std::min(1.0f, kPull * dt);
  _gravity.normalize();
}

float PhGravityEstimate::tiltDegrees() const {
  return std::acos(std::clamp(-_gravity.z(), -1.0f, 1.0f)) * 180.0f /
         std::numbers::pi_v<float>;
}
