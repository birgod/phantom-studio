#pragma once

#include "core/PhProvider.hpp"
#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// 2D rigid bodies, as a 2D scene describes them to a backend and reads them
// back. The same shape as 3D physics (collect -> describe -> apply), its own
// types: a 2D world has an angle, not a rotation, and its joints are not 3D
// joints flattened.
//
// Everything is in the world's frame: x right, y up, world units, angles in
// radians counter-clockwise -- the scene's frame, so a backend in metres and
// y up takes it as it is.

enum class PhBody2dMotion : uint8_t { Static, Kinematic, Dynamic };

enum class PhShape2dType : uint8_t { Circle, Box, Capsule, Polygon };

struct PH_API PhPhysics2dShape {
  // The collider's id: what contacts and ray hits name.
  std::string id;
  // Circle: `center`, `radius`. Capsule: the segment `point0`..`point1`, and
  // `radius`. Box and Polygon: `points` (convex, counter-clockwise), rounded by
  // `radius`. All in the body's frame.
  PhShape2dType type = PhShape2dType::Circle;
  PhVector2f center{0.0f, 0.0f};
  PhVector2f point0{0.0f, 0.0f};
  PhVector2f point1{0.0f, 0.0f};
  float radius = 0.0f;
  std::vector<PhVector2f> points;

  float density = 1.0f;
  float friction = 0.6f;
  float restitution = 0.0f;
  // Feels what overlaps it and pushes nothing.
  bool sensor = false;
  // What it is (category bits) and what it touches (mask bits).
  uint32_t layer = 1;
  uint32_t mask = 0xffffffffu;
};

struct PH_API PhPhysics2dBody {
  // The node's id: what the state comes back by.
  std::string id;
  PhBody2dMotion motion = PhBody2dMotion::Dynamic;
  PhVector2f position{0.0f, 0.0f};
  float angle = 0.0f;
  PhVector2f linearVelocity{0.0f, 0.0f};
  float angularVelocity = 0.0f;
  float linearDamping = 0.0f;
  float angularDamping = 0.0f;
  float gravityScale = 1.0f;
  // Above zero, the mass whatever the shapes' densities say.
  float mass = 0.0f;
  bool fixedRotation = false;
  // Continuous collision against other moving bodies too (a fast projectile).
  bool bullet = false;
  bool sleepEnabled = true;
  std::vector<PhPhysics2dShape> shapes;
};

enum class PhJoint2dType : uint8_t {
  Revolute,
  Prismatic,
  Distance,
  Weld,
  Wheel
};

// A frame on a body: a point, and an axis (its x) at `angle`.
struct PH_API PhPhysics2dFrame {
  PhVector2f position{0.0f, 0.0f};
  float angle = 0.0f;
};

struct PH_API PhPhysics2dJoint {
  std::string id;
  PhJoint2dType type = PhJoint2dType::Revolute;
  // Bodies by id; an empty `bodyB` is the world, which does not move.
  std::string bodyA;
  std::string bodyB;
  // The joint's frame on each body, in that body's frame (on the world, in
  // the world's). They coincide in the world when the joint is at rest.
  PhPhysics2dFrame frameA;
  PhPhysics2dFrame frameB;
  bool collideConnected = false;

  // Revolute: radians; Prismatic, Wheel: along frameA's axis; Distance: the
  // length between the anchors.
  bool enableLimit = false;
  float lower = 0.0f;
  float upper = 0.0f;
  bool enableMotor = false;
  // Radians or units per second.
  float motorSpeed = 0.0f;
  // Torque (revolute, wheel) or force (prismatic, distance).
  float maxMotorForce = 0.0f;
  // Revolute, Prismatic, Wheel, Distance: a spring toward rest; Weld: its
  // stiffness (zero is rigid).
  bool enableSpring = false;
  float hertz = 0.0f;
  float dampingRatio = 0.0f;
  // Distance: the rest length.
  float length = 1.0f;
};

struct PH_API PhPhysics2dSnapshot {
  std::vector<PhPhysics2dBody> bodies;
  std::vector<PhPhysics2dJoint> joints;
};

