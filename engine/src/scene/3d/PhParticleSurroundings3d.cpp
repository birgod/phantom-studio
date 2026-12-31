#include "scene/3d/PhParticleSurroundings3d.hpp"

#include "physics/PhCollisionShapeSize.hpp"
#include "render/PhDistanceField.hpp"
#include "render/PhHeightField.hpp"
#include "resource/3d/PhCollisionShapeResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhParticleForceComponent3d.hpp"
#include "scene/3d/components/PhSolidComponent3d.hpp"
#include "scene/3d/components/physics/PhColliderComponent3d.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <span>
#include <string>
#include <utility>

#include <Eigen/Dense>

namespace {

// The shapes under `node` that particles can meet, in the world, with how far
// from `origin` each begins.
void collectColliders(
    const PhNode3d &node, uint32_t mask, const PhVector3f &origin,
    std::vector<std::pair<float, PhParticleSystem::Collider>> &found) {
  using Shape = PhParticleSystem::Collider::Shape;
  if (!node.isActiveInHierarchy())
    return;
  for (const auto *component : node.getComponents<PhColliderComponent3d>()) {
    const auto resource = component->shape();
    const auto *given = resource.get();
    if (!given || !component->isEnabled() || component->isTrigger() ||
        component->hasFlag(PhComponentFlag::EditorOnly) ||
        !(component->layer() & mask))
      continue;
    PhTransformf placed = component->place();
    const PhVector3f size = placed.scale();
    PhCollisionShapeDesc measured;
    measured.type = given->shapeType();
    measured.halfExtents = given->halfExtents();
    measured.radius = given->radius();
    measured.height = given->height();
    phPhysicsResize(measured, size);
    PhParticleSystem::Collider collider;
    const float radius = measured.radius;
    switch (measured.type) {
    case PhCollisionShapeType::Plane:
      collider.shape = Shape::Plane;
      break;
    case PhCollisionShapeType::Box:
      collider.shape = Shape::Box;
      collider.size = measured.halfExtents;
      break;
    case PhCollisionShapeType::Sphere:
      collider.shape = Shape::Capsule;
      collider.size = {radius, 0.0f, 0.0f};
      break;
    case PhCollisionShapeType::Capsule:
      collider.shape = Shape::Capsule;
      collider.size = {radius, std::max(measured.height * 0.5f - radius, 0.0f),
                       0.0f};
      break;
    case PhCollisionShapeType::Cylinder:
      collider.shape = Shape::Cylinder;
      collider.size = {radius, measured.height * 0.5f, 0.0f};
      break;
    case PhCollisionShapeType::Ellipsoid:
      collider.shape = Shape::Ellipsoid;
      collider.size = measured.halfExtents;
      break;
    case PhCollisionShapeType::ConvexHull:
    case PhCollisionShapeType::TriangleMesh:
      collider.shape = Shape::Field;
      collider.field = component->distanceField(size);
      if (!collider.field)
        continue;
      collider.size = collider.field->reach();
      break;
    case PhCollisionShapeType::HeightField:
      collider.shape = Shape::Heights;
      collider.heights = component->heightField(size);
      if (!collider.heights)
        continue;
      collider.size = collider.heights->reach();
      break;
    }
    collider.id = std::hash<std::string>{}(component->id());
    // The shape is as large as that already, as in the physics.
    placed.setScale({1.0f, 1.0f, 1.0f});
    collider.matrix = placed.toMatrix();
    const float away =
        collider.shape == Shape::Plane
            ? 0.0f
            : (placed.position() - origin).norm() - collider.size.norm();
    found.emplace_back(std::max(away, 0.0f), collider);
  }
  for (const auto *component : node.getComponents<PhSolidComponent3d>()) {
    if (!component->isEnabled() ||
        component->hasFlag(PhComponentFlag::EditorOnly) ||
        !(component->collisionLayer() & mask))
      continue;
    const auto measured = component->measured();
    if (!measured.field)
      continue;
    PhParticleSystem::Collider collider;
    collider.id = std::hash<std::string>{}(component->id());
    collider.shape = Shape::Field;
    collider.field = measured.field;
    collider.size = measured.field->reach();
    collider.matrix = measured.frame;
    const PhVector3f at(measured.frame(0, 3), measured.frame(1, 3),
                        measured.frame(2, 3));
    found.emplace_back(
        std::max((at - origin).norm() - collider.size.norm(), 0.0f), collider);
  }
  for (size_t i = 0; i < node.childCount(); ++i)
    collectColliders(*node.getChild(i), mask, origin, found);
}

} // namespace

std::vector<PhParticleSystem::Collider>
phCollidersNear(const PhNode3d &node, uint32_t mask, const PhMatrix4f &space) {
  std::vector<PhParticleSystem::Collider> found;
  const PhNode3d *root = &node;
  while (root->parent())
    root = root->parent();
  const PhMatrix4f world = node.worldMatrix();
  const PhVector3f origin(world(0, 3), world(1, 3), world(2, 3));
  const Eigen::Matrix4f toSpace = space.toEigen().inverse();
  std::vector<std::pair<float, PhParticleSystem::Collider>> nearby;
  collectColliders(*root, mask, origin, nearby);
  const auto count = std::min(nearby.size(), PhParticleSystem::MaxColliders);
  std::ranges::stable_sort(nearby, {},
                           [](const auto &entry) { return entry.first; });
  for (auto &[distance, collider] : std::span(nearby).first(count)) {
    collider.matrix.toEigen() =
        Eigen::Matrix4f(toSpace * collider.matrix.toEigen());
    found.push_back(collider);
  }
  return found;
}

std::vector<PhParticleSystem::Force>
phForcesOn(const PhNode3d &node, uint32_t mask, const PhMatrix4f &space) {
  std::vector<PhParticleSystem::Force> found;
  if (!mask)
    return found;
  const Eigen::Matrix4f toSpace = space.toEigen().inverse();
  const float metre =
      std::cbrt(std::abs(toSpace.topLeftCorner<3, 3>().determinant()));
  for (auto *each : PhParticleForceRoll::of(node.scene()))
    if (const auto *force = dynamic_cast<PhParticleForceComponent3d *>(each);
        force && force->reaches(mask)) {
      auto &placed = found.emplace_back(force->placed());
      placed.matrix.toEigen() =
          Eigen::Matrix4f(toSpace * placed.matrix.toEigen());
      placed.metre = metre;
    }
  return found;
}

std::vector<PhParticleSystem::Force> phForcesOnBodies(const PhNode3d &node,
                                                      uint32_t mask) {
  std::vector<PhParticleSystem::Force> found;
  if (!mask)
    return found;
  for (auto *each : PhParticleForceRoll::of(node.scene()))
    if (const auto *force = dynamic_cast<PhParticleForceComponent3d *>(each);
        force && force->reaches(mask))
      found.push_back(force->placedForBodies());
  return found;
}
