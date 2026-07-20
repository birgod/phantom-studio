#pragma once

#include "PhApi.hpp"
#include "PhTransform.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhMesh3d;
class PhPhysicsSettingsResource;

enum class PhPhysicsBodyMotion {
  Static,
  Kinematic,
  Dynamic,
};

enum class PhCollisionShapeType {
  Box,
  Sphere,
  Capsule,
  Cylinder,
  Ellipsoid,
  Plane,
  ConvexHull,
  TriangleMesh,
  HeightField,
};

enum class PhPhysicsJointType {
  Fixed,
  Hinge,
  Slider,
  Ball,
  Generic6Dof,
};

// What a backend can actually do. Declared as flags rather than named fields so
// a new one costs a provider a single line and does not touch this header's
// layout. Only add a feature the scene schema can already express.
enum class PhPhysicsFeature : uint32_t {
  RigidBodies = 1u << 0,
  Joints = 1u << 1,
  Articulations = 1u << 2,
  Triggers = 1u << 3,
  Raycasts = 1u << 4,
  ContinuousCollision = 1u << 5,
  Deterministic = 1u << 6,
  Actuators = 1u << 7,
  Tendons = 1u << 8,
  FluidDrag = 1u << 9,
};

struct PH_API PhPhysicsCapabilities {
  uint32_t features = 0;

  bool supports(PhPhysicsFeature feature) const {
    return (features & static_cast<uint32_t>(feature)) != 0;
  }
  PhPhysicsCapabilities &add(PhPhysicsFeature feature) {
    features |= static_cast<uint32_t>(feature);
    return *this;
  }
};

// Human-readable name, for diagnostics and tool descriptions.
PH_API const char *phPhysicsFeatureName(PhPhysicsFeature feature);
// Inverse, for reflection metadata that names a feature ("Joints"). Returns
// false when the name is not one of them.
PH_API bool phPhysicsFeatureFromName(const std::string &name,
                                     PhPhysicsFeature &out);

struct PH_API PhPhysicsWorldDesc {
  std::string sceneId;
  PhVector3f gravity{0.0f, -9.80665f, 0.0f};
  int substeps = 1;
  bool deterministic = true;
  // Ambient fluid (0 density = none). Drives buoyancy + drag on bodies that opt
  // in via PhPhysicsBodyDesc::fluidInteraction (e.g. balloons in air).
  float fluidDensity = 0.0f;
  float fluidViscosity = 0.0f;
  // Backend-specific tuning, opaque to the engine. A provider downcasts this to
  // its own settings type and ignores it when it is not one of its own.
  std::shared_ptr<PhPhysicsSettingsResource> settings;
};

struct PH_API PhPhysicsMaterialDesc {
  std::string materialId;
  // Sliding friction, plus the two rotational components a contact resists.
  // Defaults match MuJoCo's, which are conservative enough that a backend
  // ignoring them behaves as before.
  float friction = 0.6f;
  float torsionalFriction = 0.005f;
  float rollingFriction = 0.0001f;
  // Backend-specific contact tuning (solver reference/impedance and the like),
  // opaque to the engine exactly as PhPhysicsWorldDesc::settings is. Contact
  // response models differ too much between engines to have a shared form.
  std::shared_ptr<PhPhysicsSettingsResource> settings;
  float restitution = 0.0f;
  float density = 1.0f;
};

struct PH_API PhCollisionShapeDesc {
  std::string shapeId;
  PhCollisionShapeType type = PhCollisionShapeType::Box;
  PhVector3f halfExtents{0.5f, 0.5f, 0.5f};
  float radius = 0.5f;
  float height = 1.0f;
  std::string meshId;
  // Geometry for ConvexHull / TriangleMesh, carried by value because a backend
  // has no way to resolve meshId on its own. Without it those shapes can only
  // be approximated by a box.
  std::shared_ptr<const PhMesh3d> mesh;
};

struct PH_API PhPhysicsColliderDesc {
  std::string colliderId;
  std::string nodeId;
  std::string shapeId;
  std::string materialId;
  PhTransformf localTransform;
  bool trigger = false;
  uint32_t layer = 1;
  uint32_t mask = 0xffffffffu;
};

