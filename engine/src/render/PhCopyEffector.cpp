#include "render/PhCopyEffector.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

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
         pictureSize.toEigen().allFinite() && moveStep.toEigen().allFinite() &&
         turnStep.toEigen().allFinite() && std::isfinite(sizeStep) &&
         std::isfinite(springStrength) && std::isfinite(springDamping);
}

float PhCopyEffector::farthest() const {
  if (kind == PhCopyEffectorKind::Quantise) // to the nearest
    return moveStep.toEigen().cwiseMax(0.0f).norm() * 0.5f;
  return drives() ? offset.norm() * mostOf(*this) : 0.0f;
}

float PhCopyEffector::largest() const {
  if (kind == PhCopyEffectorKind::Quantise && sizeStep > 0.0f)
    return 2.0f; // half a step becomes a whole one
  if (!drives())
    return 1.0f;
  const float change =
      std::max({std::abs(scale.x() - 1.0f), std::abs(scale.y() - 1.0f),
                std::abs(scale.z() - 1.0f)});
  return 1.0f + change * mostOf(*this);
}

double PhCopyEffector::settles() const {
  if (kind != PhCopyEffectorKind::Spring || !(springStrength > 0.0f))
    return 0.0;
  // To a ten-thousandth of the way.
  const double damping = std::clamp(springDamping, 0.0f, 1.0f);
  return damping > 0.0 ? 12.0 / (damping * std::sqrt(double(springStrength)))
                       : std::numeric_limits<double>::infinity();
}

float PhCopyEffector::overshoot() const {
  // Pulled to and fro just as it swings, it goes this far.
  return 1.0f / (2.0f * std::clamp(springDamping, 0.05f, 0.5f));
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
      .value("Picture", PhCopyEffectorKind::Picture)
      .value("Quantise", PhCopyEffectorKind::Quantise)
      .value("Spring", PhCopyEffectorKind::Spring)
      .value("Smooth", PhCopyEffectorKind::Smooth);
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
