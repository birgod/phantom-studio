#include "render/PhParticleEntries.hpp"

namespace {

void putRows(float (&to)[12], const Eigen::Matrix4f &m) {
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 4; ++column)
      to[row * 4 + column] = m(row, column);
}

} // namespace

void phHoldFields(PhFieldBuffer &fields,
                  std::span<const PhParticleSystem::Collider> colliders,
                  std::span<const PhParticleSystem::Force> forces,
                  std::vector<std::shared_ptr<const PhDistanceField>> more) {
  using Shape = PhParticleSystem::Collider::Shape;
  std::vector<PhFieldBuffer::Field> needed(more.begin(), more.end());
  for (const auto &collider : colliders)
    if (collider.shape == Shape::Field)
      needed.push_back(collider.field);
    else if (collider.shape == Shape::Heights)
      needed.push_back(collider.heights);
  for (const auto &force : forces)
    if (force.force.kind == PhParticleForceKind::Surface)
      needed.push_back(force.field);
  std::vector<PhVolumeFlow> flows;
  for (const auto &force : forces)
    if (force.force.kind == PhParticleForceKind::Field)
      flows.push_back(force.flow);
  fields.hold(std::move(needed), flows);
}

std::optional<PhColliderEntry>
phEntryOf(const PhParticleSystem::Collider &collider,
          const Eigen::Matrix4f &before, const PhFieldBuffer &fields) {
  using Shape = PhParticleSystem::Collider::Shape;
  const bool isField = collider.shape == Shape::Field;
  const bool isGround = collider.shape == Shape::Heights;
  if ((isField && !collider.field) || (isGround && !collider.heights))
    return std::nullopt;
  const Eigen::Matrix4f after = collider.matrix.toEigen();
  PhColliderEntry entry;
  putRows(entry.toShapeBefore, before.inverse());
  putRows(entry.toShapeAfter, after.inverse());
  putRows(entry.backBefore, before);
  putRows(entry.backAfter, after);
  for (int i = 0; i < 3; ++i)
    entry.size[i] = std::max(collider.size[i], 1e-4f);
  if (isField)
    entry.size[0] = fields.at(collider.field.get());
  if (isGround)
    entry.size[0] = fields.at(collider.heights.get());
  entry.shape = static_cast<float>(collider.shape);
  return entry;
}

std::optional<PhForceEntry> phEntryOf(const PhParticleSystem::Force &force,
                                      const Eigen::Matrix4f &before,
                                      const PhFieldBuffer &fields) {
  const bool isSurface = force.force.kind == PhParticleForceKind::Surface;
  const bool isField = force.force.kind == PhParticleForceKind::Field;
  if ((isSurface && !force.field) || (isField && !force.flow.texture))
    return std::nullopt;
  const Eigen::Matrix4f after = force.matrix.toEigen();
  Eigen::Matrix4f toBefore = before.inverse(), toAfter = after.inverse();
  if (!before.allFinite() || !after.allFinite() || !toBefore.allFinite() ||
      !toAfter.allFinite())
    return std::nullopt;
  if (force.flat) {
    toBefore.row(2).setZero();
    toAfter.row(2).setZero();
  }
  const PhParticleForce &f = force.force;
  PhForceEntry entry{};
  putRows(entry.toForceBefore, toBefore);
  putRows(entry.toForceAfter, toAfter);
  putRows(entry.backBefore, before);
  putRows(entry.backAfter, after);
  for (int i = 0; i < 3; ++i) {
    entry.halfSize[i] = std::max(force.halfSize[i], 1e-4f);
    entry.axis[i] = force.axis[i];
  }
  entry.kind = static_cast<float>(f.kind);
  entry.area = f.areaCode();
  entry.strength = f.strength;
  entry.grip = std::max(f.grip, 0.0f);
  entry.falloff = std::clamp(f.falloff, 0.0f, 1.0f);
  entry.outside = f.howCode();
  entry.curve = f.curve();
  entry.swirlSize = std::max(f.turbulenceSize, 1e-3f);
  entry.swirlSpeed = f.turbulenceSpeed;
  if (isField) {
    entry.area = static_cast<float>(PhFalloffArea::Box);
    entry.strength = f.follow;
    entry.field = fields.at(force.flow);
  }
  if (isSurface) {
    // By how far it is from there, as if that were a ball's middle.
    entry.halfSize[0] = std::max(f.reach, 1e-4f);
    entry.halfSize[1] = std::max(force.metre, 1e-6f);
    entry.area = static_cast<float>(f.reach > 0.0f ? PhFalloffArea::Sphere
                                                   : PhFalloffArea::Everywhere);
    entry.field = fields.at(force.field.get());
  }
  return entry;
}
