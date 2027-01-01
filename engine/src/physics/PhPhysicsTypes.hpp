#pragma once

#include "math/PhQuaternion.hpp"
#include "math/PhTransform.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhMesh3d;
class PhPhysicsSettingsResource;
struct PhHeightField;

enum class PhPhysicsBodyMotion {
  Static,
  Kinematic,
  Dynamic,
};

enum class PhPhysicsFluidModel {
  Disabled,
  Drag,
  Aerodynamic,
};

// World-axis degrees of freedom that a dynamic body must not use. The stored
// value remains a bit mask so several axes can be frozen together.
enum class PhPhysicsLockFlag : uint32_t {
  None = 0,
  PositionX = 1u << 0,
  PositionY = 1u << 1,
  PositionZ = 1u << 2,
  RotationX = 1u << 3,
  RotationY = 1u << 4,
  RotationZ = 1u << 5,
};

constexpr uint32_t phPhysicsLockBit(PhPhysicsLockFlag flag) {
  return static_cast<uint32_t>(flag);
}

constexpr bool phPhysicsHasLock(uint32_t flags, PhPhysicsLockFlag flag) {
  return (flags & phPhysicsLockBit(flag)) != 0;
}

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
  AxisLocks = 1u << 10,
  Sleeping = 1u << 11,
  MaterialCombine = 1u << 12,
  AerodynamicLift = 1u << 13,
  Deformables = 1u << 14,
  TactileSensors = 1u << 15,
  SurfaceVelocity = 1u << 16,
  Forces = 1u << 17,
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

enum class PhPhysicsCollisionFilterMode {
  // Both objects must opt in: layerA intersects maskB and vice versa.
  Mutual,
  // Either object may opt in. This matches MuJoCo's contype/conaffinity rule.
  Either,
};

struct PH_API PhPhysicsWorldDesc {
  std::string sceneId;
  PhVector3f gravity{0.0f, -9.80665f, 0.0f};
  int substeps = 1;
  bool deterministic = true;
  PhPhysicsCollisionFilterMode collisionFilterMode =
      PhPhysicsCollisionFilterMode::Mutual;
  // Ambient fluid (0 density = none). Drives buoyancy + drag on bodies that opt
  // in through PhPhysicsBodyDesc::fluidModel (e.g. cards or balloons in air).
  float fluidDensity = 0.0f;
  float fluidViscosity = 0.0f;
  PhVector3f fluidVelocity{0.0f, 0.0f, 0.0f};
  // Backend-specific tuning, opaque to the engine. A provider downcasts this to
  // its own settings type and ignores it when it is not one of its own.
  std::shared_ptr<PhPhysicsSettingsResource> settings;

  bool operator==(const PhPhysicsWorldDesc &) const = default;
};

// Resolve an authored minimum substep count together with a backend's maximum
// stable timestep. Keeping this policy in the engine prevents providers from
// silently interpreting PhPhysicsWorldDesc::substeps differently.
PH_API int phPhysicsSubstepCount(const PhPhysicsWorldDesc &world,
                                 double fixedDt,
                                 double maximumTimestep = 0.002);

struct PH_API PhPhysicsMaterialDesc {
  std::string materialId;
  // Number of contact constraint dimensions. One keeps only the normal;
  // three enables sliding friction, four adds torsion and six adds rolling.
  int contactDimensions = 3;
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

  bool operator==(const PhPhysicsMaterialDesc &) const = default;
};

// Phantom's portable contact rule. Sliding friction and restitution are both
// combined by multiplication; a backend advertising MaterialCombine must use
// this rule instead of its native default.
PH_API float phPhysicsCombineMaterialValue(float a, float b, float maximum);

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
  // The ground of a HeightField, of a body that is not dynamic. Another one is
  // a new shape only where phPhysicsGroundKey says so; if not, a backend puts
  // the new heights in place of the old ones and the world goes on: a video
  // may be the ground.
  std::shared_ptr<const PhHeightField> heights;

  bool operator==(const PhCollisionShapeDesc &) const = default;
};

// What of a shape's ground a backend builds its world on, apart from how high
// it is at each corner.
PH_API uint64_t phPhysicsGroundKey(const PhCollisionShapeDesc &shape);

