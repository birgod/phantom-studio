#include "PhVrmSpringPhysics.hpp"

#include <math/PhTransform.hpp>
#include <physics/PhPhysicsProvider.hpp>
#include <physics/PhPhysicsWorld.hpp>

#include <algorithm>
#include <string>
#include <unordered_map>

namespace {

using Vec = Eigen::Vector3d;

// How hard a joint is pulled, per unit of VRM's stiffness or gravity: a
// stiffness of 1 swings a bone back at about 1 Hz. One scale for both keeps
// the angle a bone hangs at under gravity what VRM gives (gravity over
// stiffness).
constexpr double kPull = 30.0;
// Drag 1 slows a tail by this much a second.
constexpr double kDrag = 10.0;
// A tail is a ball at least this wide, so a joint without a hit radius still
// touches the colliders.
constexpr float kSmallestRadius = 0.005f;
// The layers: tails meet colliders, and nothing else.
constexpr uint32_t kColliderLayer = 1;
constexpr uint32_t kTailLayer = 2;

PhVector3f toPh(const Vec &v) {
  return PhVector3f(static_cast<float>(v.x()), static_cast<float>(v.y()),
                    static_cast<float>(v.z()));
}

std::string tailId(size_t chain, size_t joint) {
  return "t" + std::to_string(chain) + "_" + std::to_string(joint);
}

// Where a collider body stands: its shape's middle, a capsule along its
// length (the backends' capsules lie along y).
PhTransformf colliderPlace(const PhVrmSpringShape &shape) {
  PhTransformf place;
  if (!shape.capsule) {
    place.setPosition(toPh(shape.a));
    return place;
  }
  place.setPosition(toPh((shape.a + shape.b) * 0.5));
  const Vec along = shape.b - shape.a;
  if (along.norm() > 1e-9)
    place.setRotation(PhQuaternionf(
        Eigen::Quaterniond::FromTwoVectors(Vec::UnitY(), along).cast<float>()));
  return place;
}

} // namespace

struct PhVrmSpringPhysics::Impl {
  std::unique_ptr<PhPhysicsWorld> world;
  PhPhysicsSceneSnapshot snapshot;
  std::vector<std::vector<Vec>> tails;
  std::vector<size_t> anchorBody;   // by chain
  std::vector<size_t> colliderBody; // by collider
  // By chain, by joint: its Wrench actuator.
  std::vector<std::vector<size_t>> actuator;
};

PhVrmSpringPhysics::PhVrmSpringPhysics() : _impl(std::make_unique<Impl>()) {}
PhVrmSpringPhysics::~PhVrmSpringPhysics() = default;

std::unique_ptr<PhVrmSpringPhysics>
PhVrmSpringPhysics::create(const std::string &backend,
                           const std::vector<Chain> &chains,
                           std::span<const PhVrmSpringShape> colliders) {
  std::unique_ptr<PhVrmSpringPhysics> physics(new PhVrmSpringPhysics());
  Impl &impl = *physics->_impl;
  PhPhysicsSceneSnapshot &s = impl.snapshot;
  // No gravity of the world's: each joint's own is a force.
  s.world.sceneId = "vrm-springs";
  s.world.gravity = PhVector3f::Zero();
  std::string made;
  impl.world = phCreatePhysicsWorld(backend, s.world, &made);
  if (!impl.world || made != backend)
    return nullptr;

  PhPhysicsMaterialDesc material;
  material.materialId = "hair";
  material.friction = 0.0f;
  s.materials.push_back(material);

  for (size_t c = 0; c < colliders.size(); ++c) {
    const PhVrmSpringShape &shape = colliders[c];
    const std::string id = "k" + std::to_string(c);
    PhCollisionShapeDesc desc;
    desc.shapeId = id;
    desc.type = shape.capsule ? PhCollisionShapeType::Capsule
                              : PhCollisionShapeType::Sphere;
    desc.radius = static_cast<float>(shape.radius);
    desc.height =
        static_cast<float>((shape.b - shape.a).norm() + 2.0 * shape.radius);
    s.shapes.push_back(desc);
    PhPhysicsColliderDesc collider;
    collider.colliderId = id;
    collider.nodeId = id;
    collider.bodyId = id;
    collider.shapeId = id;
    collider.materialId = "hair";
    collider.layer = kColliderLayer;
    collider.mask = kTailLayer;
    s.colliders.push_back(collider);
    PhPhysicsBodyDesc body;
    body.bodyId = id;
    body.nodeId = id;
    body.motion = PhPhysicsBodyMotion::Kinematic;
    body.worldTransform = colliderPlace(shape);
    impl.colliderBody.push_back(s.bodies.size());
    s.bodies.push_back(body);
  }

  const uint32_t locked = phPhysicsLockBit(PhPhysicsLockFlag::RotationX) |
                          phPhysicsLockBit(PhPhysicsLockFlag::RotationY) |
                          phPhysicsLockBit(PhPhysicsLockFlag::RotationZ);
  impl.tails.resize(chains.size());
  impl.actuator.resize(chains.size());
  for (size_t c = 0; c < chains.size(); ++c) {
    const Chain &chain = chains[c];
    // What holds the chain: moved where the avatar has its root.
    PhPhysicsBodyDesc anchor;
    anchor.bodyId = "a" + std::to_string(c);
    anchor.nodeId = anchor.bodyId;
    anchor.motion = PhPhysicsBodyMotion::Kinematic;
    anchor.worldTransform.setPosition(toPh(chain.root));
    impl.anchorBody.push_back(s.bodies.size());
    s.bodies.push_back(anchor);

    std::string parent = anchor.bodyId;
    Vec head = chain.root;
    for (size_t j = 0; j < chain.rest.size(); ++j) {
      const PhVrmSpringJoint &joint = chain.joints[j];
      const Vec tail = head + chain.rest[j];
      impl.tails[c].push_back(tail);
      const std::string id = tailId(c, j);

      PhCollisionShapeDesc ball;
      ball.shapeId = id;
      ball.type = PhCollisionShapeType::Sphere;
      ball.radius = std::max(joint.hitRadius, kSmallestRadius);
      s.shapes.push_back(ball);
      PhPhysicsColliderDesc collider;
      collider.colliderId = id;
      collider.nodeId = id;
      collider.bodyId = id;
      collider.shapeId = id;
      collider.materialId = "hair";
      collider.layer = kTailLayer;
      collider.mask = kColliderLayer;
      s.colliders.push_back(collider);

      PhPhysicsBodyDesc body;
      body.bodyId = id;
      body.nodeId = id;
      body.motion = PhPhysicsBodyMotion::Dynamic;
      body.worldTransform.setPosition(toPh(tail));
      body.mass = 1.0f;
      body.gravityScale = 0.0f;
      body.linearDamping =
          static_cast<float>(std::clamp<double>(joint.dragForce, 0, 1) * kDrag);
      body.lockFlags = locked;
      body.sleepEnabled = false;
      s.bodies.push_back(body);

      // At its bone's length from the one before: a cord between the two
      // (a ball joint would hold a point fixed in the tail, which cannot
      // turn, and so hold the tail still).
      PhPhysicsTendonDesc bone;
      bone.tendonId = "b" + id;
      PhPhysicsTendonAttachment from;
      from.bodyId = parent;
      PhPhysicsTendonAttachment to;
      to.bodyId = id;
      bone.attachments = {from, to};
      const float length = static_cast<float>(chain.rest[j].norm());
      bone.minLength = length * 0.999f;
      bone.maxLength = length;
      s.tendons.push_back(bone);

      PhPhysicsActuatorDesc pull;
      pull.actuatorId = "f" + id;
      pull.target = PhPhysicsActuatorTarget::Wrench;
      pull.targetId = id;
      pull.type = PhPhysicsActuatorType::Motor;
      pull.control = 1.0f;
      impl.actuator[c].push_back(s.actuators.size());
      s.actuators.push_back(pull);

      parent = id;
      head = tail;
    }
  }
  impl.world->rebuild(s);
  return physics;
}

