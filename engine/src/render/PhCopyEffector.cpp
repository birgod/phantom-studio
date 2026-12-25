#include "render/PhCopyEffector.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

namespace {

// Gradient noise goes a little past 1.
constexpr float kMostNoise = 1.1f;

float mostOf(const PhCopyEffector &effector) {
  return std::abs(effector.strength) *
         (effector.kind == PhCopyEffectorKind::Noise ? kMostNoise : 1.0f);
}

} // namespace

bool PhCopyEffector::isFinite() const {
  return std::isfinite(strength) && std::isfinite(falloff) &&
         offset.toEigen().allFinite() && rotation.toEigen().allFinite() &&
         scale.toEigen().allFinite() && std::isfinite(color.r) &&
         std::isfinite(color.g) && std::isfinite(color.b) &&
         std::isfinite(color.a) && std::isfinite(colorAmount) &&
         std::isfinite(size) && std::isfinite(speed) &&
         pictureSize.toEigen().allFinite();
}

float PhCopyEffector::farthest() const {
  return drives() ? offset.norm() * mostOf(*this) : 0.0f;
}

float PhCopyEffector::largest() const {
  if (!drives())
    return 1.0f;
  const float change =
      std::max({std::abs(scale.x() - 1.0f), std::abs(scale.y() - 1.0f),
                std::abs(scale.z() - 1.0f)});
  return 1.0f + change * mostOf(*this);
}

PH_REGISTRATION {
  PhEnum<PhCopyEffectorKind>("CopyEffectorKind")
      .module("Render")
      .value("Move", PhCopyEffectorKind::Move)
      .value("Random", PhCopyEffectorKind::Random)
      .value("Noise", PhCopyEffectorKind::Noise)
      .value("Wave", PhCopyEffectorKind::Wave)
      .value("Aim", PhCopyEffectorKind::Aim)
      .value("Hide", PhCopyEffectorKind::Hide)
      .value("Sound", PhCopyEffectorKind::Sound)
      .value("Picture", PhCopyEffectorKind::Picture);
  PhEnum<PhCopyEffectorAlong>("CopyEffectorAlong")
      .module("Render")
      .value("Number", PhCopyEffectorAlong::Number)
      .value("Distance", PhCopyEffectorAlong::Distance)
      .value("Direction", PhCopyEffectorAlong::Direction);
  PhEnum<PhCopyEffectorArea>("CopyEffectorArea")
      .module("Render")
      .value("Everywhere", PhCopyEffectorArea::Everywhere)
      .value("Sphere", PhCopyEffectorArea::Sphere)
      .value("Box", PhCopyEffectorArea::Box);
}