struct PH_API PhPhysics2dWorldDesc {
  PhVector2f gravity{0.0f, -9.81f};
  int subSteps = 4;
};

struct PH_API PhPhysics2dBodyState {
  std::string id;
  PhVector2f position{0.0f, 0.0f};
  float angle = 0.0f;
  // Where its mass is, in the world. The linear velocity is of there.
  PhVector2f centerOfMass{0.0f, 0.0f};
  PhVector2f linearVelocity{0.0f, 0.0f};
  float angularVelocity = 0.0f;
  bool awake = true;
};

enum class PhContact2dPhase : uint8_t { Begin, End };

// Two shapes that began or stopped touching; a sensor's is what entered or
// left it (`sensor` is then shapeA's).
struct PH_API PhPhysics2dContact {
  PhContact2dPhase phase = PhContact2dPhase::Begin;
  bool sensor = false;
  std::string bodyA, shapeA;
  std::string bodyB, shapeB;
  // On Begin: where, and the normal from A to B.
  PhVector2f point{0.0f, 0.0f};
  PhVector2f normal{0.0f, 0.0f};
  // On Begin: how fast they met, along the normal.
  float speed = 0.0f;
};

struct PH_API PhPhysics2dRayHit {
  bool hit = false;
  std::string body;
  std::string shape;
  PhVector2f point{0.0f, 0.0f};
  PhVector2f normal{0.0f, 0.0f};
  // Along the ray, 0..1 of its length.
  float fraction = 0.0f;
};

// What a body is told between steps.
struct PH_API PhPhysics2dPush {
  enum class Kind : uint8_t {
    Force,           // `value` at `point`, over the next step
    Impulse,         // `value` at `point`, at once
    Torque,          // `scalar`
    AngularImpulse,  // `scalar`
    LinearVelocity,  // `value`
    AngularVelocity, // `scalar`
    Teleport,        // `value` (position) and `scalar` (angle)
  };
  std::string body;
  Kind kind = Kind::Force;
  PhVector2f value{0.0f, 0.0f};
  PhVector2f point{0.0f, 0.0f};
  bool atPoint = false;
  float scalar = 0.0f;
};

/**
 * @brief One 2D world of a backend
 *
 * Built from a snapshot, stepped, read back. Not shared between threads: the
 * scene that made it is the only one that calls it.
 */
class PH_API PhPhysics2dWorld {
public:
  virtual ~PhPhysics2dWorld() = default;

  // Everything anew: bodies, shapes and joints as the snapshot says.
  virtual void rebuild(const PhPhysics2dSnapshot &snapshot) = 0;
  // A kinematic body moved by the scene: where it should be at the end of the
  // next step (the backend moves it there by velocity, so what it pushes is
  // pushed).
  virtual void moveKinematic(const std::string &body, const PhVector2f &target,
                             float targetAngle, double dt) = 0;
  virtual void push(const PhPhysics2dPush &push) = 0;
  // What pulls a dynamic body over the next step, of `dt`: as a 3D one, but
  // across x and y and round z alone.
  virtual void pull(const std::string &body, const PhPhysicsPull &pull,
                    double dt) = 0;
  virtual void step(double dt) = 0;
  // Every moving body's state after the step.
  virtual void writeBack(std::vector<PhPhysics2dBodyState> &out) = 0;
  // Begins and ends since the last drain, in order.
  virtual std::vector<PhPhysics2dContact> drainContacts() = 0;
  // The nearest shape along origin -> origin + translation, of those whose
  // layer `mask` takes.
  virtual PhPhysics2dRayHit raycast(const PhVector2f &origin,
                                    const PhVector2f &translation,
                                    uint32_t mask) = 0;
};

class PH_API PhPhysics2dProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "physics2d";
  virtual ~PhPhysics2dProvider() = default;
  virtual std::unique_ptr<PhPhysics2dWorld>
  createWorld(const PhPhysics2dWorldDesc &desc) = 0;
};