struct PH_API PhPhysicsBodyDesc {
  std::string bodyId;
  std::string nodeId;
  PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Static;
  PhTransformf localTransform;
  PhTransformf worldTransform;
  PhVector3f linearVelocity{0.0f, 0.0f, 0.0f};
  PhVector3f angularVelocity{0.0f, 0.0f, 0.0f};
  float mass = 1.0f;
  float gravityScale = 1.0f;
  float linearDamping = 0.0f;
  float angularDamping = 0.0f;
  uint32_t lockFlags = 0;
  // Opt in to ambient-fluid buoyancy + drag using the body's geoms as the
  // displaced volume. The medium is described by the world fluid fields, which
  // buildPhysicsSnapshot aggregates from these per-body values.
  bool fluidInteraction = false;
  float fluidDensity = 0.0f;
  float fluidViscosity = 0.0f;
};

struct PH_API PhPhysicsJointDesc {
  std::string jointId;
  std::string bodyId;
  std::string connectedBodyId;
  PhPhysicsJointType type = PhPhysicsJointType::Fixed;
  PhVector3f anchor{0.0f, 0.0f, 0.0f};
  PhVector3f axis{0.0f, 1.0f, 0.0f};
  float lowerLimit = 0.0f;
  float upperLimit = 0.0f;
  bool motorEnabled = false;
  float motorTarget = 0.0f;
  float motorStrength = 0.0f;
};

enum class PhPhysicsActuatorType {
  Motor,    // control is force/torque
  Position, // control is a target position (servo)
  Velocity, // control is a target velocity
};

struct PH_API PhPhysicsActuatorDesc {
  std::string actuatorId;
  std::string jointId; // target joint
  PhPhysicsActuatorType type = PhPhysicsActuatorType::Motor;
  float gear = 1.0f;
  float ctrlMin = 0.0f;
  float ctrlMax = 0.0f; // ctrlMin == ctrlMax => unlimited
  float control = 0.0f; // current command value
};

// A 2-point spatial tendon (a string/cable) constraining the distance between
// two attachment points on two bodies to [minLength, maxLength].
// One end or waypoint of a tendon: a point fixed to a body.
struct PH_API PhPhysicsTendonAttachment {
  std::string bodyId;
  PhVector3f localAnchor{0.0f, 0.0f, 0.0f};
};

// A spatial tendon (string/cable) constraining the total path length through
// its attachments to [minLength, maxLength]. Two attachments is a straight
// cord; more route it through waypoints, which is how a cable-driven mechanism
// is described.
struct PH_API PhPhysicsTendonDesc {
  std::string tendonId;
  std::vector<PhPhysicsTendonAttachment> attachments;
  float minLength = 0.0f;
  float maxLength = 0.0f; // minLength == maxLength => unconstrained
};

struct PH_API PhPhysicsSceneSnapshot {
  PhPhysicsWorldDesc world;
  std::vector<PhPhysicsMaterialDesc> materials;
  std::vector<PhCollisionShapeDesc> shapes;
  std::vector<PhPhysicsColliderDesc> colliders;
  std::vector<PhPhysicsBodyDesc> bodies;
  std::vector<PhPhysicsJointDesc> joints;
  std::vector<PhPhysicsActuatorDesc> actuators;
  std::vector<PhPhysicsTendonDesc> tendons;
};

struct PH_API PhPhysicsBodyWriteBack {
  std::string bodyId;
  std::string nodeId;
  PhTransformf localTransform;
  PhTransformf worldTransform;
  PhVector3f linearVelocity{0.0f, 0.0f, 0.0f};
  PhVector3f angularVelocity{0.0f, 0.0f, 0.0f};
  bool hasTransform = false;
  bool transformIsWorld = false;
  bool hasVelocity = false;
};

struct PH_API PhPhysicsWriteBack {
  std::vector<PhPhysicsBodyWriteBack> bodies;
};

struct PH_API PhPhysicsRaycastQuery {
  PhVector3f origin{0.0f, 0.0f, 0.0f};
  PhVector3f direction{0.0f, 0.0f, 1.0f};
  float distance = 1000.0f;
  uint32_t mask = 0xffffffffu;
};

struct PH_API PhPhysicsRaycastHit {
  std::string bodyId;
  std::string colliderId;
  std::string nodeId;
  PhVector3f position{0.0f, 0.0f, 0.0f};
  PhVector3f normal{0.0f, 1.0f, 0.0f};
  float distance = 0.0f;
};

struct PH_API PhPhysicsRaycastResult {
  bool hit = false;
  PhPhysicsRaycastHit closest;
};

struct PH_API PhPhysicsContactEvent {
  std::string bodyA;
  std::string bodyB;
  std::string colliderA;
  std::string colliderB;
  PhVector3f point{0.0f, 0.0f, 0.0f};
  PhVector3f normal{0.0f, 1.0f, 0.0f};
  float impulse = 0.0f;
};