struct PH_API PhPhysicsColliderDesc {
  std::string colliderId;
  std::string nodeId;
  // The nearest rigid body at or above the collider's node. A collider may sit
  // on a child of its body (e.g. a geom node under a body), so it carries the
  // owning body explicitly and states localTransform in that body's frame.
  std::string bodyId;
  std::string shapeId;
  std::string materialId;
  PhTransformf localTransform;
  bool trigger = false;
  // Distance at which contact is generated ahead of touching. Every engine has
  // some form of it (contact offset, speculative distance), so it belongs here
  // rather than in a backend's own settings.
  float contactMargin = 0.0f;
  // Velocity of the collision surface in the collider's local frame. Linear
  // velocity is stated at the collider origin; angular velocity contributes
  // omega x radius at each contact point.
  PhVector3f surfaceLinearVelocity{0.0f, 0.0f, 0.0f};
  PhVector3f surfaceAngularVelocity{0.0f, 0.0f, 0.0f};
  uint32_t layer = 1;
  uint32_t mask = 0xffffffffu;
  // Backend-specific description, opaque to the engine exactly as
  // PhPhysicsWorldDesc::settings is.
  std::shared_ptr<PhPhysicsSettingsResource> settings;

  bool operator==(const PhPhysicsColliderDesc &) const = default;
};

// What moves a dynamic body besides gravity, in the world and however heavy it
// is, over the next step. A backend applies phPhysicsPulled() of it to the
// centre of mass, and of its turning() to how the body turns, each time it
// advances, and wakes a body that is pulled.
struct PH_API PhPhysicsPull {
  PhVector3f push{0.0f, 0.0f, 0.0f}; // an acceleration
  // Of winds: how fast they take it along, a second, all together, and the
  // velocity of each times its own.
  float grip = 0.0f;
  PhVector3f blow{0.0f, 0.0f, 0.0f};
  // An angular acceleration, of the winds too: they take its turning along as
  // fast as the rest of it.
  PhVector3f turn{0.0f, 0.0f, 0.0f};

  bool isAny() const {
    return grip > 0.0f || push.squaredNorm() > 0.0f ||
           blow.squaredNorm() > 0.0f || turn.squaredNorm() > 0.0f;
  }
  // The same of its angular velocity, for phPhysicsPulled().
  PhPhysicsPull turning() const { return {.push = turn, .grip = grip}; }

  bool operator==(const PhPhysicsPull &) const = default;
};

// The acceleration that makes of `velocity` in `seconds` what the pull does:
// that of the air exactly, however strong it is. None where it is too little to
// wake a body for.
PH_API PhVector3f phPhysicsPulled(const PhPhysicsPull &pull,
                                  const PhVector3f &velocity, double seconds);

