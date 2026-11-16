#include "kinematics/PhTwoBoneIk.hpp"

#include <algorithm>
#include <cmath>

namespace {

using Vec3 = Eigen::Vector3d;
using Quat = Eigen::Quaterniond;

double angleBetween(const Vec3 &u, const Vec3 &v) {
  return std::acos(std::clamp(u.normalized().dot(v.normalized()), -1.0, 1.0));
}

// Some direction across `along`, for a limb held dead straight.
Vec3 across(const Vec3 &along) {
  const Vec3 side = along.cross(Vec3::UnitY());
  return side.squaredNorm() > 1e-12 ? side : along.cross(Vec3::UnitX());
}

} // namespace

PhTwoBoneIkSolution
phSolveTwoBoneIk(const PhVector3d &aIn, const PhVector3d &bIn,
                 const PhVector3d &cIn, const PhQuaterniond &upper,
                 const PhQuaterniond &lower, const PhVector3d &targetIn,
                 const std::optional<PhVector3d> &pole) {
  const Vec3 a = aIn.toEigen(), b = bIn.toEigen(), c = cIn.toEigen(),
             t = targetIn.toEigen();
  const Quat aR = upper.toEigen().normalized(),
             bR = lower.toEigen().normalized();

  // Law of cosines for the new angles at the shoulder and the elbow, the
  // reach kept short of straight so that the elbow keeps a direction.
  constexpr double kEps = 1e-6;
  const double lab = (b - a).norm();
  const double lcb = (c - b).norm();
  if (lab < kEps || lcb < kEps)
    return {upper, lower};
  const double reach =
      std::clamp((t - a).norm(), std::abs(lab - lcb) + kEps, lab + lcb - kEps);
  const double acAb0 = angleBetween(c - a, b - a);
  const double baBc0 = angleBetween(a - b, c - b);
  const double acAt0 = angleBetween(c - a, t - a);
  const double acAb1 = std::acos(
      std::clamp((lcb * lcb - lab * lab - reach * reach) / (-2.0 * lab * reach),
                 -1.0, 1.0));
  const double baBc1 = std::acos(std::clamp(
      (reach * reach - lab * lab - lcb * lcb) / (-2.0 * lab * lcb), -1.0, 1.0));

  // Bend in the plane the limb bends in now (or, straight, any plane: the
  // pole turns it after), then swing the bent limb onto the target.
  Vec3 bendAxis = (c - a).cross(b - a);
  if (bendAxis.squaredNorm() < 1e-12)
    bendAxis = (c - a).cross(across(c - a));
  bendAxis.normalize();
  const Vec3 swingAxis = (c - a).cross(t - a);
  const Quat swing =
      swingAxis.squaredNorm() > 1e-12
          ? Quat(Eigen::AngleAxisd(acAt0, swingAxis.normalized()))
          : Quat::Identity();
  const Quat shoulder(Eigen::AngleAxisd(acAb1 - acAb0, bendAxis));
  const Quat elbow(Eigen::AngleAxisd(baBc1 - baBc0, bendAxis));
  Quat aR1 = swing * shoulder * aR;
  Quat bR1 = swing * shoulder * elbow * bR;

  // The pole: turn the whole limb about the line to the target until the
  // elbow points at it. The hand, on that line, stays.
  if (pole) {
    const Vec3 line = (t - a).normalized();
    const Vec3 elbowAt = swing * shoulder * (b - a);
    const Vec3 toPole = pole->toEigen() - a;
    const Vec3 u = elbowAt - line * elbowAt.dot(line);
    const Vec3 v = toPole - line * toPole.dot(line);
    if (u.squaredNorm() > 1e-12 && v.squaredNorm() > 1e-12) {
      const Quat twist(
          Eigen::AngleAxisd(std::atan2(line.dot(u.cross(v)), u.dot(v)), line));
      aR1 = twist * aR1;
      bR1 = twist * bR1;
    }
  }
  return {PhQuaterniond(aR1.normalized()), PhQuaterniond(bR1.normalized())};
}
