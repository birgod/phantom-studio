#pragma once

#include "PhVrmModel.hpp"

#include <span>

#include <Eigen/Geometry>

// VRM's spring bone step, knowing no node: one joint's tail, in the world.

// A collider where it is now: a sphere around `a`, or a capsule from `a` to
// `b`.
struct PhVrmSpringShape {
  Eigen::Vector3d a = Eigen::Vector3d::Zero();
  Eigen::Vector3d b = Eigen::Vector3d::Zero();
  double radius = 0.0;
  bool capsule = false;
};

// Where a joint's tail goes next: on from where it was (`current`, `previous`
// the step before) as far as the drag lets it, pulled back towards where it
// rests (`rest`, the direction from the head) by the stiffness and down the
// gravity -- each as far as `dt` -- then kept `length` from the head and out
// of the colliders.
Eigen::Vector3d phVrmSpringStep(const Eigen::Vector3d &head,
                                const Eigen::Vector3d &current,
                                const Eigen::Vector3d &previous,
                                const Eigen::Vector3d &rest, double length,
                                const PhVrmSpringJoint &joint, double dt,
                                std::span<const PhVrmSpringShape> colliders);

// `tail` pushed out of each collider by `hitRadius` and back to `length` from
// the head.
Eigen::Vector3d phVrmSpringCollide(const Eigen::Vector3d &head,
                                   Eigen::Vector3d tail, double length,
                                   double hitRadius,
                                   std::span<const PhVrmSpringShape> colliders);