void PhVrmSpringPhysics::step(double dt, const std::vector<Chain> &chains,
                              std::span<const PhVrmSpringShape> colliders) {
  Impl &impl = *_impl;
  PhPhysicsSceneSnapshot &s = impl.snapshot;
  for (size_t c = 0; c < colliders.size() && c < impl.colliderBody.size(); ++c)
    s.bodies[impl.colliderBody[c]].worldTransform = colliderPlace(colliders[c]);

  for (size_t c = 0; c < chains.size() && c < impl.tails.size(); ++c) {
    const Chain &chain = chains[c];
    auto &tails = impl.tails[c];
    s.bodies[impl.anchorBody[c]].worldTransform.setPosition(toPh(chain.root));
    // Each tail pulled towards where it rests from the bone above it as that
    // bone has swung: VRM's stiffness bends a joint back, it does not drag
    // the chain to where the avatar's pose has it.
    Vec head = chain.root;
    Eigen::Quaterniond swung = Eigen::Quaterniond::Identity();
    for (size_t j = 0; j < tails.size() && j < chain.rest.size(); ++j) {
      if (j > 0 && chain.rest[j - 1].norm() > 1e-9 &&
          (tails[j - 1] - head).norm() > 1e-9)
        swung = Eigen::Quaterniond::FromTwoVectors(chain.rest[j - 1],
                                                   tails[j - 1] - head);
      if (j > 0)
        head = tails[j - 1];
      const PhVrmSpringJoint &joint = chain.joints[j];
      const double length = std::max(chain.rest[j].norm(), 1e-6);
      const Vec rest = head + swung * chain.rest[j];
      const Vec pull = kPull * (joint.stiffness * (rest - tails[j]) / length +
                                joint.gravityPower *
                                    joint.gravityDir.toEigen().cast<double>());
      // The tails do not turn (locked), so their frame is the world's.
      s.actuators[impl.actuator[c][j]].forceGear = toPh(pull);
    }
  }
  impl.world->syncFromScene(s);
  impl.world->step(dt);

  PhPhysicsWriteBack back;
  impl.world->writeBack(back);
  std::unordered_map<std::string, Vec> at;
  for (const auto &body : back.bodies)
    at.emplace(body.bodyId,
               body.worldTransform.position().toEigen().cast<double>());
  for (size_t c = 0; c < impl.tails.size(); ++c)
    for (size_t j = 0; j < impl.tails[c].size(); ++j)
      if (const auto it = at.find(tailId(c, j)); it != at.end())
        impl.tails[c][j] = it->second;
}

const std::vector<std::vector<Eigen::Vector3d>> &
PhVrmSpringPhysics::tails() const {
  return _impl->tails;
}
