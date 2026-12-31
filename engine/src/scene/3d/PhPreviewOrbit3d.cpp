#include "scene/3d/PhPreviewOrbit3d.hpp"

#include "scene/3d/PhNode3d.hpp"

void PhPreviewOrbit3d::frame(const PhVector3f &center, float distance,
                             const PhVector3f &direction) {
  _center = center;
  _distance = distance;
  // The camera looks along +Z, back at the centre.
  _home = PhQuaternionf::lookAt(-direction.normalized());
  _rotation = _home;
}

void PhPreviewOrbit3d::aim(const PhVector3f &center, float distance) {
  _center = center;
  _distance = distance;
}

void PhPreviewOrbit3d::rotate(float yaw, float pitch) {
  const PhVector3f right = (_rotation * PhVector3f::UnitX()).normalized();
  const PhQuaternionf turn =
      (PhQuaternionf(PhVector3f::UnitY(), yaw) * PhQuaternionf(right, pitch))
          .normalized();
  _rotation = (turn * _rotation).normalized();
}

void PhPreviewOrbit3d::reset() { _rotation = _home; }

void PhPreviewOrbit3d::apply(PhNode3d &camera) const {
  const PhVector3f forward = _rotation * PhVector3f::UnitZ();
  camera.transform().setPosition(_center - forward * _distance);
  camera.transform().setRotation(_rotation);
}