struct PH_API PhPhysicsBodyDesc {
  std::string bodyId;
  std::string nodeId;
  PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Static;
  PhTransformf localTransform;
  PhTransformf worldTransform;
  // World-space velocity of the center of mass and world-space angular
  // velocity. Backends whose generalized coordinates use the body origin or a
  // local angular frame convert at their boundary.
  PhVector3f linearVelocity{0.0f, 0.0f, 0.0f};
  PhVector3f angularVelocity{0.0f, 0.0f, 0.0f};
  float mass = 1.0f;
  // Mass distribution, when the model states it rather than leaving it to be
  // derived from the collision shapes. A zeroed diagonal means "derive it":
  // that is what an authored model without an <inertial> asks for.
  PhVector3f centerOfMass{0.0f, 0.0f, 0.0f};
  PhVector3f inertiaDiagonal{0.0f, 0.0f, 0.0f};
  PhQuaternionf inertiaRotation{1.0f, 0.0f, 0.0f, 0.0f};
  float gravityScale = 1.0f;
  PhPhysicsPull pull;
  // Exponential velocity-decay rates in 1/s: dv/dt = -rate * v. Providers
  // translate this common meaning into their native damping representation.
  float linearDamping = 0.0f;
  float angularDamping = 0.0f;
  uint32_t lockFlags = 0;
  bool continuousCollision = false;
  bool sleepEnabled = true;
  // Starts at rest and stays there until something wakes it. A stack authored
  // settled should not spend its first second settling again.
  bool startAsleep = false;
  // Bodies this one never collides with, whatever their layers say. Stated on
  // either body of a pair.
  std::vector<std::string> collisionExclusions;
  // What it is struck with comes back (PhPhysicsWriteBack::hits).
  bool tellHits = false;
  // Drag uses the portable isotropic approximation. Aerodynamic additionally
  // uses the five ellipsoid coefficients below for orientation-dependent drag,
  // lift and torque. Their meanings match MJCF fluidcoef, but the contract is
  // backend-independent.
  PhPhysicsFluidModel fluidModel = PhPhysicsFluidModel::Disabled;
  // Static Archimedes buoyancy is separate from drag/lift. MuJoCo fluidshape
  // does not provide it; imported MJCF therefore sets this to zero and carries
  // authored buoyancy through gravityScale/gravcomp instead.
  float buoyancyScale = 1.0f;
  float bluntDrag = 0.5f;
  float slenderDrag = 0.25f;
  float angularDrag = 1.5f;
  float kuttaLift = 1.0f;
  float magnusLift = 1.0f;
  float fluidDensity = 0.0f;
  float fluidViscosity = 0.0f;
  // The ellipsoid the medium acts on, in the body's frame, when that is not
  // the colliders themselves: a playing card collides as a thin box and flies
  // as its outline. Zero semi-axes leave it to the colliders.
  PhVector3f fluidSemiAxes{0.0f, 0.0f, 0.0f};
  PhVector3f fluidCenter{0.0f, 0.0f, 0.0f};
  PhQuaternionf fluidRotation{1.0f, 0.0f, 0.0f, 0.0f};
  // Backend-specific behaviour, opaque to the engine.
  std::shared_ptr<PhPhysicsSettingsResource> settings;

  bool operator==(const PhPhysicsBodyDesc &) const = default;
};

struct PH_API PhPhysicsFluidForces {
  PhVector3f force{0.0f, 0.0f, 0.0f};
  PhVector3f torque{0.0f, 0.0f, 0.0f};
};

// Portable fluid force model shared by non-native providers. `semiaxes` is the
// body's collision approximation in its local frame. Forces are returned in
// world space and act at the center of mass.
PH_API PhPhysicsFluidForces phPhysicsFluidForces(
    const PhPhysicsBodyDesc &body, const PhPhysicsWorldDesc &world,
    const PhVector3f &semiaxes, const PhQuaternionf &worldRotation,
    const PhVector3f &linearVelocity, const PhVector3f &angularVelocity);

struct PH_API PhPhysicsJointDesc {
  std::string jointId;
  std::string bodyId;
  std::string connectedBodyId;
  PhPhysicsJointType type = PhPhysicsJointType::Fixed;
  PhVector3f anchor{0.0f, 0.0f, 0.0f};
  PhVector3f axis{0.0f, 1.0f, 0.0f};
  float lowerLimit = 0.0f;
  float upperLimit = 0.0f;
  // Of a Ball: how far its axis swings from where it is at 0, and how far it
  // turns about it, either way, in radians; 0 for any.
  float swingLimit = 0.0f;
  float twistLimit = 0.0f;
  // How the body is turned seen from the connected one where a Hinge or a Ball
  // stands at 0; without, as the two stand when the joint is made.
  std::optional<PhQuaternionf> zero;
  bool motorEnabled = false;
  float motorTarget = 0.0f;
  float motorStrength = 0.0f;
  // How the degree of freedom resists and returns. Without damping an
  // articulated model oscillates instead of settling, which is why nearly every
  // authored robot sets it.
  float damping = 0.0f;
  float stiffness = 0.0f; // spring pulling back towards springReference
  float springReference = 0.0f;
  // How far the spring may be displaced before springReference itself gives
  // way and moves with it, a permanent set. Zero keeps the spring elastic.
  float springYield = 0.0f;
  float armature = 0.0f;     // added rotor inertia, stabilises geared joints
  float frictionLoss = 0.0f; // dry friction opposing motion
  // Coordinate the joint starts at. A model states its intended starting pose
  // as a keyframe; without carrying it, an articulated model is built in
  // whatever configuration zero happens to be, often a self-intersecting one.
  float initialPosition = 0.0f;
  // How much it can take, in N and in N m; 0 for any. A backend only measures
  // (PhPhysicsWriteBack::joints): the scene decides, and says `broken` from
  // then on. The two bodies then have nothing to do with each other any more,
  // and meet like any others.
  float breakForce = 0.0f;
  float breakTorque = 0.0f;
  bool broken = false;
  // Backend-specific tuning of how the limits are enforced, opaque to the
  // engine exactly as PhPhysicsMaterialDesc::settings is.
  std::shared_ptr<PhPhysicsSettingsResource> settings;

