#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

// Where gravity points in the body frame, from an IMU on the body: the gyro
// turns the estimate, the accelerometer pulls it back while it reads about
// one g (a body shaking or falling does not). What a walking policy observes
// as the body's attitude, and what a safety layer measures a fall by: an
// accelerometer alone reads an impact or a drop as a tilt.
class PH_API PhGravityEstimate {
public:
  // gyro in rad/s, accel in m/s^2 (at rest it reads +9.81 up), both in the
  // body frame; dt the time since the previous sample, s.
  void update(const PhVector3f &gyro, const PhVector3f &accel, float dt);
  // Whether a sample near one g has set it yet.
  bool valid() const { return _valid; }
  // Unit vector; (0, 0, -1) upright.
  PhVector3f projected() const { return _gravity; }
  // How far the body's z axis leans from straight up, degrees.
  float tiltDegrees() const;

private:
  PhVector3f _gravity = PhVector3f(0.0f, 0.0f, -1.0f);
  bool _valid = false;
};
