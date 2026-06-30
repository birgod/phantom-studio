#pragma once

#include "PhApi.hpp"
#include "PhTransform.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <string>
#include <vector>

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

struct PH_API PhPhysicsCapabilities {
  bool rigidBodies = false;
  bool joints = false;
  bool articulations = false;
  bool triggers = false;
  bool raycasts = false;
  bool continuousCollision = false;
  bool deterministic = false;
};

struct PH_API PhPhysicsWorldDesc {
  std::string sceneId;
  PhVector3f gravity{0.0f, -9.80665f, 0.0f};
  int substeps = 1;
  bool deterministic = true;
};

struct PH_API PhPhysicsMaterialDesc {
  std::string materialId;
  float friction = 0.6f;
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

struct PH_API PhPhysicsSceneSnapshot {
  PhPhysicsWorldDesc world;
  std::vector<PhPhysicsMaterialDesc> materials;
  std::vector<PhCollisionShapeDesc> shapes;
  std::vector<PhPhysicsColliderDesc> colliders;
  std::vector<PhPhysicsBodyDesc> bodies;
  std::vector<PhPhysicsJointDesc> joints;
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