  bool operator==(const PhPhysicsJointDesc &) const = default;
};

enum class PhPhysicsActuatorType {
  Motor,    // control is force/torque
  Position, // control is a target position (servo)
  Velocity, // control is a target velocity
  Muscle,   // control is activation in [0, 1]
};

// Parameters of a Hill-type muscle actuator. Lengths are stated in the
// transmission's units; the remaining curve parameters use normalized muscle
// length and velocity. Keeping the compiled operating length range makes the
// model portable without asking another backend to rediscover it by simulation.
struct PH_API PhPhysicsMuscleDesc {
  float lengthRangeMin = 0.0f;
  float lengthRangeMax = 0.0f;
  float operatingRangeMin = 0.75f;
  float operatingRangeMax = 1.05f;
  float peakForce = 1.0f;
  float normalizedLengthMin = 0.5f;
  float normalizedLengthMax = 1.6f;
  float normalizedVelocityMax = 1.5f;
  float passiveForceMax = 1.3f;
  float activeForceMax = 1.2f;
  float activationTimeConstant = 0.01f;
  float deactivationTimeConstant = 0.04f;
  float smoothingWidth = 0.0f;

  bool operator==(const PhPhysicsMuscleDesc &) const = default;
};

// What an actuator pulls on. A joint is the usual case; a tendon is how a
// cable-driven mechanism is actuated, where one motor moves a routed cord
// rather than a single degree of freedom. A body is the adhesion case: the
// actuator pulls whatever the body's geoms are near, rather than a coordinate.
enum class PhPhysicsActuatorTarget {
  Joint,
  Tendon,
  Body,
  SliderCrank,
  // A force and a torque applied to a body at a frame fixed in it.
  Wrench,
  // The twist of one edge of a 1D deformable about itself: a rod or belt
  // turned at its end. targetId names the deformable, twistEdge the edge.
  DeformableTwist,
};

// A slider-crank transmission between a point on the crank body and an axis
// attached to the slider body. Anchors and axis are body-local; crankLength is
// the connecting rod length.
struct PH_API PhPhysicsSliderCrankDesc {
  std::string crankBodyId;
  std::string sliderBodyId;
  PhVector3f crankLocalAnchor{0.0f, 0.0f, 0.0f};
  PhVector3f sliderLocalAnchor{0.0f, 0.0f, 0.0f};
  PhVector3f sliderLocalAxis{0.0f, 1.0f, 0.0f};
  float crankLength = 0.0f;

  bool operator==(const PhPhysicsSliderCrankDesc &) const = default;
};

struct PH_API PhPhysicsSliderCrankState {
  float length = 0.0f;
  PhVector3f endpoint{0.0f, 0.0f, 0.0f};
  PhVector3f lengthByVector{0.0f, 0.0f, 0.0f};
  PhVector3f lengthByAxis{0.0f, 0.0f, 0.0f};
  bool broken = false;
};

PH_API PhPhysicsSliderCrankState phPhysicsSliderCrankState(
    const PhVector3f &crankPoint, const PhVector3f &sliderPoint,
    const PhVector3f &sliderAxis, float crankLength, float gear = 1.0f);

