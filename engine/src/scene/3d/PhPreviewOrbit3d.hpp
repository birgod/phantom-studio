#pragma once

#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

class PhNode3d;

// The camera of an offscreen preview: looks at a centre from a fixed distance
// and turns around it. The view is held as a quaternion, as the viewport's
// trackball is, so it passes freely over the top and the bottom -- a yaw/pitch
// pair has to stop short of straight up, and a lookAt there has no up to roll
// by.
class PH_API PhPreviewOrbit3d {
private:
  PhVector3f _center = PhVector3f::Zero();
  float _distance = 1.0f;
  PhQuaternionf _home = PhQuaternionf::Identity();
  PhQuaternionf _rotation = PhQuaternionf::Identity();

public:
  // Look at `center` from `distance` along `direction` (centre -> camera).
  // That view is also where reset() returns.
  void frame(const PhVector3f &center, float distance,
             const PhVector3f &direction);
  // Look at another place, from where it was looked at from.
  void aim(const PhVector3f &center, float distance);
  // Yaw spins around world up, pitch around the camera's own right axis,
  // radians. Positive pitch raises the camera.
  void rotate(float yaw, float pitch);
  void reset();

  void apply(PhNode3d &camera) const;
};
