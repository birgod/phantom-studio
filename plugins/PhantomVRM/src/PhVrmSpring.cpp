#include "PhVrmSpring.hpp"

#include <algorithm>

namespace {

Eigen::Vector3d atLength(const Eigen::Vector3d &head,
                         const Eigen::Vector3d &tail, double length) {
  const Eigen::Vector3d along = tail - head;
  const double norm = along.norm();
  return norm > 1e-12 ? Eigen::Vector3d(head + along * (length / norm)) : tail;
}

} // namespace

Eigen::Vector3d phVrmSpringStep(const Eigen::Vector3d &head,
                                const Eigen::Vector3d &current,
                                const Eigen::Vector3d &previous,
                                const Eigen::Vector3d &rest, double length,
                                const PhVrmSpringJoint &joint, double dt,
                                std::span<const PhVrmSpringShape> colliders) {
  const Eigen::Vector3d inertia =
      (current - previous) * (1.0 - std::clamp<double>(joint.dragForce, 0, 1));
  const Eigen::Vector3d stiffness = rest * (joint.stiffness * dt);
  const Eigen::Vector3d gravity =
      joint.gravityDir.toEigen().cast<double>() * (joint.gravityPower * dt);
  const Eigen::Vector3d next =
      atLength(head, current + inertia + stiffness + gravity, length);
  return phVrmSpringCollide(head, next, length, joint.hitRadius, colliders);
}

Eigen::Vector3d
phVrmSpringCollide(const Eigen::Vector3d &head, Eigen::Vector3d tail,
                   double length, double hitRadius,
                   std::span<const PhVrmSpringShape> colliders) {
  for (const PhVrmSpringShape &shape : colliders) {
    // The nearest point of the shape's core: its centre, or along a capsule.
    Eigen::Vector3d core = shape.a;
    if (shape.capsule) {
      const Eigen::Vector3d along = shape.b - shape.a;
      const double squared = along.squaredNorm();
      if (squared > 1e-12)
        core +=
            along * std::clamp((tail - shape.a).dot(along) / squared, 0.0, 1.0);
    }
    const Eigen::Vector3d away = tail - core;
    const double reach = shape.radius + hitRadius;
    const double distance = away.norm();
    if (distance >= reach || distance < 1e-12)
      continue;
    tail = atLength(head, core + away * (reach / distance), length);
  }
  return tail;
}