struct PH_API PhPhysicsActuatorDesc {
  std::string actuatorId;
  PhPhysicsActuatorTarget target = PhPhysicsActuatorTarget::Joint;
  std::string targetId; // joint, tendon, body or deformable, per `target`
  // A DeformableTwist target: which edge of the deformable, in the order its
  // elements list them.
  int twistEdge = 0;
  PhPhysicsActuatorType type = PhPhysicsActuatorType::Motor;
  float gear = 1.0f;
  float ctrlMin = 0.0f;
  float ctrlMax = 0.0f; // ctrlMin == ctrlMax => unlimited
  // What the actuator can exert, whatever it is asked for.
  float forceMin = 0.0f;
  float forceMax = 0.0f; // forceMin == forceMax => unlimited
  // A motor's torque-speed line: the force it can exert falls from forceMax
  // (forceMin) at rest to none at this speed of its transmission (joint speed
  // times gear) moving the same way, and it brakes with up to forceMax
  // (forceMin) the other way. 0 leaves the force range as it is.
  float noLoadSpeed = 0.0f;
  float control = 0.0f; // current command value
  // Servo feedback gain, or adhesion strength for a Body target.
  float gain = 0.0f;
  // Derivative gain for Position actuators. MuJoCo's dampratio is compiled to
  // this value, allowing other backends to reproduce the same PD servo.
  float damping = 0.0f;
  // Force exerted whatever the control. A velocity servo with a bias drives
  // toward bias / gain at zero control.
  float bias = 0.0f;
  PhPhysicsMuscleDesc muscle;
  PhPhysicsSliderCrankDesc sliderCrank;
  // A Wrench target: what one unit of control exerts on the body, stated in
  // wrenchFrame, which is itself in the body's frame.
  PhTransformf wrenchFrame;
  PhVector3f forceGear{0.0f, 0.0f, 0.0f};
  PhVector3f torqueGear{0.0f, 0.0f, 0.0f};
  // Backend-specific control law, opaque to the engine.
  std::shared_ptr<PhPhysicsSettingsResource> settings;

  bool operator==(const PhPhysicsActuatorDesc &) const = default;
};

// The control an actuator acts on: clamped to its range, then moved by its
// bias -- through the gain of a servo, which turns control into force, or as
// it is for a motor, whose control is force.
PH_API float phPhysicsActuatorControl(PhPhysicsActuatorType type, float control,
                                      float controlMin, float controlMax,
                                      float gain, float bias);

enum class PhPhysicsTendonAttachmentType {
  Point,
  GeometryWrap,
  Spool,
};

// One element of a tendon path. A Point is fixed to a body. A GeometryWrap
// keeps the collider identity so a backend with native wrapping can reproduce
// it; entry/exit anchors cache the authored pose's tangent points for backends
// that approximate the wrap with straight path legs. A Spool is a cylinder the
// tendon is anchored to and wound around by `turns` in the authored pose, so it
// reels in and pays out as the cylinder's body turns; it follows the anchor
// Point and has no side. `pulleyDivisor` marks the start of a new pulley branch
// on the following element.
struct PH_API PhPhysicsTendonAttachment {
  std::string bodyId;
  PhVector3f localAnchor{0.0f, 0.0f, 0.0f};
  float pulleyDivisor = 0.0f;
  PhPhysicsTendonAttachmentType type = PhPhysicsTendonAttachmentType::Point;
  PhVector3f localExitAnchor{0.0f, 0.0f, 0.0f};
  std::string colliderId;
  std::string sideBodyId;
  PhVector3f sideLocalAnchor{0.0f, 0.0f, 0.0f};
  // Only wraps set it: the authored pose touches the collider, so
  // localAnchor / localExitAnchor are the entry and exit tangent points.
  bool wrappingActive = false;
  float turns = 0.0f;
  // The friction coefficient of the bend the tendon makes here, at a Point
  // between two others or on a GeometryWrap. The tension may then differ across
  // the bend by up to exp(coefficient * angle), as over a capstan. Zero lets
  // the tendon slide freely.
  float capstanFriction = 0.0f;

  bool operator==(const PhPhysicsTendonAttachment &) const = default;
};

// Which tension a tendon with capstan friction takes its own force to be.
enum class PhPhysicsTendonTensionReference {
  // The mean over its free segments, weighted by their length.
  Mean,
  First,
  Last,
};

// A term of a fixed tendon: a joint's coordinate scaled by a coefficient.
struct PH_API PhPhysicsTendonJointTerm {
  std::string jointId;
  float coefficient = 1.0f;

  bool operator==(const PhPhysicsTendonJointTerm &) const = default;
};

