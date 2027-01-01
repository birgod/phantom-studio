#include "kinematics/PhSwing.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

using Vec3 = Eigen::Vector3f;

constexpr float kPi = std::numbers::pi_v<float>;

Vec3 sideOf(const Vec3 &at) {
  return at.norm() > 1e-9f ? Vec3(at.normalized()) : Vec3(Vec3::UnitY());
}

// As far from `head` as the bone is long.
Vec3 held(const Vec3 &head, const Vec3 &at, const Vec3 &rests, float length) {
  const Vec3 along = at - head;
  const float far = along.norm();
  return head +
         (far > 1e-9f ? Vec3(along * (length / far)) : Vec3(rests * length));
}

} // namespace

float PhSwingShape::away(const Vec3 &world, Vec3 &out) const {
  const Vec3 at = place.inverse() * world;
  Vec3 way = Vec3::UnitY();
  float distance = at.y();
  switch (kind) {
  case Kind::Plane:
    break;
  case Kind::Capsule: {
    Vec3 from = at;
    from.y() -= std::clamp(at.y(), -size.y(), size.y());
    way = sideOf(from);
    distance = from.norm() - size.x();
    break;
  }
  case Kind::Ellipsoid: {
    const Vec3 radii = size.cwiseMax(1e-6f);
    const Vec3 scaled = at.cwiseQuotient(radii);
    const Vec3 slope = scaled.cwiseQuotient(radii);
    way = sideOf(slope);
    const float steep = slope.norm();
    distance = steep > 1e-9f ? scaled.norm() * (scaled.norm() - 1.0f) / steep
                             : -radii.minCoeff();
    break;
  }
  case Kind::Box:
  case Kind::Cylinder: {
    // A cylinder is a box of two sides: across, and up.
    const bool isBox = kind == Kind::Box;
    const float across = std::hypot(at.x(), at.z());
    const Vec3 in =
        isBox ? Vec3(at.cwiseAbs() - size)
              : Vec3(across - size.x(), std::abs(at.y()) - size.y(), -1e9f);
    const auto axis = [&](int i) -> Vec3 {
      if (!isBox && i == 0)
        return across > 1e-9f ? Vec3(at.x() / across, 0.0f, at.z() / across)
                              : Vec3(Vec3::UnitX());
      return Vec3::Unit(i) * (at[i] < 0.0f ? -1.0f : 1.0f);
    };
    const Vec3 past = in.cwiseMax(0.0f);
    if (past.norm() > 0.0f) {
      way = Vec3::Zero();
      for (int i = 0; i < 3; ++i)
        if (past[i] > 0.0f)
          way += axis(i) * past[i];
      way.normalize();
      distance = past.norm();
    } else {
      int nearest = 0;
      distance = in.maxCoeff(&nearest);
      way = axis(nearest);
    }
    break;
  }
  }
  out = place.linear() * way;
  return distance;
}

void phSwing(PhSwingEnd &end, const Vec3 &head, const Vec3 &rests, float length,
             const PhSwingSettings &settings, const Vec3 &pull,
             std::span<const PhSwingTouch> touches, float seconds) {
  if (!(seconds > 0.0f) || !(length > 0.0f))
    return;
  const float pace = 2.0f * kPi * std::clamp(settings.stiffness, 0.0f, 12.0f);
  const Vec3 back = head + rests * length - end.at;
  const Vec3 before = end.at;
  end.speed += (back * (pace * pace) + pull) * seconds;
  // Without a spring there is still the air.
  end.speed /= 1.0f + 2.0f * std::max(settings.damping, 0.0f) *
                          std::max(pace, 2.0f) * seconds;
  Vec3 at = held(head, end.at + end.speed * seconds, rests, length);

  for (const PhSwingTouch &touch : touches) {
    Vec3 out;
    const float gap =
        touch.shape->away(at, out) - settings.radius - touch.allowed;
    if (gap < 0.0f)
      at = held(head, at - out * gap, rests, length);
  }

  const float most =
      std::clamp(settings.mostAngle, 0.0f, 180.0f) * kPi / 180.0f;
  const Vec3 along = (at - head) / length;
  if (const float angle =
          std::atan2(rests.cross(along).norm(), rests.dot(along));
      angle > most) {
    Vec3 about = rests.cross(along);
    about = about.norm() > 1e-6f ? Vec3(about.normalized())
                                 : rests.unitOrthogonal();
    at = head + Eigen::AngleAxisf(most, about) * rests * length;
  }
  end.at = at;
  end.speed = (at - before) / seconds;
}