// A tendon constraining a length to [minLength, maxLength]. Spatial tendons
// measure a path through `attachments` -- two is a straight cord, more route it
// through waypoints. Fixed tendons instead measure a weighted sum of joint
// coordinates (`jointTerms`), which is how a gearing or coupling constraint
// between joints is stated. A tendon is one kind or the other.
struct PH_API PhPhysicsTendonDesc {
  std::string tendonId;
  std::vector<PhPhysicsTendonAttachment> attachments;
  std::vector<PhPhysicsTendonJointTerm> jointTerms;
  float minLength = 0.0f;
  float maxLength = 0.0f; // minLength == maxLength => unconstrained
  // A spring along the tendon. It pulls the length back into the rest band and
  // is slack inside it; a single rest length is a band of zero width.
  float stiffness = 0.0f;
  float damping = 0.0f;
  float springMinLength = 0.0f;
  float springMaxLength = 0.0f;
  // How far the length may leave the rest band before the band itself moves
  // with it, a permanent set. Zero keeps the spring elastic.
  float springYield = 0.0f;
  PhPhysicsTendonTensionReference tensionReference =
      PhPhysicsTendonTensionReference::Mean;
  // Backend-specific tuning of how the length limits are enforced.
  std::shared_ptr<PhPhysicsSettingsResource> settings;
  // The same for the capstan friction of its attachments.
  std::shared_ptr<PhPhysicsSettingsResource> frictionSettings;

  bool operator==(const PhPhysicsTendonDesc &) const = default;
};

// A bilateral equality tying one joint's coordinate to a polynomial of
// another's: qpos[jointId2] = polycoef(qpos[jointId1] - refDelta). It is how a
// parallel linkage or a mechanical coupling constrains two degrees of freedom.
// An empty jointId2 constrains jointId1 alone to a constant (polycoef[0]).
// Only the linear term is portable to non-native backends; higher terms are
// honoured exactly by MuJoCo and approximated (dropped) elsewhere.
struct PH_API PhPhysicsJointCouplingDesc {
  std::string couplingId;
  std::string jointId1;
  std::string jointId2;
  std::array<float, 5> polycoef{{0.0f, 1.0f, 0.0f, 0.0f, 0.0f}};
  // Backend-specific tuning of how stiffly the coupling is enforced.
  std::shared_ptr<PhPhysicsSettingsResource> settings;

  bool operator==(const PhPhysicsJointCouplingDesc &) const = default;
};

enum class PhPhysicsDeformableSelfCollision {
  None,
  Narrow,
  Bvh,
  Sap,
  Automatic,
};

enum class PhPhysicsDeformableElastic2d {
  None,
  Bend,
  Stretch,
  Both,
};

// The cross-section a 1D deformable bends with: a circle of its radius, or a
// box of sectionSize half-extents (the weaker axis governs).
enum class PhPhysicsDeformableSection {
  Circle,
  Box,
};

// The side of a 2D deformable, by the way its triangles face.
enum class PhPhysicsDeformableSide {
  Both,
  Front,
  Back,
};

enum class PhPhysicsDeformableDof {
  Vertex,
  Radial,
  Trilinear,
  Quadratic,
};

enum class PhPhysicsDeformableEquality {
  None,
  Edge,
  Vertex,
  Strain,
};

// A deformable vertex attached to a rigid body. localAnchor is stated in the
// rigid body's authored local frame, so the pin follows articulated motion.
struct PH_API PhPhysicsDeformablePin {
  uint32_t vertex = 0;
  std::string bodyId;
  PhVector3f localAnchor{0.0f, 0.0f, 0.0f};

  bool operator==(const PhPhysicsDeformablePin &) const = default;
};

// An interpolation control point attached to a rigid body. Interpolated
// deformables do not have a one-to-one mapping between control points and
// rendered vertices, so native providers preserve these separately.
struct PH_API PhPhysicsDeformableControlPin {
  uint32_t controlPoint = 0;
  // An empty body id attaches the control point to the static world.
  std::string bodyId;

  bool operator==(const PhPhysicsDeformableControlPin &) const = default;
};

// Backend-independent surface/volume deformable data. Vertices and elements
// are local to the component node; providers transform them through
// worldTransform when their native representation is world-based.
struct PH_API PhPhysicsDeformableDesc {
  std::string deformableId;
  std::string nodeId;
  PhTransformf worldTransform;
  int dimension = 2;
  PhPhysicsDeformableDof dof = PhPhysicsDeformableDof::Vertex;
  // How many interpolation cells an interpolated deformable is cut into along
  // each axis of its bounding box. One cell bends as a whole; more follow the
  // shape.
  PhVector3i cellCount{1, 1, 1};
  // The vertices keep to the plane the deformable is authored in.
  bool planar = false;
  std::vector<PhVector3f> vertices;
  // Where the same vertices are at rest, for a deformable that starts out
  // deformed. Empty has it start at rest; a backend without the distinction
  // rests it as it starts.
  std::vector<PhVector3f> restVertices;
  std::vector<uint32_t> elements;
  // Vertices constrained to their authored world positions. Importers use
  // this for cloth pins such as a flex-generated body connected to the world.
  std::vector<uint32_t> fixedVertices;
  // Vertices constrained to moving rigid bodies. This is distinct from
  // fixedVertices because a gripper pad must follow its articulated finger.
  std::vector<PhPhysicsDeformablePin> pins;
  // Of the fixed and pinned vertices, the ones held by a constraint that can
  // give rather than welded in place. A backend without the distinction holds
  // them all rigidly. Sorted.
  std::vector<uint32_t> softPins;
  std::vector<PhPhysicsDeformableControlPin> controlPins;
  // Of the control pins, the ones held by a constraint that can give. Sorted.
  std::vector<uint32_t> softControlPins;
  // Of each vertex where it is now, or empty for none (PhPhysicsPull).
  std::vector<PhPhysicsPull> pulls;
  // How the soft pins and soft control pins give.
  std::array<float, 2> softPinSolref{{0.02f, 1.0f}};
  std::array<float, 5> softPinSolimp{{0.9f, 0.95f, 0.001f, 0.5f, 2.0f}};
  float mass = 1.0f;
  float radius = 0.0f;

  uint32_t layer = 1;
  uint32_t mask = 0xffffffffu;
  int contactDimensions = 3;
  PhVector3f friction{1.0f, 0.005f, 0.0001f};
  std::array<float, 2> contactSolref{{0.02f, 1.0f}};
  std::array<float, 5> contactSolimp{{0.9f, 0.95f, 0.001f, 0.5f, 2.0f}};
  float contactMargin = 0.0f;
  float contactGap = 0.0f;
  // Of two touching things, the one with the higher priority supplies the
  // contact's friction and softness; at equal priority the backend mixes them.
  int contactPriority = 0;
  bool internalCollision = false;
  // Solve contact so that surfaces never pass through each other (incremental
  // potential contact), rather than push them apart once they have. Costlier;
  // a backend without it uses its ordinary contact.
  bool intersectionFreeContact = false;
  // The peak stress (N/m^2) with which the surface holds on to what it touches,
  // letting go over contactGap, and the side of a 2D deformable that does.
  // Needs intersectionFreeContact.
  float adhesion = 0.0f;
  PhPhysicsDeformableSide adhesionSide = PhPhysicsDeformableSide::Both;
  PhPhysicsDeformableSelfCollision selfCollision =
      PhPhysicsDeformableSelfCollision::Automatic;

  PhPhysicsDeformableEquality equality = PhPhysicsDeformableEquality::None;
  std::array<float, 2> edgeSolref{{0.02f, 1.0f}};
  std::array<float, 5> edgeSolimp{{0.9f, 0.95f, 0.001f, 0.5f, 2.0f}};
  float edgeStiffness = 0.0f;
  float edgeDamping = 0.0f;
  float young = 0.0f;
  float poisson = 0.0f;
  float thickness = 0.0f;
  float elasticDamping = 0.0f;
  // Damping on each free vertex's own motion, where the others act along
  // edges or within elements.
  float vertexDamping = 0.0f;
  PhPhysicsDeformableElastic2d elastic2d = PhPhysicsDeformableElastic2d::None;
  PhPhysicsDeformableSection section = PhPhysicsDeformableSection::Circle;
  PhVector2f sectionSize = PhVector2f::Zero();
  // The shear modulus a 1D deformable twists with, or a 2D one shears in its
  // plane with. Zero derives it from young and poisson.
  float shear = 0.0f;
  // The strain past which the material yields and keeps the deformation, for
  // stretching (x) and bending (y). Zero keeps it elastic.
  PhVector2f yieldStrain = PhVector2f::Zero();

  bool operator==(const PhPhysicsDeformableDesc &) const = default;
};

// A surface sampled at discrete taxels. Positions and frames are local to the
// sensor; localTransform places that surface in the owning rigid body's frame.
// Values are written channel-major as normal, tangent 1, tangent 2.
struct PH_API PhPhysicsTactileSensorDesc {
  std::string sensorId;
  std::string nodeId;
  std::string bodyId;
  PhTransformf localTransform;
  std::vector<PhVector3f> positions;
  std::vector<PhVector3f> normals;
  std::vector<PhVector3f> tangent1;
  std::vector<PhVector3f> tangent2;
  std::vector<uint32_t> triangles;
};

PH_API std::vector<uint32_t>
phPhysicsDeformableSurfaceTriangles(const PhPhysicsDeformableDesc &deformable);

// A velocity a body is to go on with, once, whatever it had.
struct PH_API PhPhysicsKick {
  std::string bodyId;
  PhVector3f linearVelocity{0.0f, 0.0f, 0.0f}; // of the center of mass
  PhVector3f angularVelocity{0.0f, 0.0f, 0.0f};
};

struct PH_API PhPhysicsSceneSnapshot {
  // Two with the same one, unless it is 0, differ in nothing but where the
  // bodies that are not static are, how fast those move, what pulls them and
  // the deformables, and in what the actuators are asked to do. A backend that
  // has it already need not look at the rest again. Another one says nothing.
  uint64_t structure = 0;
  PhPhysicsWorldDesc world;
  std::vector<PhPhysicsMaterialDesc> materials;
  std::vector<PhCollisionShapeDesc> shapes;
  std::vector<PhPhysicsColliderDesc> colliders;
  std::vector<PhPhysicsBodyDesc> bodies;
  std::vector<PhPhysicsJointDesc> joints;
  std::vector<PhPhysicsActuatorDesc> actuators;
  std::vector<PhPhysicsTendonDesc> tendons;
  std::vector<PhPhysicsJointCouplingDesc> jointCouplings;
  std::vector<PhPhysicsDeformableDesc> deformables;
  std::vector<PhPhysicsTactileSensorDesc> tactileSensors;
  // For this once, also where `structure` is as before.
  std::vector<PhPhysicsKick> kicks;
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

struct PH_API PhPhysicsDeformableWriteBack {
  std::string deformableId;
  std::string nodeId;
  std::vector<PhVector3f> worldVertices;
};

struct PH_API PhPhysicsTactileSensorWriteBack {
  std::string sensorId;
  std::string nodeId;
  std::vector<float> values;
};

// The most a joint that can break had to take since the last time, in N and
// N m: all that went through it, its motor and its limits too.
struct PH_API PhPhysicsJointWriteBack {
  std::string jointId;
  float force = 0.0f;
  float torque = 0.0f;
};

// What a body that has `tellHits` was struck with since the last time by
// another, at about one place of it.
struct PH_API PhPhysicsHit {
  std::string bodyId;
  std::string otherId;
  PhVector3f point{0.0f, 0.0f, 0.0f};
  PhVector3f impulse{0.0f, 0.0f, 0.0f}; // on the body, in N s
};

struct PH_API PhPhysicsWriteBack {
  std::vector<PhPhysicsBodyWriteBack> bodies;
  std::vector<PhPhysicsDeformableWriteBack> deformables;
  std::vector<PhPhysicsTactileSensorWriteBack> tactileSensors;
  std::vector<PhPhysicsJointWriteBack> joints;
  std::vector<PhPhysicsHit> hits;

  // Empty again, with its room kept.
  void clear() {
    bodies.clear();
    deformables.clear();
    tactileSensors.clear();
    joints.clear();
    hits.clear();
  }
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
  float penetration = 0.0f;
};

// Portable fallback used by providers without a native tactile field solver.
// It distributes each live contact onto nearby taxels while preserving the
// native sensor's negative inward-pressure convention.
PH_API std::vector<float>
phPhysicsSampleTactile(const PhPhysicsTactileSensorDesc &sensor,
                       const PhTransformf &bodyWorldTransform,
                       const std::vector<PhPhysicsContactEvent> &contacts);
