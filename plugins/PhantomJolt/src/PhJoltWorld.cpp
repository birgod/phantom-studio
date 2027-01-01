#include "PhJoltWorld.hpp"

#include <core/PhHash.hpp>
#include <core/PhMesh3d.hpp>
#include <physics/PhPhysicsBodyChanges.hpp>
#include <physics/PhPhysicsMuscle.hpp>
#include <render/PhHeightField.hpp>

#include <cfloat>
#include <numbers>
#include <optional>
#include <string_view>

#include <Eigen/SVD>

// clang-format off
#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/AllowedDOFs.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/EstimateCollisionResponse.h>
#include <Jolt/Physics/Collision/PhysicsMaterialSimple.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/GearConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/EmptyShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/PlaneShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodyCreationSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodyMotionProperties.h>
#include <Jolt/Physics/SoftBody/SoftBodySharedSettings.h>
#include <Jolt/RegisterTypes.h>
// clang-format on
#if defined(JPH_USE_SSE)
#include <xmmintrin.h>
#elif defined(_MSC_VER)
#include <float.h>
#endif
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {
constexpr JPH::uint cMaxBodies = 65536;
constexpr JPH::uint cNumBodyMutexes = 0;
constexpr JPH::uint cMaxBodyPairs = 65536;
constexpr JPH::uint cMaxContactConstraints = 10240;
constexpr float cThinAerodynamicKuttaScale = 0.25f;
// How far a plane is considered to extend for broad phase; the collision
// surface itself is the infinite half-space.
constexpr float cPlaneHalfExtent = 1000.0f;
constexpr JPH::uint cTempAllocatorSize = 16 * 1024 * 1024;

class JoltRuntimeGuard {
public:
  JoltRuntimeGuard() {
    std::lock_guard lock(sMutex);
    if (sRefCount++ == 0) {
      JPH::RegisterDefaultAllocator();
      if (JPH::Factory::sInstance == nullptr) {
        JPH::Factory::sInstance = new JPH::Factory();
        sOwnsFactory = true;
      }
      JPH::RegisterTypes();
    }
  }

  ~JoltRuntimeGuard() {
    std::lock_guard lock(sMutex);
    if (--sRefCount == 0) {
      JPH::UnregisterTypes();
      if (sOwnsFactory) {
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
        sOwnsFactory = false;
      }
    }
  }

private:
  static std::mutex sMutex;
  static int sRefCount;
  static bool sOwnsFactory;
};

std::mutex JoltRuntimeGuard::sMutex;
int JoltRuntimeGuard::sRefCount = 0;
bool JoltRuntimeGuard::sOwnsFactory = false;

class SingleBroadPhaseLayer final : public JPH::BroadPhaseLayerInterface {
public:
  JPH::uint GetNumBroadPhaseLayers() const override { return 1; }

  JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer) const override {
    return JPH::BroadPhaseLayer(0);
  }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
  const char *GetBroadPhaseLayerName(JPH::BroadPhaseLayer) const override {
    return "default";
  }
#endif
};

class ObjectVsBroadPhaseFilter final
    : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
  bool ShouldCollide(JPH::ObjectLayer layer,
                     JPH::BroadPhaseLayer) const override {
    return layer != 0;
  }
};

class ObjectPairFilter final : public JPH::ObjectLayerPairFilter {
public:
  void setMode(PhPhysicsCollisionFilterMode mode) { _mode = mode; }

  void reset() {
    _policies.clear();
    _policies.push_back({});
  }

  JPH::ObjectLayer registerPolicy(uint32_t layer, uint32_t mask) {
    for (size_t i = 1; i < _policies.size(); ++i)
      if (_policies[i].layer == layer && _policies[i].mask == mask)
        return static_cast<JPH::ObjectLayer>(i);
    if (_policies.size() >= 0xffffu)
      return 0;
    _policies.push_back({layer, mask});
    return static_cast<JPH::ObjectLayer>(_policies.size() - 1);
  }

  bool ShouldCollide(JPH::ObjectLayer layerA,
                     JPH::ObjectLayer layerB) const override {
    if (layerA == 0 || layerB == 0 || layerA >= _policies.size() ||
        layerB >= _policies.size())
      return false;
    const auto &a = _policies[layerA];
    const auto &b = _policies[layerB];
    const bool aAcceptsB = (a.layer & b.mask) != 0;
    const bool bAcceptsA = (b.layer & a.mask) != 0;
    return _mode == PhPhysicsCollisionFilterMode::Either
               ? aAcceptsB || bAcceptsA
               : aAcceptsB && bAcceptsA;
  }

private:
  struct Policy {
    uint32_t layer = 0;
    uint32_t mask = 0;
  };
  std::vector<Policy> _policies{{}};
  PhPhysicsCollisionFilterMode _mode = PhPhysicsCollisionFilterMode::Mutual;
};

JPH::Vec3 toJolt(const PhVector3f &v) { return JPH::Vec3(v.x(), v.y(), v.z()); }

JPH::RVec3 toJoltPosition(const PhVector3f &v) {
  return JPH::RVec3(v.x(), v.y(), v.z());
}

PhVector3f toPh(JPH::Vec3Arg v) { return {v.GetX(), v.GetY(), v.GetZ()}; }

JPH::Quat toJolt(const PhQuaternionf &q) {
  return JPH::Quat(q.x(), q.y(), q.z(), q.w());
}

PhQuaternionf toPh(JPH::QuatArg q) {
  return {q.GetW(), q.GetX(), q.GetY(), q.GetZ()};
}

PhTransformf toPhTransform(JPH::RVec3Arg position, JPH::QuatArg rotation) {
  PhTransformf transform;
  transform.setPosition(toPh(position));
  transform.setRotation(toPh(rotation));
  return transform;
}

JPH::EMotionType toJolt(PhPhysicsBodyMotion motion) {
  switch (motion) {
  case PhPhysicsBodyMotion::Static:
    return JPH::EMotionType::Static;
  case PhPhysicsBodyMotion::Kinematic:
    return JPH::EMotionType::Kinematic;
  case PhPhysicsBodyMotion::Dynamic:
    return JPH::EMotionType::Dynamic;
  }
  return JPH::EMotionType::Static;
}

float positive(float value, float fallback) {
  return value > 0.0f ? value : fallback;
}

bool isIdentityLike(const PhTransformf &transform) {
  constexpr float eps = 0.0001f;
  const auto &position = transform.position();
  const auto &rotation = transform.rotation();
  const auto &scale = transform.scale();
  return position.norm() < eps && std::abs(rotation.x()) < eps &&
         std::abs(rotation.y()) < eps && std::abs(rotation.z()) < eps &&
         std::abs(rotation.w() - 1.0f) < eps &&
         (scale - PhVector3f::Ones()).norm() < eps;
}

// What a rebuild depends on. Not how large what a body collides with is, nor
// where on it: see changeShapes().
uint64_t topologyOf(const PhPhysicsSceneSnapshot &snapshot) {
  PhHash::Stream stream;
  stream << "filter:" << static_cast<int>(snapshot.world.collisionFilterMode)
         << ';';
  for (const auto &collider : snapshot.colliders)
    stream << 'c' << collider.colliderId << ':' << collider.bodyId << ':'
           << collider.materialId << ':' << collider.trigger << ':'
           << collider.layer << ':' << collider.mask << ':'
           << collider.contactMargin << ':'
           << collider.surfaceLinearVelocity.transpose() << ':'
           << collider.surfaceAngularVelocity.transpose() << ';';
  for (const auto &body : snapshot.bodies)
    stream << 'b' << body.bodyId << ':' << body.nodeId << ':'
           << static_cast<int>(body.motion) << ':' << body.mass << ':'
           << body.centerOfMass.transpose() << ':'
           << body.inertiaDiagonal.transpose() << ':'
           << body.inertiaRotation.w() << ':' << body.inertiaRotation.x() << ':'
           << body.inertiaRotation.y() << ':' << body.inertiaRotation.z() << ':'
           << body.lockFlags << ':' << body.continuousCollision << ':'
           << body.sleepEnabled << ':' << static_cast<int>(body.fluidModel)
           << ':' << body.buoyancyScale << ':' << body.bluntDrag << ':'
           << body.slenderDrag << ':' << body.angularDrag << ':'
           << body.kuttaLift << ':' << body.magnusLift << ';';
  for (const auto &body : snapshot.bodies)
    for (const std::string &other : body.collisionExclusions)
      stream << 'x' << body.bodyId << ':' << other << ';';
  for (const auto &joint : snapshot.joints)
    stream << 'j' << joint.jointId << ':' << joint.bodyId << ':'
           << joint.connectedBodyId << ':' << static_cast<int>(joint.type)
           << ':' << joint.anchor.transpose() << ':' << joint.axis.transpose()
           << ':' << joint.lowerLimit << ':' << joint.upperLimit << ':'
           << joint.stiffness << ':' << joint.damping << ':' << joint.swingLimit
           << ':' << joint.twistLimit << ':'
           << (joint.zero ? joint.zero->toEigen().coeffs()
                          : Eigen::Vector4f(Eigen::Vector4f::Zero()))
                  .transpose()
           << ';';
  for (const auto &tendon : snapshot.tendons) {
    stream << 't' << tendon.tendonId << ':' << tendon.minLength << ':'
           << tendon.maxLength;
    for (const auto &attachment : tendon.attachments)
      stream << ':' << static_cast<int>(attachment.type) << ':'
             << attachment.bodyId << ':' << attachment.localAnchor.transpose()
             << ':' << attachment.localExitAnchor.transpose() << ':'
             << attachment.colliderId << ':' << attachment.sideBodyId << ':'
             << attachment.sideLocalAnchor.transpose() << ':'
             << attachment.wrappingActive << ':' << attachment.pulleyDivisor;
    for (const auto &term : tendon.jointTerms)
      stream << ':' << term.jointId << ':' << term.coefficient;
    stream << ';';
  }
  for (const auto &actuator : snapshot.actuators) {
    if (actuator.target != PhPhysicsActuatorTarget::SliderCrank)
      continue;
    const auto &sliderCrank = actuator.sliderCrank;
    stream << 'a' << actuator.actuatorId << ':'
           << static_cast<int>(actuator.target) << ':'
           << sliderCrank.crankBodyId << ':' << sliderCrank.sliderBodyId << ':'
           << sliderCrank.crankLocalAnchor.transpose() << ':'
           << sliderCrank.sliderLocalAnchor.transpose() << ':'
           << sliderCrank.sliderLocalAxis.transpose() << ':'
           << sliderCrank.crankLength << ';';
  }
  for (const auto &material : snapshot.materials)
    stream << 'm' << material.materialId << ':' << material.friction << ':'
           << material.contactDimensions << ':' << material.rollingFriction
           << ':' << material.torsionalFriction << ':' << material.restitution
           << ';';
  for (const auto &deformable : snapshot.deformables) {
    stream << 'd' << deformable.deformableId << ':' << deformable.nodeId << ':'
           << deformable.dimension << ':' << static_cast<int>(deformable.dof)
           << ':' << deformable.mass << ':' << deformable.radius << ':'
           << deformable.layer << ':' << deformable.mask << ':'
           << deformable.contactDimensions << ':'
           << deformable.friction.transpose() << ':' << deformable.contactMargin
           << ':' << deformable.contactGap << ':'
           << deformable.internalCollision << ':'
           << static_cast<int>(deformable.selfCollision) << ':'
           << static_cast<int>(deformable.equality) << ':'
           << deformable.edgeStiffness << ':' << deformable.edgeDamping << ':'
           << deformable.young << ':' << deformable.poisson << ':'
           << deformable.thickness << ':' << deformable.elasticDamping << ':'
           << static_cast<int>(deformable.elastic2d) << ':'
           << deformable.worldTransform.position().transpose() << ':'
           << deformable.worldTransform.rotation().w() << ':'
           << deformable.worldTransform.rotation().x() << ':'
           << deformable.worldTransform.rotation().y() << ':'
           << deformable.worldTransform.rotation().z() << ':'
           << deformable.worldTransform.scale().transpose() << ':';
    for (const auto &vertex : deformable.vertices)
      stream << vertex.transpose() << ',';
    for (uint32_t element : deformable.elements)
      stream << element << ',';
    for (uint32_t fixedVertex : deformable.fixedVertices)
      stream << 'f' << fixedVertex << ',';
    for (const auto &pin : deformable.pins)
      stream << 'p' << pin.vertex << ':' << pin.bodyId << ':'
             << pin.localAnchor.transpose() << ',';
    for (const auto &pin : deformable.controlPins)
      stream << 'c' << pin.controlPoint << ':' << pin.bodyId << ',';
    stream << ';';
  }
  for (const auto &sensor : snapshot.tactileSensors) {
    stream << 'x' << sensor.sensorId << ':' << sensor.nodeId << ':'
           << sensor.bodyId << ':'
           << sensor.localTransform.position().transpose() << ':'
           << sensor.localTransform.rotation().w() << ':'
           << sensor.localTransform.rotation().x() << ':'
           << sensor.localTransform.rotation().y() << ':'
           << sensor.localTransform.rotation().z() << ':';
    for (const auto &position : sensor.positions)
      stream << position.transpose() << ',';
    for (const auto &normal : sensor.normals)
      stream << 'n' << normal.transpose() << ',';
    for (uint32_t index : sensor.triangles)
      stream << index << ',';
    stream << ';';
  }
  return stream.value();
}

// The bodies something else is fastened to, by where it is on them as they
// were built.
std::unordered_set<std::string_view>
heldBodies(const PhPhysicsSceneSnapshot &snapshot) {
  std::unordered_set<std::string_view> held;
  for (const auto &joint : snapshot.joints)
    held.insert({joint.bodyId, joint.connectedBodyId});
  for (const auto &tendon : snapshot.tendons)
    for (const auto &attachment : tendon.attachments)
      held.insert({attachment.bodyId, attachment.sideBodyId});
  for (const auto &actuator : snapshot.actuators)
    held.insert(
        {actuator.sliderCrank.crankBodyId, actuator.sliderCrank.sliderBodyId});
  for (const auto &deformable : snapshot.deformables) {
    for (const auto &pin : deformable.pins)
      held.insert(pin.bodyId);
    for (const auto &pin : deformable.controlPins)
      held.insert(pin.bodyId);
  }
  return held;
}

bool hasOwnInertia(const PhPhysicsBodyDesc &body) {
  return body.inertiaDiagonal.x() > 0.0f && body.inertiaDiagonal.y() > 0.0f &&
         body.inertiaDiagonal.z() > 0.0f;
}
} // namespace

struct PhJoltWorld::Impl {
  struct SphereColliderRecord {
    JPH::Vec3 localPosition = JPH::Vec3::sZero();
    float radius = 0.0f;
  };

  struct CylinderColliderRecord {
    JPH::Vec3 localPosition = JPH::Vec3::sZero();
    JPH::Quat localRotation = JPH::Quat::sIdentity();
    float radius = 0.0f;
    float halfSegment = 0.0f;
  };

  struct BoxColliderRecord {
    JPH::Vec3 localPosition = JPH::Vec3::sZero();
    JPH::Quat localRotation = JPH::Quat::sIdentity();
    JPH::Vec3 halfExtents = JPH::Vec3::sZero();
  };

  struct BodyRecord {
    std::string bodyId;
    std::string nodeId;
    std::string colliderId;
    PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Static;
    PhPhysicsBodyDesc fluidDesc;
    PhVector3f fluidSemiaxes{0.0f, 0.0f, 0.0f};
    float mass = 0.0f;
    JPH::Vec3 thinAxis = JPH::Vec3::sZero();
    float displacedVolume = 0.0f;
    float characteristicRadius = 0.0f;
    float directStaticUpSupportAlignment = 0.0f;
    bool thin = false;
    bool sleepEnabled = true;
    std::vector<SphereColliderRecord> sphereColliders;
    std::vector<CylinderColliderRecord> cylinderColliders;
    std::vector<BoxColliderRecord> boxColliders;
    JPH::RMat44 previousWorldTransform = JPH::RMat44::sIdentity();
    JPH::BodyID joltId;
    uint64_t shapeKey = 0; // shapeKeyOf its colliders
  };

  struct PlaneSurface {
    JPH::RVec3 point;
    JPH::Vec3 normal;
  };

  struct StaticBoxSurface {
    JPH::RVec3 center;
    JPH::Quat rotation;
    JPH::Vec3 halfExtents;
  };

  struct DeformableRecord {
    struct Pin {
      uint32_t vertex = 0;
      JPH::BodyID body;
      JPH::Vec3 localAnchor = JPH::Vec3::sZero();
    };

    std::string deformableId;
    std::string nodeId;
    JPH::BodyID joltId;
    int dimension = 0;
    bool strainEquality = false;
    bool stiffPinnedSurface = false;
    float collisionRadius = 0.0f;
    float restLength = 0.0f;
    float contactFriction = 0.0f;
    float fluidDampingRate = 0.0f;
    std::vector<uint32_t> elements;
    std::vector<uint32_t> closedLoop;
    std::vector<Pin> pins;
    float shapeMatching = 0.0f;
    bool directShapeMatching = false;
    std::vector<JPH::Vec3> restVertices;
    float restRadius = 0.0f;
    JPH::Vec3 preSolveCenterVelocity = JPH::Vec3::sZero();
    JPH::RVec3 preSolveWorldCenter = JPH::RVec3::sZero();
    JPH::Vec3 obstacleNormal = JPH::Vec3::sZero();
    float obstacleDampingTime = 0.0f;
    std::vector<PhPhysicsPull> pulls; // of each vertex, or none
    std::vector<PhVector3f> authored;
    // What each element of a volume is to have in it (keepVolumes).
    struct Volume {
      std::array<uint32_t, 4> of{};
      float sixAtRest = 0.0f; // six times it
      float compliance = 0.0f;
      float farthest = 0.0f; // a vertex is moved by it at once
    };
    std::vector<Volume> volumes;
  };

  // How a soft body was when the world was built anew.
  struct SoftState {
    std::vector<PhVector3f> authored;
    std::vector<std::pair<JPH::RVec3, JPH::Vec3>> points; // place and velocity
  };

  struct HingeRecord {
    JPH::Ref<JPH::Constraint> constraint;
    JPH::Vec3 axis;
    JPH::BodyID child;
  };

  struct JointConstraintRecord {
    JPH::Ref<JPH::Constraint> constraint;
    PhPhysicsJointType type;
    JPH::Vec3 axis;
    JPH::BodyID parent;
    JPH::BodyID child;
    float damping;
    float initialPosition;
    int sixDofAxis = -1;
    float sixDofSign = 1.0f;
  };

  struct JointMotorForce {
    JPH::BodyID body;
    JPH::Vec3 axis;
    float magnitude;
    bool linear;
  };

  // A Wrench actuator's push, in its body's frame: applied each substep
  // turned as the body is now.
  struct BodyWrench {
    JPH::BodyID body;
    JPH::Vec3 point;
    JPH::Vec3 force;
    JPH::Vec3 torque;
  };

  struct JointVelocityDrive {
    JPH::BodyID parent;
    JPH::BodyID child;
    JPH::Vec3 axis;
    float target = 0.0f;
    float gain = 0.0f;
    bool linear = false;
  };

  struct TendonActuatorPoint {
    JPH::BodyID body;
    JPH::Vec3 localAnchor = JPH::Vec3::sZero();
    float divisor = 1.0f;
    bool dynamic = false;
  };

  struct SpatialTendonActuator {
    std::string actuatorId;
    PhPhysicsActuatorType type = PhPhysicsActuatorType::Motor;
    float gear = 1.0f;
    float controlMin = 0.0f;
    float controlMax = 0.0f;
    float control = 0.0f;
    float gain = 0.0f;
    float damping = 0.0f;
    float bias = 0.0f;
    PhPhysicsMuscleDesc muscle;
    std::vector<TendonActuatorPoint> points;
  };

  struct SpatialTendonState {
    float activation = 0.0f;
    float previousLength = 0.0f;
    bool initialized = false;
  };

  struct SliderCrankActuator {
    JPH::BodyID crankBody;
    JPH::BodyID sliderBody;
    JPH::Vec3 crankLocalAnchor = JPH::Vec3::sZero();
    JPH::Vec3 sliderLocalAnchor = JPH::Vec3::sZero();
    JPH::Vec3 sliderLocalAxis = JPH::Vec3::sAxisY();
    PhPhysicsActuatorType type = PhPhysicsActuatorType::Motor;
    float crankLength = 0.0f;
    float gear = 1.0f;
    float controlMin = 0.0f;
    float controlMax = 0.0f;
    float control = 0.0f;
    float gain = 0.0f;
    float damping = 0.0f;
    float bias = 0.0f;
    bool crankDynamic = false;
    bool sliderDynamic = false;
  };

  // A constraint of the scene's joints, and the most it had to take since that
  // was last told.
  struct JointLoad {
    JPH::Ref<JPH::Constraint> constraint;
    std::vector<std::string> jointIds;
    JPH::Vec3 anchor = JPH::Vec3::sZero(); // in the body it holds
    bool canBreak = false;
    float force = 0.0f;
    float torque = 0.0f;

    void take(const PhPhysicsJointDesc &joint) {
      jointIds.push_back(joint.jointId);
      anchor = toJolt(joint.anchor);
      canBreak |= joint.breakForce > 0.0f || joint.breakTorque > 0.0f;
    }
  };

  struct CouplingRecord {
    JointConstraintRecord *dependent = nullptr;
    JointConstraintRecord *driver = nullptr;
    float offset = 0.0f;
    float ratio = 1.0f;
  };

  class ContactSink final : public JPH::ContactListener {
  public:
    explicit ContactSink(Impl &owner) : _owner(owner) {}

    JPH::ValidateResult
    OnContactValidate(const JPH::Body &bodyA, const JPH::Body &bodyB,
                      JPH::RVec3Arg, const JPH::CollideShapeResult &) override {
      return _owner.passEachOther(bodyA.GetID(), bodyB.GetID())
                 ? JPH::ValidateResult::RejectAllContactsForThisBodyPair
                 : JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
    }

    void OnContactAdded(const JPH::Body &bodyA, const JPH::Body &bodyB,
                        const JPH::ContactManifold &manifold,
                        JPH::ContactSettings &settings) override {
      _owner.configureContactResponse(bodyA, bodyB, manifold, settings);
      _owner.recordContact(bodyA.GetID(), bodyB.GetID(), manifold, true);
      _owner.recordHit(bodyA, bodyB, manifold, settings);
    }

    void OnContactPersisted(const JPH::Body &bodyA, const JPH::Body &bodyB,
                            const JPH::ContactManifold &manifold,
                            JPH::ContactSettings &settings) override {
      _owner.configureContactResponse(bodyA, bodyB, manifold, settings);
      _owner.recordContact(bodyA.GetID(), bodyB.GetID(), manifold, false);
      _owner.recordHit(bodyA, bodyB, manifold, settings);
    }

  private:
    Impl &_owner;
  };

  explicit Impl(const PhPhysicsWorldDesc &worldDesc)
      : runtime(), desc(worldDesc), tempAllocator(cTempAllocatorSize),
        contactSink(*this) {
    // Jolt built with MSVC unmasks divide-by-zero and invalid-operation traps
    // on its worker threads (FLOATING_POINT_EXCEPTIONS_ENABLED, on by default
    // there and only there): a development aid that makes a NaN from a
    // degenerate model end the process -- on Windows, while the same model
    // runs on everywhere else. Masked again before a worker takes its first
    // job, so they compute as every other thread does. Set before Init(),
    // which is what starts the workers.
    jobSystem.SetThreadInitFunction([](int) {
#if defined(JPH_USE_SSE)
      _mm_setcsr(_mm_getcsr() | _MM_MASK_MASK);
#elif defined(_MSC_VER)
      unsigned int ignored = 0;
      _controlfp_s(&ignored, _MCW_EM, _MCW_EM);
#endif
    });
    jobSystem.Init(
        JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers,
        std::max(1, static_cast<int>(std::thread::hardware_concurrency()) - 1));
    physics.Init(cMaxBodies, cNumBodyMutexes, cMaxBodyPairs,
                 cMaxContactConstraints, broadPhaseLayer,
                 objectVsBroadPhaseFilter, objectPairFilter);
    physics.SetCombineFriction([](const JPH::Body &bodyA,
                                  const JPH::SubShapeID &,
                                  const JPH::Body &bodyB,
                                  const JPH::SubShapeID &) {
      return std::clamp(bodyA.GetFriction() * bodyB.GetFriction(), 0.0f, 10.0f);
    });
    auto settings = physics.GetPhysicsSettings();
    settings.mBaumgarte = 0.1f;
    settings.mSpeculativeContactDistance = 0.0005f;
    settings.mPenetrationSlop = 0.00005f;
    settings.mManifoldTolerance = 1.0e-4f;
    settings.mMaxPenetrationDistance = 0.002f;
    settings.mContactPointPreserveLambdaMaxDistSq = 2.5e-7f;
    settings.mNumVelocitySteps = 20;
    settings.mNumPositionSteps = 4;
    // Keep Jolt's 0.5 s sleep delay so an impact cannot freeze a still-moving
    // island. A modestly higher velocity threshold still lets thin cards rest.
    settings.mPointVelocitySleepThreshold = 0.04f;
    physics.SetPhysicsSettings(settings);
    physics.SetGravity(toJolt(desc.gravity));
    physics.SetContactListener(&contactSink);
  }

  ~Impl() {
    clearBodies();
    physics.SetContactListener(nullptr);
  }

  void clearConstraints() {
    for (auto &constraint : constraints)
      physics.RemoveConstraint(constraint);
    constraints.clear();
    hingesByJointId.clear();
    jointConstraintsById.clear();
    loads.clear();
    brokenJoints.clear();
  }

  void clearBodies() {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (const auto &[_, record] : deformablesById) {
      if (!record.joltId.IsInvalid()) {
        bodyInterface.RemoveBody(record.joltId);
        bodyInterface.DestroyBody(record.joltId);
      }
    }
    deformablesById.clear();
    for (const auto &[_, record] : bodiesById) {
      if (!record.joltId.IsInvalid()) {
        bodyInterface.RemoveBody(record.joltId);
        bodyInterface.DestroyBody(record.joltId);
      }
    }
    bodiesById.clear();
    bodyIdsByJolt.clear();
    spatialTendonActuators.clear();
    spatialTendonStates.clear();
    passingBodyPairs.clear();
    contactEvents.clear();
    tactileContacts.clear();
    tactileSensors.clear();
    struck.clear();
    hits.clear();
  }

  std::unordered_map<std::string, SoftState> softStates() const {
    std::unordered_map<std::string, SoftState> states;
    for (const auto &[id, record] : deformablesById) {
      JPH::BodyLockRead lock(physics.GetBodyLockInterfaceNoLock(),
                             record.joltId);
      if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
        continue;
      const JPH::Body &body = lock.GetBody();
      const auto &vertices = static_cast<const JPH::SoftBodyMotionProperties *>(
                                 body.GetMotionProperties())
                                 ->GetVertices();
      SoftState &state = states[id];
      state.authored = record.authored;
      state.points.reserve(vertices.size());
      for (const auto &vertex : vertices)
        state.points.emplace_back(body.GetCenterOfMassTransform() *
                                      vertex.mPosition,
                                  body.GetRotation() * vertex.mVelocity);
    }
    return states;
  }

  // The soft bodies that are the same as before go on from where they were: a
  // body added to the scene is no reason for a curtain to hang anew.
  void restoreSoft(const std::unordered_map<std::string, SoftState> &states) {
    for (const auto &[id, record] : deformablesById) {
      const auto found = states.find(id);
      if (found == states.end() || found->second.authored != record.authored)
        continue;
      JPH::BodyLockWrite lock(physics.GetBodyLockInterfaceNoLock(),
                              record.joltId);
      if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
        continue;
      JPH::Body &body = lock.GetBody();
      auto &vertices = static_cast<JPH::SoftBodyMotionProperties *>(
                           body.GetMotionProperties())
                           ->GetVertices();
      const auto &points = found->second.points;
      if (points.size() != vertices.size())
        continue;
      const JPH::RMat44 inverse = body.GetCenterOfMassTransform().Inversed();
      for (size_t i = 0; i < points.size(); ++i) {
        auto &vertex = vertices[static_cast<uint32_t>(i)];
        vertex.mPosition = JPH::Vec3(inverse * points[i].first);
        vertex.mPreviousPosition = vertex.mPosition;
        vertex.mVelocity = body.GetRotation().Conjugated() * points[i].second;
      }
    }
  }

  static uint64_t bodyPairKey(JPH::BodyID bodyA, JPH::BodyID bodyB) {
    uint32_t a = bodyA.GetIndexAndSequenceNumber();
    uint32_t b = bodyB.GetIndexAndSequenceNumber();
    if (a > b)
      std::swap(a, b);
    return (static_cast<uint64_t>(a) << 32) | b;
  }

  bool passEachOther(JPH::BodyID bodyA, JPH::BodyID bodyB) const {
    return passingBodyPairs.contains(bodyPairKey(bodyA, bodyB));
  }

  static bool hasStretchElasticity(PhPhysicsDeformableElastic2d elasticity) {
    return elasticity == PhPhysicsDeformableElastic2d::Stretch ||
           elasticity == PhPhysicsDeformableElastic2d::Both;
  }

  static bool hasBendElasticity(PhPhysicsDeformableElastic2d elasticity) {
    return elasticity == PhPhysicsDeformableElastic2d::Bend ||
           elasticity == PhPhysicsDeformableElastic2d::Both;
  }

  static bool
  closestTriangleBarycentric(JPH::Vec3Arg point,
                             const std::array<JPH::Vec3, 3> &vertices,
                             JPH::Vec3 &weights) {
    const JPH::Vec3 ab = vertices[1] - vertices[0];
    const JPH::Vec3 ac = vertices[2] - vertices[0];
    if (ab.Cross(ac).LengthSq() <= 1.0e-12f)
      return false;

    const JPH::Vec3 ap = point - vertices[0];
    const float d1 = ab.Dot(ap);
    const float d2 = ac.Dot(ap);
    if (d1 <= 0.0f && d2 <= 0.0f) {
      weights = {1.0f, 0.0f, 0.0f};
      return true;
    }

    const JPH::Vec3 bp = point - vertices[1];
    const float d3 = ab.Dot(bp);
    const float d4 = ac.Dot(bp);
    if (d3 >= 0.0f && d4 <= d3) {
      weights = {0.0f, 1.0f, 0.0f};
      return true;
    }

    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
      const float value = d1 / (d1 - d3);
      weights = {1.0f - value, value, 0.0f};
      return true;
    }

    const JPH::Vec3 cp = point - vertices[2];
    const float d5 = ab.Dot(cp);
    const float d6 = ac.Dot(cp);
    if (d6 >= 0.0f && d5 <= d6) {
      weights = {0.0f, 0.0f, 1.0f};
      return true;
    }

    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
      const float value = d2 / (d2 - d6);
      weights = {1.0f - value, 0.0f, value};
      return true;
    }

    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) {
      const float value = (d4 - d3) / ((d4 - d3) + (d5 - d6));
      weights = {0.0f, 1.0f - value, value};
      return true;
    }

    const float inverse = 1.0f / (va + vb + vc);
    const float second = vb * inverse;
    const float third = vc * inverse;
    weights = {1.0f - second - third, second, third};
    return true;
  }

  static std::pair<float, float> closestSegmentParameters(JPH::Vec3Arg a0,
                                                          JPH::Vec3Arg a1,
                                                          JPH::Vec3Arg b0,
                                                          JPH::Vec3Arg b1) {
    const JPH::Vec3 a = a1 - a0;
    const JPH::Vec3 b = b1 - b0;
    const JPH::Vec3 offset = a0 - b0;
    const float aa = a.Dot(a);
    const float bb = b.Dot(b);
    const float ab = a.Dot(b);
    const float ao = a.Dot(offset);
    const float bo = b.Dot(offset);
    float first = 0.0f;
    float second = 0.0f;
    if (aa <= 1.0e-12f) {
      second = bb > 1.0e-12f ? std::clamp(bo / bb, 0.0f, 1.0f) : 0.0f;
    } else if (bb <= 1.0e-12f) {
      first = std::clamp(-ao / aa, 0.0f, 1.0f);
    } else {
      const float denominator = aa * bb - ab * ab;
      if (std::abs(denominator) > 1.0e-12f)
        first = std::clamp((ab * bo - ao * bb) / denominator, 0.0f, 1.0f);
      second = (ab * first + bo) / bb;
      if (second < 0.0f) {
        second = 0.0f;
        first = std::clamp(-ao / aa, 0.0f, 1.0f);
      } else if (second > 1.0f) {
        second = 1.0f;
        first = std::clamp((ab - ao) / aa, 0.0f, 1.0f);
      }
    }
    return {first, second};
  }

  static bool closestSegmentTriangle(JPH::Vec3Arg segmentStart,
                                     JPH::Vec3Arg segmentEnd,
                                     const std::array<JPH::Vec3, 3> &vertices,
                                     float &segmentFraction, JPH::Vec3 &weights,
                                     JPH::Vec3 &segmentPoint,
                                     JPH::Vec3 &trianglePoint) {
    float bestDistanceSq = FLT_MAX;
    const auto consider = [&](float fraction, JPH::Vec3Arg candidateWeights) {
      const JPH::Vec3 candidateSegment =
          segmentStart + fraction * (segmentEnd - segmentStart);
      const JPH::Vec3 candidateTriangle =
          vertices[0] * candidateWeights.GetX() +
          vertices[1] * candidateWeights.GetY() +
          vertices[2] * candidateWeights.GetZ();
      const float distanceSq =
          (candidateSegment - candidateTriangle).LengthSq();
      if (distanceSq >= bestDistanceSq)
        return;
      bestDistanceSq = distanceSq;
      segmentFraction = fraction;
      weights = candidateWeights;
      segmentPoint = candidateSegment;
      trianglePoint = candidateTriangle;
    };

    for (int endpoint = 0; endpoint < 2; ++endpoint) {
      const JPH::Vec3 point = endpoint == 0 ? segmentStart : segmentEnd;
      JPH::Vec3 candidateWeights;
      if (closestTriangleBarycentric(point, vertices, candidateWeights))
        consider(static_cast<float>(endpoint), candidateWeights);
    }
    for (int edge = 0; edge < 3; ++edge) {
      const int next = (edge + 1) % 3;
      const auto [capsuleFraction, edgeFraction] = closestSegmentParameters(
          segmentStart, segmentEnd, vertices[edge], vertices[next]);
      JPH::Vec3 candidateWeights = JPH::Vec3::sZero();
      candidateWeights.SetComponent(edge, 1.0f - edgeFraction);
      candidateWeights.SetComponent(next, edgeFraction);
      consider(capsuleFraction, candidateWeights);
    }

    const JPH::Vec3 triangleNormal =
        (vertices[1] - vertices[0]).Cross(vertices[2] - vertices[0]);
    const JPH::Vec3 segment = segmentEnd - segmentStart;
    const float denominator = triangleNormal.Dot(segment);
    if (triangleNormal.LengthSq() > 1.0e-12f &&
        std::abs(denominator) > 1.0e-12f) {
      const float fraction =
          triangleNormal.Dot(vertices[0] - segmentStart) / denominator;
      if (fraction >= 0.0f && fraction <= 1.0f) {
        const JPH::Vec3 point = segmentStart + fraction * segment;
        JPH::Vec3 candidateWeights;
        if (closestTriangleBarycentric(point, vertices, candidateWeights)) {
          const JPH::Vec3 closest = vertices[0] * candidateWeights.GetX() +
                                    vertices[1] * candidateWeights.GetY() +
                                    vertices[2] * candidateWeights.GetZ();
          if ((point - closest).LengthSq() <= 1.0e-10f)
            consider(fraction, candidateWeights);
        }
      }
    }
    return bestDistanceSq < FLT_MAX;
  }

  // No step is longer.
  double longestStep() const {
    return denseVolumetricDeformable ? 0.004 : 0.002;
  }

  // What a surface's vertices weigh goes by the area about them, as the wind
  // does: of one weight each, those at its edges fall behind and it folds up.
  static std::vector<float>
  weightsByArea(const JPH::Array<JPH::SoftBodySharedSettings::Vertex> &at,
                const std::vector<uint32_t> &triangles) {
    std::vector<float> weights(at.size(), 0.0f);
    float all = 0.0f;
    for (size_t i = 0; i + 2 < triangles.size(); i += 3) {
      const JPH::Vec3 a(at[triangles[i]].mPosition);
      const float area =
          (JPH::Vec3(at[triangles[i + 1]].mPosition) - a)
              .Cross(JPH::Vec3(at[triangles[i + 2]].mPosition) - a)
              .Length();
      for (size_t corner = 0; corner < 3; ++corner)
        weights[triangles[i + corner]] += area;
      all += 3.0f * area;
    }
    // None without any.
    const float least =
        all > 0.0f ? 0.01f * all / static_cast<float>(at.size()) : 1.0f;
    for (float &weight : weights)
      weight = std::max(weight, least);
    return weights;
  }

  // ⚠️ Jolt goes over the links once a substep. Links that do not give at all
  // make that unstable: what rounding leaves grows until a cloth crumples with
  // nothing touching it. So each gives as much as has a substep put half of it
  // right, and the next ones the rest.
  void steadyLinks(JPH::SoftBodySharedSettings &shared, int iterations) const {
    constexpr double kFrame = 1.0 / 60.0;
    const auto substep = static_cast<float>(
        kFrame / phPhysicsSubstepCount(desc, kFrame, longestStep()) /
        iterations);
    for (auto &link : shared.mEdgeConstraints)
      link.mCompliance = std::max(link.mCompliance,
                                  (shared.mVertices[link.mVertex[0]].mInvMass +
                                   shared.mVertices[link.mVertex[1]].mInvMass) *
                                      substep * substep);
  }

  void createDeformables(const PhPhysicsSceneSnapshot &snapshot) {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (const auto &deformable : snapshot.deformables) {
      // Interpolated controls need coherent recovery in addition to Jolt's
      // per-edge constraints. Strain volumes use a direct pass so pinned
      // corners cannot shear the rendered volume apart.
      const bool stiffInterpolatedVolume =
          deformable.dimension == 3 &&
          deformable.dof == PhPhysicsDeformableDof::Trilinear &&
          deformable.vertices.size() < 1024 && deformable.young >= 5000.0f;
      const bool strainInterpolatedVolume =
          deformable.dimension == 3 &&
          deformable.dof == PhPhysicsDeformableDof::Trilinear &&
          deformable.equality == PhPhysicsDeformableEquality::Strain;
      const bool shapeMatchedVolume =
          deformable.dimension == 3 &&
          (deformable.dof == PhPhysicsDeformableDof::Radial ||
           strainInterpolatedVolume || stiffInterpolatedVolume ||
           (deformable.vertices.size() >= 256 &&
            deformable.equality != PhPhysicsDeformableEquality::None));
      const bool directShapeMatchedVolume =
          shapeMatchedVolume &&
          (deformable.dof == PhPhysicsDeformableDof::Vertex ||
           deformable.dof == PhPhysicsDeformableDof::Radial ||
           strainInterpolatedVolume);
      const bool fallCompensatedShapeMatchedVolume =
          directShapeMatchedVolume && !strainInterpolatedVolume;
      const int elementSize = deformable.dimension == 1
                                  ? 2
                                  : (deformable.dimension == 2
                                         ? 3
                                         : (deformable.dimension == 3 ? 4 : 0));
      const std::vector<uint32_t> surfaceElements =
          phPhysicsDeformableSurfaceTriangles(deformable);
      const size_t minimumVertices = deformable.dimension == 1 ? 2 : 3;
      if (elementSize == 0 || deformable.vertices.size() < minimumVertices ||
          deformable.elements.size() < static_cast<size_t>(elementSize) ||
          deformable.elements.size() % static_cast<size_t>(elementSize) != 0 ||
          (deformable.dimension != 1 && surfaceElements.empty()))
        continue;

      JPH::Ref<JPH::SoftBodySharedSettings> shared =
          new JPH::SoftBodySharedSettings();
      shared->mVertices.reserve(deformable.vertices.size());
      const float totalMass = positive(deformable.mass, 0.000001f);
      std::vector<bool> fixed(deformable.vertices.size(), false);
      std::vector<DeformableRecord::Pin> pins;
      size_t fixedCount = 0;
      for (uint32_t vertex : deformable.fixedVertices) {
        if (vertex < fixed.size() && !fixed[vertex]) {
          fixed[vertex] = true;
          ++fixedCount;
        }
      }
      for (const auto &pin : deformable.pins) {
        // MuJoCo radial flexcomp uses vertex 0 as the parent body's center.
        // Jolt has no two-way soft/rigid attachment, so treating that center
        // as an ordinary one-way pin lets the invisible parent fall through
        // contacts and stretches the soft body after it. Simulate the radial
        // volume as one free soft body instead.
        if (deformable.dof == PhPhysicsDeformableDof::Radial)
          continue;
        auto target = bodiesById.find(pin.bodyId);
        if (pin.vertex >= fixed.size() || target == bodiesById.end())
          continue;
        if (!fixed[pin.vertex]) {
          fixed[pin.vertex] = true;
          ++fixedCount;
        }
        pins.push_back(
            {pin.vertex, target->second.joltId, toJolt(pin.localAnchor)});
      }
      const size_t dynamicCount = deformable.vertices.size() - fixedCount;
      const float inverseVertexMass =
          dynamicCount > 0 ? static_cast<float>(dynamicCount) / totalMass
                           : 0.0f;
      const float fluidDampingRate =
          dynamicCount > 0 && desc.fluidViscosity > 0.0f &&
                  deformable.radius > 0.0f
              ? 1.5f * std::numbers::pi_v<float> * desc.fluidViscosity *
                    deformable.radius * static_cast<float>(dynamicCount) /
                    totalMass
              : 0.0f;
      const PhVector3f scale = deformable.worldTransform.scale();
      for (size_t i = 0; i < deformable.vertices.size(); ++i) {
        const auto &vertex = deformable.vertices[i];
        const PhVector3f scaled = vertex.cwiseProduct(scale);
        shared->mVertices.emplace_back(
            JPH::Float3(scaled.x(), scaled.y(), scaled.z()), JPH::Float3(),
            fixed[i] ? 0.0f : inverseVertexMass);
      }

      bool valid = true;
      if (deformable.dimension == 1) {
        std::vector<std::vector<uint32_t>> neighbours(
            deformable.vertices.size());
        for (size_t i = 0; i < deformable.elements.size(); i += 2) {
          const uint32_t a = deformable.elements[i];
          const uint32_t b = deformable.elements[i + 1];
          if (a >= deformable.vertices.size() ||
              b >= deformable.vertices.size() || a == b) {
            valid = false;
            break;
          }
          neighbours[a].push_back(b);
          neighbours[b].push_back(a);
        }
        // A face where the rod bends lets rays find it. A straight rod has
        // none, and still collides through its vertices.
        for (uint32_t center = 0;
             valid && center < static_cast<uint32_t>(neighbours.size());
             ++center) {
          const auto &adjacent = neighbours[center];
          if (adjacent.size() < 2)
            continue;
          const PhVector3f first =
              (deformable.vertices[adjacent[0]] - deformable.vertices[center])
                  .cwiseProduct(scale);
          for (size_t i = 1; i < adjacent.size(); ++i) {
            const PhVector3f second =
                (deformable.vertices[adjacent[i]] - deformable.vertices[center])
                    .cwiseProduct(scale);
            if (first.cross(second).squaredNorm() <= 1.0e-12f)
              continue;
            shared->AddFace({adjacent[0], center, adjacent[i]});
            break;
          }
        }
      } else {
        for (size_t i = 0; i < surfaceElements.size(); i += 3) {
          const uint32_t a = surfaceElements[i];
          const uint32_t b = surfaceElements[i + 1];
          const uint32_t c = surfaceElements[i + 2];
          if (a >= deformable.vertices.size() ||
              b >= deformable.vertices.size() ||
              c >= deformable.vertices.size() || a == b || a == c || b == c) {
            valid = false;
            break;
          }
          shared->AddFace({a, b, c});
        }
      }
      if (!valid)
        continue;
      if (deformable.dimension == 2) {
        const std::vector<float> weights =
            weightsByArea(shared->mVertices, surfaceElements);
        float all = 0.0f;
        for (size_t i = 0; i < weights.size(); ++i)
          if (!fixed[i])
            all += weights[i];
        for (size_t i = 0; i < weights.size(); ++i)
          if (!fixed[i])
            shared->mVertices[i].mInvMass = all / (weights[i] * totalMass);
      }

      std::vector<DeformableRecord::Volume> volumes;
      const float young = std::max(0.0f, deformable.young);
      const float poisson = std::clamp(deformable.poisson, -0.99f, 0.49f);
      if (deformable.dimension == 1) {
        float edgeCompliance = FLT_MAX;
        if (deformable.equality != PhPhysicsDeformableEquality::None)
          edgeCompliance = deformable.edgeStiffness > 0.0f
                               ? 1.0f / deformable.edgeStiffness
                               : 0.0f;
        else if (young > 0.0f)
          edgeCompliance = 1.0f / young;
        for (size_t i = 0; i < deformable.elements.size(); i += 2)
          shared->mEdgeConstraints.emplace_back(deformable.elements[i],
                                                deformable.elements[i + 1],
                                                edgeCompliance);
        shared->CalculateEdgeLengths();
      } else if (deformable.dimension == 2) {
        const float thickness = deformable.dof == PhPhysicsDeformableDof::Vertex
                                    ? std::max(0.000001f, deformable.thickness)
                                    : 1.0f;
        const bool relaxPinnedSurfaceShear =
            deformable.equality != PhPhysicsDeformableEquality::None &&
            deformable.fixedVertices.size() >= 4;
        float edgeCompliance = FLT_MAX;
        if (deformable.equality != PhPhysicsDeformableEquality::None) {
          edgeCompliance = deformable.edgeStiffness > 0.0f
                               ? 1.0f / deformable.edgeStiffness
                               : 0.0f;
        } else if (hasStretchElasticity(deformable.elastic2d) && young > 0.0f) {
          edgeCompliance = 1.0f / (young * thickness);
        }
        float shearCompliance =
            relaxPinnedSurfaceShear ? FLT_MAX : edgeCompliance;
        if (deformable.equality == PhPhysicsDeformableEquality::None &&
            hasStretchElasticity(deformable.elastic2d) && young > 0.0f)
          shearCompliance = 2.0f * (1.0f + poisson) / (young * thickness);

        float bendCompliance = FLT_MAX;
        JPH::SoftBodySharedSettings::EBendType bendType =
            JPH::SoftBodySharedSettings::EBendType::None;
        if (hasBendElasticity(deformable.elastic2d) && young > 0.0f) {
          const float rigidity =
              young * thickness * thickness * thickness /
              (12.0f * std::max(0.0001f, 1.0f - poisson * poisson));
          bendCompliance = 1.0f / std::max(0.000001f, rigidity);
          bendType = JPH::SoftBodySharedSettings::EBendType::Dihedral;
        } else if (deformable.dof != PhPhysicsDeformableDof::Vertex &&
                   young > 0.0f) {
          const float complianceScale =
              deformable.vertices.size() >= 1024 ? 0.05f : 0.1f;
          bendCompliance = complianceScale / (young * thickness);
          bendType = JPH::SoftBodySharedSettings::EBendType::Dihedral;
        }

        const JPH::SoftBodySharedSettings::VertexAttributes attributes(
            edgeCompliance, shearCompliance, bendCompliance);
        // A world-pinned equality surface keeps its authored grid edges but
        // leaves triangulation-only quad diagonals free to shear.
        if (relaxPinnedSurfaceShear)
          shared->CreateConstraints(&attributes, 1, bendType);
        else if (deformable.equality != PhPhysicsDeformableEquality::None)
          shared->CreateConstraints(&attributes, 1, bendType, 0.0f);
        else
          shared->CreateConstraints(&attributes, 1, bendType);
      } else if (deformable.dof == PhPhysicsDeformableDof::Radial) {
        const JPH::SoftBodySharedSettings::VertexAttributes attributes(
            0.0f, 0.0f, 0.0f);
        shared->CreateConstraints(
            &attributes, 1, JPH::SoftBodySharedSettings::EBendType::Dihedral,
            0.0f);

        // MuJoCo's radial interpolation generates one center joined to every
        // boundary triangle. That high-valence star is ill-conditioned for
        // Jolt's sequential edge solver. The closed surface already preserves
        // the box through stretch and bend constraints, so retain only corner
        // spokes to make the non-rendered center follow the volume.
        uint32_t center = 0;
        if (!deformable.pins.empty() &&
            deformable.pins.front().vertex < deformable.vertices.size())
          center = deformable.pins.front().vertex;
        std::vector<std::pair<float, uint32_t>> radialVertices;
        radialVertices.reserve(deformable.vertices.size() - 1);
        for (uint32_t vertex = 0; vertex < deformable.vertices.size();
             ++vertex) {
          if (vertex == center)
            continue;
          radialVertices.emplace_back(
              (deformable.vertices[vertex] - deformable.vertices[center])
                  .cwiseProduct(scale)
                  .squaredNorm(),
              vertex);
        }
        std::ranges::sort(radialVertices, std::greater<>());
        const size_t spokeCount = std::min<size_t>(8, radialVertices.size());
        for (size_t spoke = 0; spoke < spokeCount; ++spoke)
          shared->mEdgeConstraints.emplace_back(
              center, radialVertices[spoke].second, 0.0f);
        shared->CalculateEdgeLengths();
      } else {
        const bool denseVolume = deformable.vertices.size() >= 256;
        std::unordered_set<uint64_t> edges;
        const auto addEdge = [&](uint32_t a, uint32_t b, float compliance) {
          if (a > b)
            std::swap(a, b);
          const uint64_t key = (static_cast<uint64_t>(a) << 32) | b;
          if (edges.insert(key).second)
            shared->mEdgeConstraints.emplace_back(a, b, compliance);
        };
        for (size_t i = 0; i < deformable.elements.size(); i += 4) {
          const uint32_t a = deformable.elements[i];
          const uint32_t b = deformable.elements[i + 1];
          uint32_t c = deformable.elements[i + 2];
          uint32_t d = deformable.elements[i + 3];
          if (a >= deformable.vertices.size() ||
              b >= deformable.vertices.size() ||
              c >= deformable.vertices.size() ||
              d >= deformable.vertices.size()) {
            valid = false;
            break;
          }
          const std::array<std::pair<uint32_t, uint32_t>, 6> tetraEdges{{
              {a, b},
              {a, c},
              {a, d},
              {b, c},
              {b, d},
              {c, d},
          }};
          // Lattice edges carry stretch. Coarse grids additionally use the
          // tetrahedralization diagonals as compliant shear constraints below.
          float shortestEdge = std::numeric_limits<float>::max();
          for (const auto &[u, v] : tetraEdges)
            shortestEdge = std::min(
                shortestEdge, (deformable.vertices[u] - deformable.vertices[v])
                                  .cwiseProduct(scale)
                                  .norm());
          for (const auto &[u, v] : tetraEdges) {
            const float edgeLength =
                (deformable.vertices[u] - deformable.vertices[v])
                    .cwiseProduct(scale)
                    .norm();
            const bool structural = edgeLength <= 1.01f * shortestEdge;
            if (denseVolume &&
                deformable.dof == PhPhysicsDeformableDof::Vertex &&
                deformable.equality == PhPhysicsDeformableEquality::None &&
                !structural)
              continue;
            float edgeCompliance = FLT_MAX;
            if (deformable.equality != PhPhysicsDeformableEquality::None) {
              edgeCompliance = deformable.edgeStiffness > 0.0f
                                   ? 1.0f / deformable.edgeStiffness
                                   : 0.0f;
            } else if (young > 0.0f) {
              edgeCompliance = 1.0f / (young * shortestEdge);
              if (deformable.dof == PhPhysicsDeformableDof::Vertex &&
                  !structural)
                edgeCompliance *= 6.0f * (1.0f + poisson);
            }
            // Tetrahedron diagonals provide the continuum shear term. Keep
            // them more compliant than lattice stretch so a soft volume
            // compresses instead of behaving like a rigid tetrahedral frame.
            addEdge(u, v, denseVolume ? 0.2f * edgeCompliance : edgeCompliance);
          }
          const PhVector3f ab =
              (deformable.vertices[b] - deformable.vertices[a])
                  .cwiseProduct(scale);
          const PhVector3f ac =
              (deformable.vertices[c] - deformable.vertices[a])
                  .cwiseProduct(scale);
          const PhVector3f ad =
              (deformable.vertices[d] - deformable.vertices[a])
                  .cwiseProduct(scale);
          if (ab.cross(ac).dot(ad) < 0.0f)
            std::swap(c, d);
          const float volume = std::abs(ab.cross(ac).dot(ad)) / 6.0f;
          const float bulkModulus =
              young > 0.0f
                  ? young / (3.0f * std::max(0.02f, 1.0f - 2.0f * poisson))
                  : 0.0f;
          if (bulkModulus > 0.0f) {
            const float volumeCompliance = 36.0f * volume / bulkModulus;
            shared->mVolumeConstraints.emplace_back(a, b, c, d,
                                                    volumeCompliance);
          }
        }
        if (!valid)
          continue;
        shared->CalculateEdgeLengths();
        shared->CalculateVolumeConstraintVolumes();
        for (const auto &volume : shared->mVolumeConstraints)
          volumes.push_back({{volume.mVertex[0], volume.mVertex[1],
                              volume.mVertex[2], volume.mVertex[3]},
                             volume.mSixRestVolume,
                             volume.mCompliance,
                             0.2f * std::cbrt(volume.mSixRestVolume)});
        shared->mVolumeConstraints.clear();
      }
      const float collisionRadius = std::max(
          deformable.dimension == 3 ? 0.005f : 0.0f,
          deformable.radius + deformable.contactMargin - deformable.contactGap);
      const int iterations =
          deformable.dimension == 3 && deformable.vertices.size() >= 256 &&
                  deformable.equality != PhPhysicsDeformableEquality::None
              ? 12
          : deformable.dimension == 3 && deformable.vertices.size() >= 256 ? 6
          : deformable.dimension == 3                                      ? 20
          : deformable.dof != PhPhysicsDeformableDof::Vertex &&
                  deformable.vertices.size() >= 1024
              ? 8
              : (deformable.dof == PhPhysicsDeformableDof::Vertex ? 10 : 20);
      // Ropes and blocks are steady as they are.
      if (deformable.dimension == 2)
        steadyLinks(*shared, iterations);
      shared->Optimize();

      const JPH::ObjectLayer objectLayer = objectPairFilter.registerPolicy(
          deformable.layer & 0x7fffu, deformable.mask & 0x7fffu);
      JPH::SoftBodyCreationSettings settings(
          shared, toJoltPosition(deformable.worldTransform.position()),
          toJolt(deformable.worldTransform.rotation()), objectLayer);
      settings.mVertexRadius = collisionRadius;
      settings.mNumIterations = static_cast<JPH::uint32>(iterations);
      // Jolt has none along the edges: what there is of it slows each vertex,
      // a little. That of the vertices themselves is a rate, as Jolt's is.
      const float edgeRate =
          std::max(0.0f, deformable.edgeDamping + deformable.elasticDamping);
      const float vertexRate =
          std::max(0.0f, deformable.vertexDamping * inverseVertexMass);
      const float authoredDamping = 1.0f - std::exp(-edgeRate) + vertexRate;
      settings.mLinearDamping =
          deformable.dof == PhPhysicsDeformableDof::Vertex ||
                  deformable.dof == PhPhysicsDeformableDof::Radial
              ? authoredDamping
              : std::max(authoredDamping, 0.5f);
      if (deformable.dimension == 3 &&
          deformable.dof == PhPhysicsDeformableDof::Vertex &&
          deformable.vertices.size() < 256)
        settings.mLinearDamping = std::max(
            settings.mLinearDamping, std::min(edgeRate + vertexRate, 2.0f));
      // Jolt's triangular proxy for a 1D cable has no physical face area.
      // Tangential impulses on those faces inject torque instead of modelling
      // line friction; the explicit edge-cylinder path below handles contact.
      settings.mFriction = deformable.dimension == 1
                               ? 0.0f
                               : std::max(0.0f, deformable.friction.x());
      settings.mRestitution = 0.0f;
      // Shape recovery removes most, but not all, of the velocity loss from a
      // highly connected equality volume. Keep free fall at source scale
      // without applying the large per-vertex correction used before shape
      // matching.
      settings.mGravityFactor = deformable.dof == PhPhysicsDeformableDof::Radial
                                    ? 2.0f
                                : fallCompensatedShapeMatchedVolume ? 4.5f
                                                                    : 1.0f;
      if (deformable.dimension == 3)
        settings.mMaxLinearVelocity = 20.0f;
      // Highly connected equality constraints can report a near-zero point
      // velocity while the volume is still falling.
      settings.mAllowSleeping = !fallCompensatedShapeMatchedVolume;

      const JPH::BodyID bodyId = bodyInterface.CreateAndAddSoftBody(
          settings, JPH::EActivation::Activate);
      if (bodyId.IsInvalid())
        continue;
      float restLength = 0.0f;
      if (deformable.dimension == 1)
        for (size_t edge = 0; edge + 1 < deformable.elements.size(); edge += 2)
          restLength += (deformable.vertices[deformable.elements[edge + 1]] -
                         deformable.vertices[deformable.elements[edge]])
                            .cwiseProduct(scale)
                            .norm();
      std::vector<uint32_t> closedLoop;
      if (deformable.dimension == 1 && deformable.vertices.size() >= 3) {
        std::vector<std::vector<uint32_t>> neighbors(
            deformable.vertices.size());
        for (size_t edge = 0; edge + 1 < deformable.elements.size();
             edge += 2) {
          const uint32_t a = deformable.elements[edge];
          const uint32_t b = deformable.elements[edge + 1];
          if (a >= neighbors.size() || b >= neighbors.size()) {
            neighbors.clear();
            break;
          }
          neighbors[a].push_back(b);
          neighbors[b].push_back(a);
        }
        if (!neighbors.empty() &&
            std::ranges::none_of(neighbors, [](const auto &value) {
              return value.size() != 2;
            })) {
          closedLoop.reserve(neighbors.size());
          uint32_t previous = std::numeric_limits<uint32_t>::max();
          uint32_t current = 0;
          do {
            closedLoop.push_back(current);
            const auto &adjacent = neighbors[current];
            const uint32_t next =
                adjacent[0] != previous ? adjacent[0] : adjacent[1];
            previous = current;
            current = next;
          } while (current != closedLoop.front() &&
                   closedLoop.size() <= neighbors.size());
          if (closedLoop.size() != neighbors.size() ||
              current != closedLoop.front())
            closedLoop.clear();
        }
      }
      std::vector<JPH::Vec3> restVertices;
      float restRadius = 0.0f;
      if (shapeMatchedVolume) {
        restVertices.reserve(deformable.vertices.size());
        for (const auto &vertex : deformable.vertices)
          restVertices.push_back(toJolt(vertex.cwiseProduct(scale)));
        JPH::Vec3 restCenter = JPH::Vec3::sZero();
        for (const JPH::Vec3 &vertex : restVertices)
          restCenter += vertex;
        restCenter /= static_cast<float>(restVertices.size());
        for (const JPH::Vec3 &vertex : restVertices)
          restRadius = std::max(restRadius, (vertex - restCenter).Length());
      }
      float shapeMatchingStrength = 0.0f;
      if (deformable.dof == PhPhysicsDeformableDof::Radial)
        shapeMatchingStrength = 0.6f;
      else if (strainInterpolatedVolume)
        shapeMatchingStrength = 0.8f;
      else if (stiffInterpolatedVolume)
        shapeMatchingStrength = 0.2f;
      else if (shapeMatchedVolume)
        shapeMatchingStrength = 0.9f;
      deformablesById[deformable.deformableId] = {
          deformable.deformableId,
          deformable.nodeId,
          bodyId,
          deformable.dimension,
          deformable.equality == PhPhysicsDeformableEquality::Strain,
          deformable.dimension == 2 &&
              deformable.equality != PhPhysicsDeformableEquality::None &&
              !deformable.fixedVertices.empty(),
          collisionRadius,
          restLength,
          std::max(0.0f, deformable.friction.x()),
          fluidDampingRate,
          deformable.dimension == 1 ? deformable.elements : surfaceElements,
          std::move(closedLoop),
          std::move(pins),
          shapeMatchingStrength,
          directShapeMatchedVolume,
          std::move(restVertices),
          restRadius};
      deformablesById[deformable.deformableId].pulls = deformable.pulls;
      deformablesById[deformable.deformableId].authored = deformable.vertices;
      deformablesById[deformable.deformableId].volumes = std::move(volumes);
    }
  }

  void applyInterpolatedShapeMatching(float timestep, bool directPass) {
    if (timestep <= 0.0f)
      return;
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    for (auto &[_, record] : deformablesById) {
      if (record.shapeMatching <= 0.0f || record.restVertices.empty())
        continue;
      if (record.directShapeMatching != directPass)
        continue;
      JPH::BodyLockWrite lock(bodyLock, record.joltId);
      if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
        continue;
      auto *motion = static_cast<JPH::SoftBodyMotionProperties *>(
          lock.GetBody().GetMotionProperties());
      if (!motion || motion->GetVertices().size() != record.restVertices.size())
        continue;

      auto &vertices = motion->GetVertices();
      const auto toEigen = [](JPH::Vec3Arg value) {
        return Eigen::Vector3f(value.GetX(), value.GetY(), value.GetZ());
      };
      Eigen::Vector3f restCenter = Eigen::Vector3f::Zero();
      Eigen::Vector3f currentCenter = Eigen::Vector3f::Zero();
      for (size_t i = 0; i < vertices.size(); ++i) {
        restCenter += toEigen(record.restVertices[i]);
        currentCenter += toEigen(vertices[i].mPosition);
      }
      const float inverseCount = 1.0f / static_cast<float>(vertices.size());
      restCenter *= inverseCount;
      currentCenter *= inverseCount;

      Eigen::Matrix3f covariance = Eigen::Matrix3f::Zero();
      for (size_t i = 0; i < vertices.size(); ++i) {
        const Eigen::Vector3f rest =
            toEigen(record.restVertices[i]) - restCenter;
        const Eigen::Vector3f current =
            toEigen(vertices[i].mPosition) - currentCenter;
        covariance += rest * current.transpose();
      }
      const Eigen::JacobiSVD<Eigen::Matrix3f> svd(
          covariance, Eigen::ComputeFullU | Eigen::ComputeFullV);
      Eigen::Matrix3f correction = Eigen::Matrix3f::Identity();
      if ((svd.matrixV() * svd.matrixU().transpose()).determinant() < 0.0f)
        correction(2, 2) = -1.0f;
      const Eigen::Matrix3f rotation =
          svd.matrixV() * correction * svd.matrixU().transpose();

      if (record.directShapeMatching) {
        for (size_t i = 0; i < vertices.size(); ++i) {
          auto &vertex = vertices[i];
          if (vertex.mInvMass <= 0.0f)
            continue;
          const Eigen::Vector3f target =
              currentCenter +
              rotation * (toEigen(record.restVertices[i]) - restCenter);
          const Eigen::Vector3f position = toEigen(vertex.mPosition);
          const Eigen::Vector3f corrected =
              position + record.shapeMatching * (target - position);
          const JPH::Vec3 correctionDelta =
              JPH::Vec3(corrected.x(), corrected.y(), corrected.z()) -
              vertex.mPosition;
          vertex.mPosition += correctionDelta;
          vertex.mPreviousPosition += correctionDelta;
        }
      }

      Eigen::Vector3f centerVelocity = Eigen::Vector3f::Zero();
      for (const auto &vertex : vertices)
        centerVelocity += toEigen(vertex.mVelocity);
      centerVelocity *= inverseCount;
      if (record.directShapeMatching)
        record.preSolveCenterVelocity = JPH::Vec3(
            centerVelocity.x(), centerVelocity.y(), centerVelocity.z());
      if (record.directShapeMatching)
        record.preSolveWorldCenter =
            lock.GetBody().GetCenterOfMassTransform() *
            JPH::Vec3(currentCenter.x(), currentCenter.y(), currentCenter.z());
      Eigen::Matrix3f inertia = Eigen::Matrix3f::Zero();
      Eigen::Vector3f angularMomentum = Eigen::Vector3f::Zero();
      for (const auto &vertex : vertices) {
        const Eigen::Vector3f offset =
            toEigen(vertex.mPosition) - currentCenter;
        inertia += offset.squaredNorm() * Eigen::Matrix3f::Identity() -
                   offset * offset.transpose();
        angularMomentum +=
            offset.cross(toEigen(vertex.mVelocity) - centerVelocity);
      }
      Eigen::Vector3f angularVelocity = Eigen::Vector3f::Zero();
      if (std::abs(inertia.determinant()) > 1.0e-9f)
        angularVelocity = inertia.inverse() * angularMomentum;

      std::vector<Eigen::Vector3f> recoveryVelocities;
      recoveryVelocities.reserve(vertices.size());
      Eigen::Vector3f recoveryCenter = Eigen::Vector3f::Zero();
      for (size_t i = 0; i < vertices.size(); ++i) {
        const Eigen::Vector3f target =
            currentCenter +
            rotation * (toEigen(record.restVertices[i]) - restCenter);
        Eigen::Vector3f recovery = Eigen::Vector3f::Zero();
        if (!record.directShapeMatching)
          recovery = record.shapeMatching *
                     (target - toEigen(vertices[i].mPosition)) / timestep;
        recoveryVelocities.push_back(recovery);
        recoveryCenter += recovery;
      }
      recoveryCenter *= inverseCount;

      Eigen::Vector3f recoveryAngularMomentum = Eigen::Vector3f::Zero();
      for (size_t i = 0; i < vertices.size(); ++i) {
        const Eigen::Vector3f offset =
            toEigen(vertices[i].mPosition) - currentCenter;
        recoveryVelocities[i] -= recoveryCenter;
        recoveryAngularMomentum += offset.cross(recoveryVelocities[i]);
      }
      Eigen::Vector3f recoveryAngularVelocity = Eigen::Vector3f::Zero();
      if (std::abs(inertia.determinant()) > 1.0e-9f)
        recoveryAngularVelocity = inertia.inverse() * recoveryAngularMomentum;

      for (size_t i = 0; i < vertices.size(); ++i) {
        auto &vertex = vertices[i];
        if (vertex.mInvMass <= 0.0f)
          continue;
        const Eigen::Vector3f offset =
            toEigen(vertex.mPosition) - currentCenter;
        const Eigen::Vector3f rigidVelocity =
            centerVelocity + angularVelocity.cross(offset);
        const Eigen::Vector3f nonRigidVelocity =
            toEigen(vertex.mVelocity) - rigidVelocity;
        const Eigen::Vector3f recoveryVelocity =
            recoveryVelocities[i] - recoveryAngularVelocity.cross(offset);
        const Eigen::Vector3f velocity =
            rigidVelocity + 0.1f * nonRigidVelocity + recoveryVelocity;
        vertex.mVelocity = JPH::Vec3(velocity.x(), velocity.y(), velocity.z());
      }
    }
  }

  void stabilizeDirectShapeMatchedVolumesOnContact(float timestep) {
    if (timestep <= 0.0f)
      return;
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    for (const auto &[_, record] : deformablesById) {
      if (!record.directShapeMatching)
        continue;
      JPH::BodyLockWrite lock(bodyLock, record.joltId);
      if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
        continue;
      auto *motion = static_cast<JPH::SoftBodyMotionProperties *>(
          lock.GetBody().GetMotionProperties());
      if (!motion)
        continue;

      const JPH::Quat inverseRotation =
          lock.GetBody().GetRotation().Conjugated();
      const JPH::Vec3 gravity = inverseRotation * toJolt(desc.gravity);
      if (gravity.LengthSq() <= 1.0e-8f)
        continue;
      const JPH::Vec3 up = -gravity.Normalized();
      const JPH::RMat44 softTransform =
          lock.GetBody().GetCenterOfMassTransform();
      JPH::Vec3 supportNormal = JPH::Vec3::sZero();
      size_t supportContacts = 0;
      for (const auto &surface : staticBoxSurfaces) {
        const JPH::Quat inverseSurfaceRotation = surface.rotation.Conjugated();
        size_t contacts = 0;
        for (const auto &vertex : motion->GetVertices()) {
          const JPH::RVec3 worldPosition = softTransform * vertex.mPosition;
          const JPH::Vec3 localPosition =
              inverseSurfaceRotation *
              JPH::Vec3(worldPosition - surface.center);
          const float topDistance =
              localPosition.GetY() - surface.halfExtents.GetY();
          if (std::abs(topDistance) > record.collisionRadius + 0.03f ||
              std::abs(localPosition.GetX()) >
                  surface.halfExtents.GetX() + record.collisionRadius ||
              std::abs(localPosition.GetZ()) >
                  surface.halfExtents.GetZ() + record.collisionRadius)
            continue;
          ++contacts;
        }
        const JPH::Vec3 localNormal =
            inverseRotation * (surface.rotation * JPH::Vec3::sAxisY());
        if (contacts > supportContacts && localNormal.Dot(up) > 0.25f) {
          supportContacts = contacts;
          supportNormal = localNormal;
        }
      }
      if (supportContacts == 0)
        continue;
      supportNormal = supportNormal.Normalized();

      const JPH::Vec3 tangentGravity =
          gravity - supportNormal * gravity.Dot(supportNormal);
      if (tangentGravity.LengthSq() <= 1.0e-8f)
        continue;
      const JPH::Vec3 downhill = tangentGravity.Normalized();
      const float preSolveDownhill =
          record.preSolveCenterVelocity.Dot(downhill);
      if (preSolveDownhill < -0.01f)
        continue;

      JPH::Vec3 centerVelocity = JPH::Vec3::sZero();
      float totalMass = 0.0f;
      for (const auto &vertex : motion->GetVertices()) {
        if (vertex.mInvMass <= 0.0f)
          continue;
        const float mass = 1.0f / vertex.mInvMass;
        centerVelocity += mass * vertex.mVelocity;
        totalMass += mass;
      }
      if (totalMass <= 0.0f)
        continue;
      centerVelocity /= totalMass;
      const float currentDownhill = centerVelocity.Dot(downhill);
      const float frictionRate = 4.0f * std::max(record.contactFriction, 0.25f);
      const float retainedSpeed = std::exp(-frictionRate * timestep);
      const float maximumDownhill =
          std::sqrt(2.0f * gravity.Length() *
                    std::max(record.restRadius, record.collisionRadius));
      const float minimumDownhill =
          std::min(maximumDownhill, (std::max(0.0f, preSolveDownhill) +
                                     tangentGravity.Length() * timestep) *
                                        retainedSpeed);
      float correctedDownhill = currentDownhill;
      if (currentDownhill < minimumDownhill)
        correctedDownhill = minimumDownhill;
      else if (currentDownhill > maximumDownhill)
        correctedDownhill = maximumDownhill;
      else
        continue;
      const JPH::Vec3 correction =
          (correctedDownhill - currentDownhill) * downhill;
      for (auto &vertex : motion->GetVertices())
        if (vertex.mInvMass > 0.0f)
          vertex.mVelocity += correction;
    }
  }

  void dampDirectShapeMatchedVolumesAtStaticObstacles(float timestep) {
    constexpr float obstacleFrictionRate = 400.0f;
    constexpr float obstacleDampingDuration = 0.25f;
    if (timestep <= 0.0f)
      return;
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    for (auto &[_, record] : deformablesById) {
      if (!record.directShapeMatching)
        continue;
      JPH::BodyLockWrite lock(bodyLock, record.joltId);
      if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
        continue;
      auto *motion = static_cast<JPH::SoftBodyMotionProperties *>(
          lock.GetBody().GetMotionProperties());
      if (!motion)
        continue;

      const JPH::Quat inverseRotation =
          lock.GetBody().GetRotation().Conjugated();
      const JPH::Vec3 gravity = inverseRotation * toJolt(desc.gravity);
      if (gravity.LengthSq() <= 1.0e-8f)
        continue;
      const JPH::Vec3 up = -gravity.Normalized();
      const JPH::RMat44 softTransform =
          lock.GetBody().GetCenterOfMassTransform();
      JPH::Vec3 obstacleNormal = JPH::Vec3::sZero();
      size_t obstacleContacts = 0;
      const float margin = record.collisionRadius + 0.03f;
      for (const auto &surface : staticBoxSurfaces) {
        const JPH::Quat inverseSurfaceRotation = surface.rotation.Conjugated();
        for (uint32_t axis = 0; axis < 3; ++axis) {
          for (const float sign : {-1.0f, 1.0f}) {
            const JPH::Vec3 localFaceNormal =
                axis == 0   ? JPH::Vec3(sign, 0.0f, 0.0f)
                : axis == 1 ? JPH::Vec3(0.0f, sign, 0.0f)
                            : JPH::Vec3(0.0f, 0.0f, sign);
            const JPH::Vec3 localNormal =
                inverseRotation * (surface.rotation * localFaceNormal);
            if (std::abs(localNormal.Dot(up)) > 0.5f)
              continue;

            size_t contacts = 0;
            for (const auto &vertex : motion->GetVertices()) {
              const JPH::RVec3 worldPosition = softTransform * vertex.mPosition;
              const JPH::Vec3 localPosition =
                  inverseSurfaceRotation *
                  JPH::Vec3(worldPosition - surface.center);
              if (std::abs(localPosition[axis] -
                           sign * surface.halfExtents[axis]) > margin)
                continue;
              bool insideFace = true;
              for (uint32_t other = 0; other < 3; ++other)
                if (other != axis && std::abs(localPosition[other]) >
                                         surface.halfExtents[other] + margin) {
                  insideFace = false;
                  break;
                }
              if (insideFace)
                ++contacts;
            }
            if (contacts > obstacleContacts) {
              obstacleContacts = contacts;
              obstacleNormal = localNormal;
            }
          }
        }
      }
      if (obstacleContacts > 0) {
        record.obstacleNormal = obstacleNormal.Normalized();
        record.obstacleDampingTime = obstacleDampingDuration;
      } else if (record.obstacleDampingTime <= 0.0f) {
        continue;
      }
      obstacleNormal = record.obstacleNormal;
      record.obstacleDampingTime =
          std::max(0.0f, record.obstacleDampingTime - timestep);

      auto &vertices = motion->GetVertices();
      const auto toEigen = [](JPH::Vec3Arg value) {
        return Eigen::Vector3f(value.GetX(), value.GetY(), value.GetZ());
      };
      Eigen::Vector3f centerPosition = Eigen::Vector3f::Zero();
      Eigen::Vector3f centerVelocity = Eigen::Vector3f::Zero();
      float totalMass = 0.0f;
      for (const auto &vertex : vertices) {
        if (vertex.mInvMass <= 0.0f)
          continue;
        const float mass = 1.0f / vertex.mInvMass;
        centerPosition += mass * toEigen(vertex.mPosition);
        centerVelocity += mass * toEigen(vertex.mVelocity);
        totalMass += mass;
      }
      if (totalMass <= 0.0f)
        continue;
      centerPosition /= totalMass;
      centerVelocity /= totalMass;

      // Direct shape matching can turn a wall impulse into persistent spin.
      // Apply this only during the short obstacle-contact window; what rests
      // on a surface has its friction from
      // stabilizeDirectShapeMatchedVolumesOnContact.
      const float retained =
          std::exp(-obstacleFrictionRate *
                   std::max(record.contactFriction, 0.25f) * timestep);
      const Eigen::Vector3f lateral =
          toEigen(up.Cross(obstacleNormal).Normalized());
      const JPH::Vec3 worldLateral =
          lock.GetBody().GetRotation() *
          JPH::Vec3(lateral.x(), lateral.y(), lateral.z());
      const JPH::RVec3 currentWorldCenter =
          softTransform *
          JPH::Vec3(centerPosition.x(), centerPosition.y(), centerPosition.z());
      const float observedLateralTravel =
          JPH::Vec3(currentWorldCenter - record.preSolveWorldCenter)
              .Dot(worldLateral);
      const float expectedLateralTravel =
          record.preSolveCenterVelocity.Dot(
              JPH::Vec3(lateral.x(), lateral.y(), lateral.z())) *
          timestep * retained;
      const JPH::Vec3 localPositionCorrection =
          inverseRotation *
          ((expectedLateralTravel - observedLateralTravel) * worldLateral);
      for (auto &vertex : vertices) {
        if (vertex.mInvMass <= 0.0f)
          continue;
        vertex.mPosition += localPositionCorrection;
        vertex.mPreviousPosition += localPositionCorrection;
      }
      centerPosition += toEigen(localPositionCorrection);

      Eigen::Matrix3f inertia = Eigen::Matrix3f::Zero();
      Eigen::Vector3f angularMomentum = Eigen::Vector3f::Zero();
      for (const auto &vertex : vertices) {
        if (vertex.mInvMass <= 0.0f)
          continue;
        const float mass = 1.0f / vertex.mInvMass;
        const Eigen::Vector3f offset =
            toEigen(vertex.mPosition) - centerPosition;
        inertia += mass * (offset.squaredNorm() * Eigen::Matrix3f::Identity() -
                           offset * offset.transpose());
        angularMomentum +=
            mass * offset.cross(toEigen(vertex.mVelocity) - centerVelocity);
      }
      Eigen::Vector3f angularVelocity = Eigen::Vector3f::Zero();
      if (std::abs(inertia.determinant()) > 1.0e-9f)
        angularVelocity = inertia.inverse() * angularMomentum;

      const Eigen::Vector3f normal = toEigen(obstacleNormal);
      const Eigen::Vector3f tangentVelocity =
          centerVelocity - normal * centerVelocity.dot(normal);
      for (auto &vertex : vertices) {
        if (vertex.mInvMass <= 0.0f)
          continue;
        const Eigen::Vector3f offset =
            toEigen(vertex.mPosition) - centerPosition;
        const Eigen::Vector3f damping =
            (retained - 1.0f) *
            (tangentVelocity + angularVelocity.cross(offset));
        vertex.mVelocity += JPH::Vec3(damping.x(), damping.y(), damping.z());
      }
    }
  }

  void captureSurfaceContactState() {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (auto &[_, rigid] : bodiesById)
      if (!rigid.sphereColliders.empty() || !rigid.cylinderColliders.empty())
        rigid.previousWorldTransform =
            bodyInterface.GetWorldTransform(rigid.joltId);
  }

  void resolveSurfaceRigidContacts() {
    constexpr float correctionFraction = 0.8f;
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    for (auto &[_, deformable] : deformablesById) {
      if (!deformable.stiffPinnedSurface || deformable.elements.size() < 3)
        continue;
      bodyInterface.ActivateBody(deformable.joltId);
      JPH::BodyLockWrite softLock(bodyLock, deformable.joltId);
      if (!softLock.Succeeded() || !softLock.GetBody().IsSoftBody())
        continue;
      JPH::Body &softBody = softLock.GetBody();
      auto *motion = static_cast<JPH::SoftBodyMotionProperties *>(
          softBody.GetMotionProperties());
      if (!motion)
        continue;
      auto &vertices = motion->GetVertices();
      const JPH::RMat44 softTransform = softBody.GetCenterOfMassTransform();
      const JPH::RMat44 inverseSoft = softTransform.Inversed();
      const JPH::Quat softRotation = softBody.GetRotation();

      struct LocalCapsule {
        JPH::Vec3 segmentStart;
        JPH::Vec3 segmentEnd;
        JPH::Vec3 previousSegmentStart;
        JPH::Vec3 previousSegmentEnd;
        float radius = 0.0f;
      };
      for (auto &[__, rigid] : bodiesById) {
        if (rigid.motion != PhPhysicsBodyMotion::Dynamic ||
            (rigid.sphereColliders.empty() &&
             rigid.cylinderColliders.empty()) ||
            !objectPairFilter.ShouldCollide(
                softBody.GetObjectLayer(),
                bodyInterface.GetObjectLayer(rigid.joltId)))
          continue;

        const JPH::RMat44 rigidTransform =
            bodyInterface.GetWorldTransform(rigid.joltId);
        const JPH::Quat rigidRotation = bodyInterface.GetRotation(rigid.joltId);
        std::vector<LocalCapsule> capsules;
        capsules.reserve(rigid.sphereColliders.size() +
                         rigid.cylinderColliders.size());
        for (const auto &sphere : rigid.sphereColliders) {
          const JPH::Vec3 center =
              JPH::Vec3(inverseSoft * (rigidTransform * sphere.localPosition));
          const JPH::Vec3 previousCenter =
              JPH::Vec3(inverseSoft *
                        (rigid.previousWorldTransform * sphere.localPosition));
          capsules.push_back(
              {center, center, previousCenter, previousCenter, sphere.radius});
        }
        for (const auto &capsule : rigid.cylinderColliders) {
          const JPH::RVec3 centerWorld = rigidTransform * capsule.localPosition;
          const JPH::Vec3 axisWorld =
              (rigidRotation * capsule.localRotation) * JPH::Vec3::sAxisY();
          const JPH::Quat previousRotation =
              rigid.previousWorldTransform.GetRotation().GetQuaternion();
          const JPH::RVec3 previousCenterWorld =
              rigid.previousWorldTransform * capsule.localPosition;
          const JPH::Vec3 previousAxisWorld =
              (previousRotation * capsule.localRotation) * JPH::Vec3::sAxisY();
          capsules.push_back(
              {JPH::Vec3(inverseSoft *
                         (centerWorld - axisWorld * capsule.halfSegment)),
               JPH::Vec3(inverseSoft *
                         (centerWorld + axisWorld * capsule.halfSegment)),
               JPH::Vec3(inverseSoft *
                         (previousCenterWorld -
                          previousAxisWorld * capsule.halfSegment)),
               JPH::Vec3(inverseSoft *
                         (previousCenterWorld +
                          previousAxisWorld * capsule.halfSegment)),
               capsule.radius});
        }

        const float rigidInverseMass =
            rigid.mass > 0.0f ? 1.0f / rigid.mass : 0.0f;
        for (auto &capsule : capsules) {
          const float contactRadius =
              capsule.radius + deformable.collisionRadius;
          for (size_t element = 0; element + 2 < deformable.elements.size();
               element += 3) {
            const std::array<uint32_t, 3> indices{
                deformable.elements[element], deformable.elements[element + 1],
                deformable.elements[element + 2]};
            if (std::ranges::any_of(indices, [&](uint32_t index) {
                  return index >= vertices.size();
                }))
              continue;
            const std::array<JPH::Vec3, 3> face{vertices[indices[0]].mPosition,
                                                vertices[indices[1]].mPosition,
                                                vertices[indices[2]].mPosition};
            const std::array<JPH::Vec3, 3> previousFace{
                vertices[indices[0]].mPreviousPosition,
                vertices[indices[1]].mPreviousPosition,
                vertices[indices[2]].mPreviousPosition};
            bool overlaps = true;
            for (int coordinate = 0; coordinate < 3; ++coordinate) {
              const float capsuleMinimum =
                  std::min(capsule.segmentStart[coordinate],
                           capsule.segmentEnd[coordinate]) -
                  contactRadius;
              const float capsuleMaximum =
                  std::max(capsule.segmentStart[coordinate],
                           capsule.segmentEnd[coordinate]) +
                  contactRadius;
              const float faceMinimum =
                  std::min({face[0][coordinate], face[1][coordinate],
                            face[2][coordinate]});
              const float faceMaximum =
                  std::max({face[0][coordinate], face[1][coordinate],
                            face[2][coordinate]});
              if (capsuleMaximum < faceMinimum ||
                  capsuleMinimum > faceMaximum) {
                overlaps = false;
                break;
              }
            }
            if (!overlaps)
              continue;
            float segmentFraction = 0.0f;
            JPH::Vec3 weights;
            JPH::Vec3 segmentPoint;
            JPH::Vec3 facePoint;
            if (!closestSegmentTriangle(
                    capsule.segmentStart, capsule.segmentEnd, face,
                    segmentFraction, weights, segmentPoint, facePoint))
              continue;
            const JPH::Vec3 delta = segmentPoint - facePoint;
            const float distanceSq = delta.LengthSq();
            if (distanceSq >= contactRadius * contactRadius)
              continue;

            JPH::Vec3 localNormal = (face[1] - face[0])
                                        .Cross(face[2] - face[0])
                                        .NormalizedOr(JPH::Vec3::sAxisY());
            float previousSegmentFraction = 0.0f;
            JPH::Vec3 previousWeights;
            JPH::Vec3 previousSegmentPoint;
            JPH::Vec3 previousFacePoint;
            const bool hasPreviousClosest = closestSegmentTriangle(
                capsule.previousSegmentStart, capsule.previousSegmentEnd,
                previousFace, previousSegmentFraction, previousWeights,
                previousSegmentPoint, previousFacePoint);
            JPH::Vec3 worldNormal = softRotation * localNormal;
            const JPH::RVec3 worldFacePoint = softTransform * facePoint;
            const JPH::Vec3 localFaceVelocity =
                weights.GetX() * vertices[indices[0]].mVelocity +
                weights.GetY() * vertices[indices[1]].mVelocity +
                weights.GetZ() * vertices[indices[2]].mVelocity;
            const JPH::Vec3 worldFaceVelocity =
                softRotation * localFaceVelocity;
            const JPH::Vec3 rigidVelocity =
                bodyInterface.GetPointVelocity(rigid.joltId, worldFacePoint);
            const JPH::Vec3 relativeVelocity =
                rigidVelocity - worldFaceVelocity;
            const float normalSpeed = relativeVelocity.Dot(worldNormal);
            const float previousSide =
                hasPreviousClosest ? (previousSegmentPoint - previousFacePoint)
                                         .Dot(localNormal)
                                   : 0.0f;
            if (previousSide < -1.0e-6f ||
                (std::abs(previousSide) <= 1.0e-6f && normalSpeed > 0.0f)) {
              localNormal = -localNormal;
              worldNormal = -worldNormal;
            }

            const std::array<float, 3> barycentric{
                weights.GetX(), weights.GetY(), weights.GetZ()};
            float rawFaceInverseMass = 0.0f;
            for (int vertex = 0; vertex < 3; ++vertex)
              rawFaceInverseMass += barycentric[vertex] * barycentric[vertex] *
                                    vertices[indices[vertex]].mInvMass;
            const float faceInverseMass =
                deformable.stiffPinnedSurface && rigidInverseMass > 0.0f
                    ? std::min(rawFaceInverseMass, rigidInverseMass)
                    : rawFaceInverseMass;
            const float totalInverseMass = rigidInverseMass + faceInverseMass;
            if (totalInverseMass <= 1.0e-12f)
              continue;
            const float softResponseScale =
                rawFaceInverseMass > 1.0e-12f
                    ? faceInverseMass / rawFaceInverseMass
                    : 0.0f;
            const float correction = std::min(
                contactRadius,
                correctionFraction * (contactRadius - delta.Dot(localNormal)));
            const JPH::Vec3 localRigidCorrection =
                localNormal *
                (correction * rigidInverseMass / totalInverseMass);
            if (rigidInverseMass > 0.0f) {
              const JPH::Vec3 worldRigidCorrection =
                  softRotation * localRigidCorrection;
              bodyInterface.SetPosition(
                  rigid.joltId,
                  bodyInterface.GetPosition(rigid.joltId) +
                      worldRigidCorrection,
                  JPH::EActivation::Activate);
              capsule.segmentStart += localRigidCorrection;
              capsule.segmentEnd += localRigidCorrection;
            }
            if (faceInverseMass > 0.0f) {
              for (int vertex = 0; vertex < 3; ++vertex) {
                const JPH::Vec3 positionCorrection =
                    -localNormal * (correction * barycentric[vertex] *
                                    vertices[indices[vertex]].mInvMass *
                                    softResponseScale / totalInverseMass);
                vertices[indices[vertex]].mPosition += positionCorrection;
                vertices[indices[vertex]].mPreviousPosition +=
                    positionCorrection;
              }
            }

            const float approachingSpeed = relativeVelocity.Dot(worldNormal);
            if (approachingSpeed < 0.0f) {
              const JPH::Vec3 worldImpulse =
                  worldNormal * (-approachingSpeed / totalInverseMass);
              bodyInterface.AddImpulse(rigid.joltId, worldImpulse,
                                       worldFacePoint);
              const JPH::Vec3 localImpulse =
                  softRotation.Conjugated() * worldImpulse;
              for (int vertex = 0; vertex < 3; ++vertex)
                vertices[indices[vertex]].mVelocity -=
                    localImpulse *
                    (barycentric[vertex] * vertices[indices[vertex]].mInvMass *
                     softResponseScale);
            }
          }
        }
      }
    }
  }

  void stabilizeClosedCablePulleys() {
    if (toJolt(desc.gravity).LengthSq() > 1.0e-8f)
      return;
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (const auto &[_, deformable] : deformablesById) {
      if (deformable.dimension != 1 || deformable.restLength <= 0.0f ||
          !deformable.pins.empty())
        continue;
      struct Pulley {
        const BodyRecord *body = nullptr;
        const CylinderColliderRecord *collider = nullptr;
        JPH::RVec3 center;
      };
      std::vector<Pulley> pulleys;
      for (const auto &[__, body] : bodiesById)
        for (const auto &collider : body.cylinderColliders)
          pulleys.push_back({&body, &collider,
                             bodyInterface.GetWorldTransform(body.joltId) *
                                 collider.localPosition});
      if (pulleys.size() != 2)
        continue;

      JPH::Vec3 separation = JPH::Vec3(pulleys[1].center - pulleys[0].center);
      float distance = separation.Length();
      if (distance <= 1.0e-6f)
        continue;
      const JPH::Vec3 axis = separation / distance;
      const float effectiveRadius0 =
          pulleys[0].collider->radius + deformable.collisionRadius;
      const float effectiveRadius1 =
          pulleys[1].collider->radius + deformable.collisionRadius;
      const float maximumDistance =
          std::max(0.0f, 0.5f * (deformable.restLength -
                                 std::numbers::pi_v<float> *
                                     (effectiveRadius0 + effectiveRadius1)));
      if (distance > maximumDistance) {
        const JPH::Vec3 correction = 0.5f * (distance - maximumDistance) * axis;
        bodyInterface.SetPosition(
            pulleys[0].body->joltId,
            bodyInterface.GetPosition(pulleys[0].body->joltId) + correction,
            JPH::EActivation::Activate);
        bodyInterface.SetPosition(
            pulleys[1].body->joltId,
            bodyInterface.GetPosition(pulleys[1].body->joltId) - correction,
            JPH::EActivation::Activate);
        distance = maximumDistance;
      }
      if (distance < maximumDistance - 0.05f)
        continue;
      JPH::Vec3 firstVelocity =
          bodyInterface.GetLinearVelocity(pulleys[0].body->joltId);
      JPH::Vec3 secondVelocity =
          bodyInterface.GetLinearVelocity(pulleys[1].body->joltId);
      const float firstSpeed = firstVelocity.Dot(axis);
      const float secondSpeed = secondVelocity.Dot(axis);
      firstVelocity -= axis * firstSpeed;
      secondVelocity -= axis * secondSpeed;
      bodyInterface.SetLinearVelocity(pulleys[0].body->joltId, firstVelocity);
      bodyInterface.SetLinearVelocity(pulleys[1].body->joltId, secondVelocity);

      struct Hinge {
        const JointConstraintRecord *joint = nullptr;
        const JointVelocityDrive *drive = nullptr;
      };
      std::array<Hinge, 2> hinges;
      for (size_t i = 0; i < pulleys.size(); ++i) {
        for (const auto &[__, joint] : jointConstraintsById)
          if (joint.type == PhPhysicsJointType::Hinge &&
              joint.child == pulleys[i].body->joltId) {
            hinges[i].joint = &joint;
            break;
          }
        if (!hinges[i].joint)
          continue;
        const auto drive =
            std::ranges::find_if(jointVelocityDrives, [&](const auto &value) {
              return !value.linear && value.child == pulleys[i].body->joltId;
            });
        if (drive != jointVelocityDrives.end())
          hinges[i].drive = &*drive;
      }
      if (!hinges[0].joint || !hinges[1].joint)
        continue;

      const int driven = hinges[0].drive ? 0 : (hinges[1].drive ? 1 : -1);
      if (driven < 0)
        continue;
      const int follower = 1 - driven;
      const JPH::Vec3 drivenParentVelocity =
          bodyInterface.GetAngularVelocity(hinges[driven].joint->parent);
      const float drivenSpeed = hinges[driven].drive->target;
      bodyInterface.SetAngularVelocity(
          hinges[driven].joint->child,
          drivenParentVelocity + hinges[driven].joint->axis * drivenSpeed);

      auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
      JPH::BodyLockWrite cableLock(bodyLock, deformable.joltId);
      if (!cableLock.Succeeded() || !cableLock.GetBody().IsSoftBody())
        continue;
      auto *motion = static_cast<JPH::SoftBodyMotionProperties *>(
          cableLock.GetBody().GetMotionProperties());
      if (!motion)
        continue;
      auto &vertices = motion->GetVertices();
      const auto &loop = deformable.closedLoop;
      if (loop.size() != vertices.size())
        continue;

      const JPH::RMat44 cableTransform =
          cableLock.GetBody().GetCenterOfMassTransform();
      const JPH::Quat cableRotation = cableLock.GetBody().GetRotation();
      const auto contactKinematics = [&](int pulleyIndex) {
        size_t closest = 0;
        float closestDistanceSq = FLT_MAX;
        for (size_t i = 0; i < loop.size(); ++i) {
          const JPH::RVec3 world = cableTransform * vertices[loop[i]].mPosition;
          JPH::Vec3 radial = JPH::Vec3(world - pulleys[pulleyIndex].center);
          radial -= hinges[pulleyIndex].joint->axis *
                    radial.Dot(hinges[pulleyIndex].joint->axis);
          if (radial.LengthSq() < closestDistanceSq) {
            closest = i;
            closestDistanceSq = radial.LengthSq();
          }
        }
        const uint32_t vertex = loop[closest];
        const uint32_t before = loop[(closest + loop.size() - 1) % loop.size()];
        const uint32_t after = loop[(closest + 1) % loop.size()];
        const JPH::Vec3 localTangent =
            (vertices[after].mPosition - vertices[before].mPosition)
                .NormalizedOr(JPH::Vec3::sAxisX());
        const JPH::Vec3 worldTangent = cableRotation * localTangent;
        const JPH::RVec3 world = cableTransform * vertices[vertex].mPosition;
        JPH::Vec3 radial = JPH::Vec3(world - pulleys[pulleyIndex].center);
        radial -= hinges[pulleyIndex].joint->axis *
                  radial.Dot(hinges[pulleyIndex].joint->axis);
        const float speedPerRadian =
            hinges[pulleyIndex].joint->axis.Cross(radial).Dot(worldTangent);
        return speedPerRadian;
      };

      const float drivenSpeedPerRadian = contactKinematics(driven);
      if (std::abs(drivenSpeedPerRadian) <= 1.0e-6f)
        continue;
      const float drivenDirection = drivenSpeedPerRadian < 0.0f ? -1.0f : 1.0f;
      const float drivenRadius =
          pulleys[driven].collider->radius + deformable.collisionRadius;
      const float beltSpeed = drivenSpeed * drivenDirection * drivenRadius;
      for (size_t i = 0; i < loop.size(); ++i) {
        const uint32_t vertex = loop[i];
        const uint32_t before = loop[(i + loop.size() - 1) % loop.size()];
        const uint32_t after = loop[(i + 1) % loop.size()];
        const JPH::Vec3 tangent =
            (vertices[after].mPosition - vertices[before].mPosition)
                .NormalizedOr(JPH::Vec3::sAxisX());
        vertices[vertex].mVelocity +=
            tangent * (beltSpeed - vertices[vertex].mVelocity.Dot(tangent));
      }

      const float followerSpeedPerRadian = contactKinematics(follower);
      if (std::abs(followerSpeedPerRadian) <= 1.0e-6f)
        continue;
      const float followerDirection =
          followerSpeedPerRadian < 0.0f ? -1.0f : 1.0f;
      const float followerRadius =
          pulleys[follower].collider->radius + deformable.collisionRadius;
      const JPH::Vec3 followerParentVelocity =
          bodyInterface.GetAngularVelocity(hinges[follower].joint->parent);
      const float followerSpeed =
          beltSpeed / (followerDirection * followerRadius);
      bodyInterface.SetAngularVelocity(hinges[follower].joint->child,
                                       followerParentVelocity +
                                           hinges[follower].joint->axis *
                                               followerSpeed);
    }
  }

  void resolveCableCylinderContacts() {
    struct WorldCylinder {
      JPH::RVec3 segmentStart;
      JPH::RVec3 segmentEnd;
      float radius = 0.0f;
      JPH::ObjectLayer objectLayer = 0;
    };

    std::vector<WorldCylinder> cylinders;
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    for (const auto &[_, record] : bodiesById) {
      if (record.cylinderColliders.empty())
        continue;
      JPH::BodyLockRead lock(bodyLock, record.joltId);
      if (!lock.Succeeded())
        continue;
      const JPH::Body &body = lock.GetBody();
      const JPH::RMat44 transform = body.GetWorldTransform();
      for (const auto &collider : record.cylinderColliders) {
        const JPH::RVec3 center = transform * collider.localPosition;
        const JPH::Vec3 axis =
            (body.GetRotation() * collider.localRotation) * JPH::Vec3::sAxisY();
        cylinders.push_back({center - axis * collider.halfSegment,
                             center + axis * collider.halfSegment,
                             collider.radius, body.GetObjectLayer()});
      }
    }
    if (cylinders.empty())
      return;

    const auto closestSegmentParameters = [](JPH::Vec3Arg a0, JPH::Vec3Arg a1,
                                             JPH::Vec3Arg b0, JPH::Vec3Arg b1) {
      const JPH::Vec3 a = a1 - a0;
      const JPH::Vec3 b = b1 - b0;
      const JPH::Vec3 offset = a0 - b0;
      const float aa = a.Dot(a);
      const float bb = b.Dot(b);
      const float ab = a.Dot(b);
      const float ao = a.Dot(offset);
      const float bo = b.Dot(offset);
      float first = 0.0f;
      float second = 0.0f;
      if (aa <= 1.0e-12f) {
        second = bb > 1.0e-12f ? std::clamp(bo / bb, 0.0f, 1.0f) : 0.0f;
      } else if (bb <= 1.0e-12f) {
        first = std::clamp(-ao / aa, 0.0f, 1.0f);
      } else {
        const float denominator = aa * bb - ab * ab;
        if (std::abs(denominator) > 1.0e-12f)
          first = std::clamp((ab * bo - ao * bb) / denominator, 0.0f, 1.0f);
        second = (ab * first + bo) / bb;
        if (second < 0.0f) {
          second = 0.0f;
          first = std::clamp(-ao / aa, 0.0f, 1.0f);
        } else if (second > 1.0f) {
          second = 1.0f;
          first = std::clamp((ab - ao) / aa, 0.0f, 1.0f);
        }
      }
      return std::pair{first, second};
    };

    for (const auto &[_, record] : deformablesById) {
      if (record.dimension != 1 || record.elements.size() < 2)
        continue;
      physics.GetBodyInterfaceNoLock().ActivateBody(record.joltId);
      JPH::BodyLockWrite lock(bodyLock, record.joltId);
      if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
        continue;
      JPH::Body &body = lock.GetBody();
      auto *motion = static_cast<JPH::SoftBodyMotionProperties *>(
          body.GetMotionProperties());
      if (!motion)
        continue;
      auto &vertices = motion->GetVertices();
      const JPH::RMat44 inverse = body.GetCenterOfMassTransform().Inversed();
      for (const auto &cylinder : cylinders) {
        if (!objectPairFilter.ShouldCollide(body.GetObjectLayer(),
                                            cylinder.objectLayer))
          continue;
        const JPH::Vec3 segmentStart =
            JPH::Vec3(inverse * cylinder.segmentStart);
        const JPH::Vec3 segmentEnd = JPH::Vec3(inverse * cylinder.segmentEnd);
        const float contactRadius = cylinder.radius + record.collisionRadius;
        for (size_t edge = 0; edge + 1 < record.elements.size(); edge += 2) {
          const uint32_t firstIndex = record.elements[edge];
          const uint32_t secondIndex = record.elements[edge + 1];
          if (firstIndex >= vertices.size() || secondIndex >= vertices.size())
            continue;
          auto &firstVertex = vertices[firstIndex];
          auto &secondVertex = vertices[secondIndex];
          const auto [edgeFraction, cylinderFraction] =
              closestSegmentParameters(firstVertex.mPosition,
                                       secondVertex.mPosition, segmentStart,
                                       segmentEnd);
          const JPH::Vec3 edgePoint =
              firstVertex.mPosition +
              edgeFraction * (secondVertex.mPosition - firstVertex.mPosition);
          const JPH::Vec3 cylinderPoint =
              segmentStart + cylinderFraction * (segmentEnd - segmentStart);
          JPH::Vec3 delta = edgePoint - cylinderPoint;
          const float distanceSq = delta.LengthSq();
          if (distanceSq >= contactRadius * contactRadius)
            continue;

          const float distance = std::sqrt(distanceSq);
          JPH::Vec3 normal;
          if (distance > 1.0e-6f) {
            normal = delta / distance;
          } else {
            const JPH::Vec3 axis =
                (segmentEnd - segmentStart).NormalizedOr(JPH::Vec3::sAxisY());
            normal = edgePoint - 0.5f * (segmentStart + segmentEnd);
            normal -= axis * normal.Dot(axis);
            normal = normal.NormalizedOr(axis.GetNormalizedPerpendicular());
          }

          const float firstWeight = 1.0f - edgeFraction;
          const float secondWeight = edgeFraction;
          const float denominator =
              firstWeight * firstWeight * firstVertex.mInvMass +
              secondWeight * secondWeight * secondVertex.mInvMass;
          if (denominator <= 1.0e-12f)
            continue;
          const JPH::Vec3 correction =
              normal * ((contactRadius - distance) / denominator);
          const JPH::Vec3 firstCorrection =
              correction * (firstWeight * firstVertex.mInvMass);
          const JPH::Vec3 secondCorrection =
              correction * (secondWeight * secondVertex.mInvMass);
          firstVertex.mPosition += firstCorrection;
          firstVertex.mPreviousPosition += firstCorrection;
          secondVertex.mPosition += secondCorrection;
          secondVertex.mPreviousPosition += secondCorrection;

          const JPH::Vec3 edgeVelocity = firstWeight * firstVertex.mVelocity +
                                         secondWeight * secondVertex.mVelocity;
          const float inwardSpeed = edgeVelocity.Dot(normal);
          if (inwardSpeed < 0.0f) {
            const JPH::Vec3 velocityCorrection =
                normal * (-inwardSpeed / denominator);
            firstVertex.mVelocity +=
                velocityCorrection * (firstWeight * firstVertex.mInvMass);
            secondVertex.mVelocity +=
                velocityCorrection * (secondWeight * secondVertex.mInvMass);
          }
        }
      }
    }
  }

  // Keeps as much in each element of a volume as there is at rest, by what its
  // compliance allows. ⚠️ Not left to Jolt, which goes by how much that is
  // whichever way round the element is: one that was turned inside out is
  // pushed further that way, and the whole of it flies apart.
  void keepVolumes(float timestep) {
    constexpr float leastShare = 0.15f;
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    const float perStep = 1.0f / (timestep * timestep);
    for (const auto &[_, record] : deformablesById) {
      if (record.volumes.empty())
        continue;
      JPH::BodyLockWrite lock(bodyLock, record.joltId);
      if (!lock.Succeeded() || !lock.GetBody().IsSoftBody() ||
          !lock.GetBody().IsActive())
        continue;
      auto *motion = static_cast<JPH::SoftBodyMotionProperties *>(
          lock.GetBody().GetMotionProperties());
      auto &vertices = motion->GetVertices();
      for (JPH::uint sweep = 0; sweep < motion->GetNumIterations(); ++sweep)
        for (const DeformableRecord::Volume &volume : record.volumes) {
          auto &a = vertices[volume.of[0]], &b = vertices[volume.of[1]],
               &c = vertices[volume.of[2]], &d = vertices[volume.of[3]];
          const JPH::Vec3 ab = b.mPosition - a.mPosition,
                          ac = c.mPosition - a.mPosition,
                          ad = d.mPosition - a.mPosition;
          const float six = ab.Cross(ac).Dot(ad);
          // However soft it is, it is not squeezed to nothing.
          const bool isFlat = six < leastShare * volume.sixAtRest;
          const float lacks =
              (isFlat ? leastShare : 1.0f) * volume.sixAtRest - six;
          const JPH::Vec3 toB = ac.Cross(ad), toC = ad.Cross(ab),
                          toD = ab.Cross(ac), toA = -(toB + toC + toD);
          const float weight =
              a.mInvMass * toA.LengthSq() + b.mInvMass * toB.LengthSq() +
              c.mInvMass * toC.LengthSq() + d.mInvMass * toD.LengthSq() +
              (isFlat ? 0.0f : volume.compliance * perStep);
          if (weight <= 1.0e-20f)
            continue;
          const auto move = [&](auto &vertex, const JPH::Vec3 &way) {
            JPH::Vec3 by = way * (lacks / weight * vertex.mInvMass);
            // Nearly flat, the way its volume grows says far too much.
            if (const float length = by.Length(); length > volume.farthest)
              by *= volume.farthest / length;
            vertex.mPosition += by;
            vertex.mVelocity += by / timestep;
          };
          move(a, toA);
          move(b, toB);
          move(c, toC);
          move(d, toD);
        }
    }
  }

  void stabilizeVolumetricDeformablesOnPlane(float timestep) {
    constexpr float groundedFrictionRate = 100.0f;
    if (planeSurfaces.empty() || timestep <= 0.0f)
      return;
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    for (const auto &[_, record] : deformablesById) {
      if (record.dimension != 3 || record.contactFriction <= 0.0f)
        continue;
      JPH::BodyLockWrite lock(bodyLock, record.joltId);
      if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
        continue;
      auto *motion = static_cast<JPH::SoftBodyMotionProperties *>(
          lock.GetBody().GetMotionProperties());
      if (!motion || motion->GetVertices().size() >= 256)
        continue;

      const JPH::RMat44 transform = lock.GetBody().GetCenterOfMassTransform();
      const JPH::RMat44 inverse = transform.Inversed();
      const JPH::Quat inverseRotation =
          lock.GetBody().GetRotation().Conjugated();
      JPH::Vec3 supportNormal = JPH::Vec3::sAxisY();
      size_t supportContacts = 0;
      for (const auto &plane : planeSurfaces) {
        const JPH::Vec3 localPoint = JPH::Vec3(inverse * plane.point);
        const JPH::Vec3 localNormal = inverseRotation * plane.normal;
        size_t contacts = 0;
        for (const auto &vertex : motion->GetVertices())
          if ((vertex.mPosition - localPoint).Dot(localNormal) <=
              record.collisionRadius + 0.01f)
            ++contacts;
        if (contacts > supportContacts) {
          supportContacts = contacts;
          supportNormal = localNormal;
        }
      }
      if (supportContacts == 0)
        continue;

      JPH::Vec3 centerVelocity = JPH::Vec3::sZero();
      float totalMass = 0.0f;
      for (const auto &vertex : motion->GetVertices()) {
        if (vertex.mInvMass <= 0.0f)
          continue;
        const float mass = 1.0f / vertex.mInvMass;
        centerVelocity += mass * vertex.mVelocity;
        totalMass += mass;
      }
      if (totalMass <= 0.0f)
        continue;
      centerVelocity /= totalMass;
      const JPH::Vec3 tangentVelocity =
          centerVelocity - supportNormal * centerVelocity.Dot(supportNormal);
      const JPH::Vec3 velocityDelta =
          (std::exp(-groundedFrictionRate * record.contactFriction * timestep) -
           1.0f) *
          tangentVelocity;
      for (auto &vertex : motion->GetVertices())
        if (vertex.mInvMass > 0.0f)
          vertex.mVelocity += velocityDelta;
    }
  }

  // Opposing strain-constrained faces form a clamp. Preserve their static
  // friction when Jolt's soft-rigid solver sees only separate vertex hits.
  void stabilizeBoxesInDeformableGrips(float timestep) {
    if (timestep <= 0.0f)
      return;
    const bool hasStrainGrip =
        std::ranges::any_of(deformablesById, [](const auto &entry) {
          const auto &deformable = entry.second;
          return deformable.dimension == 3 && deformable.strainEquality &&
                 deformable.contactFriction > 0.0f;
        });
    if (!hasStrainGrip)
      return;
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    const JPH::Vec3 gravity = toJolt(desc.gravity);
    const JPH::Vec3 gravityDirection =
        gravity.NormalizedOr(JPH::Vec3::sAxisY());
    for (const auto &[_, rigid] : bodiesById) {
      if (rigid.motion != PhPhysicsBodyMotion::Dynamic ||
          rigid.boxColliders.empty())
        continue;

      JPH::RVec3 rigidPosition;
      JPH::Quat rigidRotation;
      bodyInterface.GetPositionAndRotation(rigid.joltId, rigidPosition,
                                           rigidRotation);
      JPH::Vec3 gripNormal = JPH::Vec3::sZero();
      size_t gripContacts = 0;
      float maximumFriction = 0.0f;
      for (const auto &box : rigid.boxColliders) {
        std::array<std::array<size_t, 2>, 3> sideContacts{};
        const JPH::RVec3 boxCenter =
            rigidPosition + rigidRotation * box.localPosition;
        const JPH::Quat boxRotation = rigidRotation * box.localRotation;
        const JPH::Quat inverseBoxRotation = boxRotation.Conjugated();
        for (const auto &[__, deformable] : deformablesById) {
          if (deformable.dimension != 3 || !deformable.strainEquality ||
              deformable.contactFriction <= 0.0f)
            continue;
          JPH::BodyLockRead lock(bodyLock, deformable.joltId);
          if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
            continue;
          const auto *motion =
              static_cast<const JPH::SoftBodyMotionProperties *>(
                  lock.GetBody().GetMotionProperties());
          if (!motion)
            continue;
          const JPH::RMat44 softTransform =
              lock.GetBody().GetCenterOfMassTransform();
          const float margin = deformable.collisionRadius + 0.03f;
          for (const auto &vertex : motion->GetVertices()) {
            const JPH::RVec3 worldPosition = softTransform * vertex.mPosition;
            const JPH::Vec3 localPosition =
                inverseBoxRotation * JPH::Vec3(worldPosition - boxCenter);
            for (uint32_t axis = 0; axis < 3; ++axis) {
              if (std::abs(std::abs(localPosition[axis]) -
                           box.halfExtents[axis]) > margin)
                continue;
              bool insideFace = true;
              for (uint32_t other = 0; other < 3; ++other)
                if (other != axis && std::abs(localPosition[other]) >
                                         box.halfExtents[other] + margin) {
                  insideFace = false;
                  break;
                }
              if (!insideFace)
                continue;
              const size_t side = localPosition[axis] < 0.0f ? 0 : 1;
              ++sideContacts[axis][side];
              maximumFriction =
                  std::max(maximumFriction, deformable.contactFriction);
            }
          }
        }
        for (int axis = 0; axis < 3; ++axis) {
          const size_t opposingContacts =
              std::min(sideContacts[axis][0], sideContacts[axis][1]);
          if (opposingContacts <= gripContacts)
            continue;
          const JPH::Vec3 localAxis = axis == 0   ? JPH::Vec3::sAxisX()
                                      : axis == 1 ? JPH::Vec3::sAxisY()
                                                  : JPH::Vec3::sAxisZ();
          gripContacts = opposingContacts;
          gripNormal = boxRotation * localAxis;
        }
      }
      if (gripContacts == 0)
        continue;
      if (std::abs(gripNormal.Dot(gravityDirection)) > 0.9f)
        continue;

      JPH::Vec3 linearVelocity;
      JPH::Vec3 angularVelocity;
      bodyInterface.GetLinearAndAngularVelocity(rigid.joltId, linearVelocity,
                                                angularVelocity);
      const float retained = std::exp(-400.0f * maximumFriction * timestep);
      const JPH::Vec3 normalVelocity =
          gripNormal * linearVelocity.Dot(gripNormal);
      linearVelocity =
          normalVelocity + retained * (linearVelocity - normalVelocity);
      angularVelocity *= retained;
      bodyInterface.SetLinearAndAngularVelocity(rigid.joltId, linearVelocity,
                                                angularVelocity);
      bodyInterface.ActivateBody(rigid.joltId);
    }
  }

  void applyDeformableFluidDrag(float timestep) {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    for (const auto &[_, record] : deformablesById) {
      if (record.fluidDampingRate <= 0.0f)
        continue;
      bodyInterface.ActivateBody(record.joltId);
      JPH::BodyLockWrite lock(bodyLock, record.joltId);
      if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
        continue;
      auto *motion = static_cast<JPH::SoftBodyMotionProperties *>(
          lock.GetBody().GetMotionProperties());
      if (!motion)
        continue;
      // A vertex's velocity is all of it, and not beside the body's.
      const JPH::Vec3 localFluid = lock.GetBody().GetRotation().Conjugated() *
                                   toJolt(desc.fluidVelocity);
      const float retained = std::exp(-record.fluidDampingRate * timestep);
      for (auto &vertex : motion->GetVertices())
        if (vertex.mInvMass > 0.0f)
          vertex.mVelocity =
              localFluid + (vertex.mVelocity - localFluid) * retained;
    }
  }

  void applyDeformablePins() {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    for (const auto &[_, record] : deformablesById) {
      if (record.pins.empty())
        continue;
      std::vector<std::pair<JPH::RVec3, JPH::Vec3>> targets;
      targets.reserve(record.pins.size());
      for (const auto &pin : record.pins) {
        const JPH::RVec3 world =
            bodyInterface.GetWorldTransform(pin.body) * pin.localAnchor;
        targets.emplace_back(world,
                             bodyInterface.GetPointVelocity(pin.body, world));
      }
      bodyInterface.ActivateBody(record.joltId);
      JPH::BodyLockWrite lock(bodyLock, record.joltId);
      if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
        continue;
      auto *motion = static_cast<JPH::SoftBodyMotionProperties *>(
          lock.GetBody().GetMotionProperties());
      if (!motion)
        continue;
      auto &vertices = motion->GetVertices();
      const JPH::RMat44 inverse =
          lock.GetBody().GetCenterOfMassTransform().Inversed();
      const JPH::Quat inverseRotation =
          lock.GetBody().GetRotation().Conjugated();
      for (size_t i = 0; i < record.pins.size(); ++i) {
        const auto &pin = record.pins[i];
        if (pin.vertex >= vertices.size())
          continue;
        const auto &[world, velocity] = targets[i];
        auto &vertex = vertices[pin.vertex];
        vertex.mPreviousPosition = vertex.mPosition;
        vertex.mPosition = JPH::Vec3(inverse * world);
        vertex.mVelocity = inverseRotation * velocity;
      }
    }
  }

  void applyDeformableWind(float timestep) {
    if (desc.fluidDensity <= 0.0f || desc.fluidVelocity.squaredNorm() <= 0.0f)
      return;
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    for (const auto &[_, record] : deformablesById) {
      bodyInterface.ActivateBody(record.joltId);
      JPH::BodyLockWrite lock(bodyLock, record.joltId);
      if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
        continue;
      auto *motion = static_cast<JPH::SoftBodyMotionProperties *>(
          lock.GetBody().GetMotionProperties());
      if (!motion)
        continue;
      auto &vertices = motion->GetVertices();
      const JPH::Vec3 localWind = lock.GetBody().GetRotation().Conjugated() *
                                  toJolt(desc.fluidVelocity);
      for (size_t i = 0; i + 2 < record.elements.size(); i += 3) {
        const uint32_t a = record.elements[i];
        const uint32_t b = record.elements[i + 1];
        const uint32_t c = record.elements[i + 2];
        if (a >= vertices.size() || b >= vertices.size() ||
            c >= vertices.size())
          continue;
        const JPH::Vec3 relativeVelocity =
            localWind - (vertices[a].mVelocity + vertices[b].mVelocity +
                         vertices[c].mVelocity) /
                            3.0f;
        const float speed = relativeVelocity.Length();
        if (speed <= 1.0e-5f)
          continue;
        const JPH::Vec3 areaNormal =
            0.5f * (vertices[b].mPosition - vertices[a].mPosition)
                       .Cross(vertices[c].mPosition - vertices[a].mPosition);
        const float projectedArea =
            std::abs(areaNormal.Dot(relativeVelocity)) / speed;
        const JPH::Vec3 force =
            0.5f * desc.fluidDensity * projectedArea * speed * relativeVelocity;
        for (uint32_t vertex : {a, b, c}) {
          if (vertices[vertex].mInvMass <= 0.0f)
            continue;
          JPH::Vec3 deltaVelocity =
              force * (vertices[vertex].mInvMass * timestep / 3.0f);
          const float maximumDelta = 0.25f * speed;
          if (deltaVelocity.LengthSq() > maximumDelta * maximumDelta)
            deltaVelocity = deltaVelocity.Normalized() * maximumDelta;
          vertices[vertex].mVelocity += deltaVelocity;
        }
      }
    }
  }

  void recordContact(JPH::BodyID bodyA, JPH::BodyID bodyB,
                     const JPH::ContactManifold &manifold, bool publishEvent) {
    auto itA = bodyIdsByJolt.find(bodyA);
    auto itB = bodyIdsByJolt.find(bodyB);
    if (itA == bodyIdsByJolt.end() || itB == bodyIdsByJolt.end())
      return;

    auto recordA = bodiesById.find(itA->second);
    auto recordB = bodiesById.find(itB->second);
    if (recordA == bodiesById.end() || recordB == bodiesById.end())
      return;

    std::lock_guard lock(contactMutex);
    const JPH::Vec3 gravity = toJolt(desc.gravity);
    if (gravity.LengthSq() > 1.0e-8f) {
      const JPH::Vec3 up = -gravity.Normalized();
      const float supportA = (-manifold.mWorldSpaceNormal).Dot(up);
      const float supportB = manifold.mWorldSpaceNormal.Dot(up);
      if (supportA > 0.995f &&
          recordB->second.motion != PhPhysicsBodyMotion::Dynamic)
        recordA->second.directStaticUpSupportAlignment =
            std::max(recordA->second.directStaticUpSupportAlignment, supportA);
      if (supportB > 0.995f &&
          recordA->second.motion != PhPhysicsBodyMotion::Dynamic)
        recordB->second.directStaticUpSupportAlignment =
            std::max(recordB->second.directStaticUpSupportAlignment, supportB);
    }
    PhPhysicsContactEvent event;
    event.bodyA = recordA->second.bodyId;
    event.bodyB = recordB->second.bodyId;
    event.colliderA = recordA->second.colliderId;
    event.colliderB = recordB->second.colliderId;
    event.normal = toPh(manifold.mWorldSpaceNormal);
    event.penetration = std::max(0.0f, manifold.mPenetrationDepth);
    if (manifold.mRelativeContactPointsOn1.size() > 0)
      event.point = toPh(manifold.GetWorldSpaceContactPointOn1(0));
    tactileContacts.push_back(event);
    if (publishEvent)
      contactEvents.push_back(std::move(event));

    // Record contacts of adhesion-driven bodies so the step can pull them
    // together. The manifold normal points from shape A toward shape B.
    if (!adhesionForceByBody.empty()) {
      const JPH::RVec3 point = manifold.mRelativeContactPointsOn1.size() > 0
                                   ? manifold.GetWorldSpaceContactPointOn1(0)
                                   : JPH::RVec3::sZero();
      if (adhesionForceByBody.count(recordA->second.bodyId))
        adhesionContactsByBody[recordA->second.bodyId].push_back(
            {recordB->second.bodyId, manifold.mWorldSpaceNormal, point});
      if (adhesionForceByBody.count(recordB->second.bodyId))
        adhesionContactsByBody[recordB->second.bodyId].push_back(
            {recordA->second.bodyId, -manifold.mWorldSpaceNormal, point});
    }
  }

  // Jolt does not tell what its contacts came to: it is worked out for the two
  // alone, from how they come at each other.
  void recordHit(const JPH::Body &bodyA, const JPH::Body &bodyB,
                 const JPH::ContactManifold &manifold,
                 const JPH::ContactSettings &settings) {
    const auto tells = [&](const JPH::Body &body) {
      const auto id = bodyIdsByJolt.find(body.GetID());
      if (id == bodyIdsByJolt.end())
        return false;
      const auto record = bodiesById.find(id->second);
      return record != bodiesById.end() && record->second.fluidDesc.tellHits;
    };
    if (settings.mIsSensor || (!tells(bodyA) && !tells(bodyB)))
      return;
    // What is still ahead of them is not met yet, or not as fast.
    float share = 1.0f;
    if (const float ahead = -manifold.mPenetrationDepth;
        ahead > 0.0f && !manifold.mRelativeContactPointsOn1.empty()) {
      const JPH::RVec3 point = manifold.GetWorldSpaceContactPointOn1(0);
      const float speed =
          (bodyA.GetPointVelocity(point) - bodyB.GetPointVelocity(point))
              .Dot(manifold.mWorldSpaceNormal) *
          timestep;
      if (!(speed > ahead))
        return;
      share = 1.0f - ahead / speed;
    }
    JPH::CollisionEstimationResult estimate;
    JPH::EstimateCollisionResponse(bodyA, bodyB, manifold, estimate,
                                   settings.mCombinedFriction,
                                   settings.mCombinedRestitution);
    Struck hit{.one = bodyA.GetID(),
               .two = bodyB.GetID(),
               .normal = toPh(manifold.mWorldSpaceNormal)};
    for (JPH::uint i = 0; i < estimate.mContactImpulse.size(); ++i) {
      const float impulse = estimate.mContactImpulse[i] * share;
      if (!(impulse > 0.0f))
        continue;
      hit.whole += impulse;
      hit.points.emplace_back(toPh(manifold.GetWorldSpaceContactPointOn1(i)),
                              impulse);
    }
    if (hit.points.empty())
      return;
    std::lock_guard lock(contactMutex);
    struck.push_back(std::move(hit));
  }

  // Each manifold was worked out as if it stopped the two alone: between two of
  // several shapes, together they do no more than the one that does the most.
  void takeHits() {
    if (struck.empty())
      return;
    std::unordered_map<uint64_t, std::pair<float, float>> of; // most, all
    for (const Struck &hit : struck) {
      auto &[most, all] = of[bodyPairKey(hit.one, hit.two)];
      most = std::max(most, hit.whole);
      all += hit.whole;
    }
    for (const Struck &hit : struck) {
      const auto &[most, all] = of[bodyPairKey(hit.one, hit.two)];
      const std::string &one = bodyIdsByJolt[hit.one];
      const std::string &two = bodyIdsByJolt[hit.two];
      const bool isOne = bodiesById[one].fluidDesc.tellHits;
      const bool isTwo = bodiesById[two].fluidDesc.tellHits;
      for (const auto &[point, impulse] : hit.points) {
        const PhVector3f on = hit.normal * (impulse * most / all);
        if (isOne)
          hits.add(one, two, point, on * -1.0f);
        if (isTwo)
          hits.add(two, one, point, on);
      }
    }
    struck.clear();
  }

  void configureContactResponse(const JPH::Body &bodyA, const JPH::Body &bodyB,
                                const JPH::ContactManifold &manifold,
                                JPH::ContactSettings &settings) const {
    constexpr float faceInverseInertiaScale = 4.0f;
    constexpr float edgeInverseInertiaScale = 24.0f;
    const auto recordFor = [&](const JPH::Body &body) -> const BodyRecord * {
      const auto idIt = bodyIdsByJolt.find(body.GetID());
      if (idIt == bodyIdsByJolt.end())
        return nullptr;
      const auto recordIt = bodiesById.find(idIt->second);
      return recordIt != bodiesById.end() ? &recordIt->second : nullptr;
    };
    const auto scaleFor = [&](const JPH::Body &body) {
      const auto *record = recordFor(body);
      if (!record || !record->thin)
        return 1.0f;
      const JPH::Vec3 broadFaceNormal = body.GetRotation() * record->thinAxis;
      const float faceAlignment =
          std::abs(broadFaceNormal.Dot(manifold.mWorldSpaceNormal));
      return faceAlignment > 0.995f ? faceInverseInertiaScale
                                    : edgeInverseInertiaScale;
    };
    settings.mInvInertiaScale1 = scaleFor(bodyA);
    settings.mInvInertiaScale2 = scaleFor(bodyB);

    const auto colliderFor = [&](const JPH::Body &body,
                                 const JPH::SubShapeID &subShape) {
      const JPH::PhysicsMaterial *material =
          body.GetShape()->GetMaterial(subShape);
      const auto colliderIt = colliderDescsByJolt.find(material);
      return colliderIt != colliderDescsByJolt.end()
                 ? &colliderIt->second
                 : static_cast<const PhPhysicsColliderDesc *>(nullptr);
    };
    const auto surfaceAt = [](const JPH::Body &body,
                              const PhPhysicsColliderDesc *collider,
                              JPH::RVec3Arg point) {
      if (!collider)
        return JPH::Vec3::sZero();
      const JPH::Quat rotation =
          body.GetRotation() * toJolt(collider->localTransform.rotation());
      const JPH::RVec3 origin = body.GetWorldTransform() *
                                toJolt(collider->localTransform.position());
      const JPH::Vec3 linear =
          rotation * toJolt(collider->surfaceLinearVelocity);
      const JPH::Vec3 angular =
          rotation * toJolt(collider->surfaceAngularVelocity);
      return linear + angular.Cross(JPH::Vec3(point - origin));
    };
    const JPH::RVec3 contactPoint =
        manifold.mRelativeContactPointsOn1.empty()
            ? bodyA.GetCenterOfMassPosition()
            : manifold.GetWorldSpaceContactPointOn1(0);
    const JPH::Vec3 surfaceA = surfaceAt(
        bodyA, colliderFor(bodyA, manifold.mSubShapeID1), contactPoint);
    const JPH::Vec3 surfaceB = surfaceAt(
        bodyB, colliderFor(bodyB, manifold.mSubShapeID2), contactPoint);
    settings.mRelativeLinearSurfaceVelocity = surfaceB - surfaceA;

    const auto materialFor = [&](const JPH::Body &body,
                                 const JPH::SubShapeID &subShape) {
      const JPH::PhysicsMaterial *material =
          body.GetShape()->GetMaterial(subShape);
      auto materialIt = materialDescsByJolt.find(material);
      return materialIt != materialDescsByJolt.end()
                 ? &materialIt->second
                 : static_cast<const PhPhysicsMaterialDesc *>(nullptr);
    };
    const auto *materialA = materialFor(bodyA, manifold.mSubShapeID1);
    const auto *materialB = materialFor(bodyB, manifold.mSubShapeID2);
    const float frictionA =
        materialA ? materialA->friction : bodyA.GetFriction();
    const float frictionB =
        materialB ? materialB->friction : bodyB.GetFriction();
    const float restitutionA =
        materialA ? materialA->restitution : bodyA.GetRestitution();
    const float restitutionB =
        materialB ? materialB->restitution : bodyB.GetRestitution();
    const int contactDimensionsA = materialA ? materialA->contactDimensions : 3;
    const int contactDimensionsB = materialB ? materialB->contactDimensions : 3;
    settings.mCombinedFriction =
        std::max(contactDimensionsA, contactDimensionsB) >= 3
            ? phPhysicsCombineMaterialValue(frictionA, frictionB, 10.0f)
            : 0.0f;
    settings.mCombinedRestitution =
        phPhysicsCombineMaterialValue(restitutionA, restitutionB, 1.0f);
  }

  void resetContactSupport() {
    for (auto &[_, record] : bodiesById)
      record.directStaticUpSupportAlignment = 0.0f;
  }

  void allowSleepingNearPlane() {
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    for (const auto &[_, record] : bodiesById) {
      if (!record.thin)
        continue;
      JPH::BodyLockWrite lock(bodyLock, record.joltId);
      if (!lock.Succeeded())
        continue;
      JPH::Body &body = lock.GetBody();
      const JPH::Vec3 broadFaceNormal = body.GetRotation() * record.thinAxis;
      bool allowSleeping = false;
      if (!record.sleepEnabled) {
        if (body.GetAllowSleeping())
          body.SetAllowSleeping(false);
        continue;
      }
      for (const auto &plane : planeSurfaces) {
        const float distance =
            JPH::Vec3(body.GetPosition() - plane.point).Dot(plane.normal);
        const float alignment = std::abs(broadFaceNormal.Dot(plane.normal));
        if (distance >= -0.002f &&
            distance <= record.characteristicRadius + 0.002f &&
            alignment > 0.98f) {
          allowSleeping = true;
          break;
        }
      }
      if (body.GetAllowSleeping() != allowSleeping)
        body.SetAllowSleeping(allowSleeping);
    }
  }

  void removeSmallSeparatingVelocity() {
    const JPH::Vec3 gravity = toJolt(desc.gravity);
    if (gravity.LengthSq() <= 1.0e-8f)
      return;
    const JPH::Vec3 up = -gravity.Normalized();
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (const auto &[_, record] : bodiesById) {
      if (!record.thin || record.directStaticUpSupportAlignment <= 0.995f ||
          !bodyInterface.IsActive(record.joltId))
        continue;
      JPH::Vec3 velocity;
      JPH::Vec3 angularVelocity;
      bodyInterface.GetLinearAndAngularVelocity(record.joltId, velocity,
                                                angularVelocity);
      const float upwardSpeed = velocity.Dot(up);
      if (upwardSpeed <= 0.02f || upwardSpeed >= 0.2f)
        continue;
      velocity -= (upwardSpeed - 0.02f) * up;
      bodyInterface.SetLinearAndAngularVelocity(record.joltId, velocity,
                                                angularVelocity);
    }
  }

  // Points on an ellipsoid's surface, dense enough that the hull of them reads
  // as smooth at contact scale.
  static JPH::Array<JPH::Vec3> ellipsoidHull(const PhVector3f &halfExtents) {
    constexpr int cRings = 8;
    constexpr int cSegments = 16;
    const float rx = positive(halfExtents.x(), 0.001f);
    const float ry = positive(halfExtents.y(), 0.001f);
    const float rz = positive(halfExtents.z(), 0.001f);
    JPH::Array<JPH::Vec3> points;
    points.reserve(cRings * cSegments + 2);
    points.push_back(JPH::Vec3(0.0f, ry, 0.0f));
    points.push_back(JPH::Vec3(0.0f, -ry, 0.0f));
    for (int ring = 1; ring < cRings; ++ring) {
      const float phi =
          std::numbers::pi_v<float> * static_cast<float>(ring) / cRings;
      const float y = std::cos(phi);
      const float r = std::sin(phi);
      for (int seg = 0; seg < cSegments; ++seg) {
        const float theta = 2.0f * std::numbers::pi_v<float> *
                            static_cast<float>(seg) / cSegments;
        points.push_back(JPH::Vec3(rx * r * std::cos(theta), ry * y,
                                   rz * r * std::sin(theta)));
      }
    }
    return points;
  }

  static JPH::Array<JPH::Vec3>
  meshPoints(const std::shared_ptr<const PhMesh3d> &mesh) {
    JPH::Array<JPH::Vec3> points;
    if (!mesh || !mesh->isValid())
      return points;
    const auto *vertices =
        reinterpret_cast<const PhMesh3d::Vertex *>(mesh->vertexData().data());
    points.reserve(mesh->vertexCount());
    for (uint32_t i = 0; i < mesh->vertexCount(); ++i)
      points.push_back(JPH::Vec3(vertices[i].position.x(),
                                 vertices[i].position.y(),
                                 vertices[i].position.z()));
    return points;
  }

  static bool meshTriangles(const std::shared_ptr<const PhMesh3d> &mesh,
                            JPH::VertexList &outVertices,
                            JPH::IndexedTriangleList &outTriangles) {
    if (!mesh || !mesh->isValid() || mesh->indexCount() < 3 ||
        mesh->topology() != PhMesh3d::Topology::Triangles)
      return false;
    const auto *vertices =
        reinterpret_cast<const PhMesh3d::Vertex *>(mesh->vertexData().data());
    for (uint32_t i = 0; i < mesh->vertexCount(); ++i)
      outVertices.push_back(JPH::Float3(vertices[i].position.x(),
                                        vertices[i].position.y(),
                                        vertices[i].position.z()));
    const auto *indices =
        reinterpret_cast<const uint32_t *>(mesh->indexData().data());
    for (uint32_t i = 0; i + 2 < mesh->indexCount(); i += 3)
      outTriangles.push_back(
          JPH::IndexedTriangle(indices[i], indices[i + 1], indices[i + 2]));
    return !outTriangles.empty();
  }

  JPH::RefConst<JPH::Shape>
  createPrimitiveShape(const PhCollisionShapeDesc &desc,
                       const JPH::PhysicsMaterial *material) {
    JPH::Shape::ShapeResult result;
    switch (desc.type) {
    case PhCollisionShapeType::Box: {
      const PhVector3f halfExtents{positive(desc.halfExtents.x(), 0.001f),
                                   positive(desc.halfExtents.y(), 0.001f),
                                   positive(desc.halfExtents.z(), 0.001f)};
      const float convexRadius =
          std::min({halfExtents.x(), halfExtents.y(), halfExtents.z()}) * 0.1f;
      JPH::BoxShapeSettings settings(toJolt(halfExtents), convexRadius,
                                     material);
      result = settings.Create();
      break;
    }
    case PhCollisionShapeType::Sphere: {
      JPH::SphereShapeSettings settings(positive(desc.radius, 0.001f),
                                        material);
      result = settings.Create();
      break;
    }
    case PhCollisionShapeType::Capsule: {
      const float radius = positive(desc.radius, 0.001f);
      const float halfCylinder = std::max(0.0f, desc.height * 0.5f - radius);
      JPH::CapsuleShapeSettings settings(halfCylinder, radius, material);
      result = settings.Create();
      break;
    }
    case PhCollisionShapeType::Cylinder: {
      const float halfHeight = positive(desc.height, 0.001f) * 0.5f;
      const float radius = positive(desc.radius, 0.001f);
      const float convexRadius = std::min(halfHeight, radius) * 0.1f;
      JPH::CylinderShapeSettings settings(halfHeight, radius, convexRadius,
                                          material);
      result = settings.Create();
      break;
    }
    case PhCollisionShapeType::Ellipsoid: {
      // Jolt has no ellipsoid, and a sphere cannot be scaled unevenly. A convex
      // hull sampled over the surface is close enough for contact purposes.
      result = JPH::ConvexHullShapeSettings(ellipsoidHull(desc.halfExtents),
                                            0.0f, material)
                   .Create();
      break;
    }
    case PhCollisionShapeType::Plane: {
      // An infinite half-space, matching what a physics plane means. The
      // half-extent only bounds how far Jolt considers it for broad phase.
      result =
          JPH::PlaneShapeSettings(JPH::Plane(JPH::Vec3(0.0f, 1.0f, 0.0f), 0.0f),
                                  material, cPlaneHalfExtent)
              .Create();
      break;
    }
    case PhCollisionShapeType::ConvexHull: {
      // Takes long to make: what breaks tells of the same ones again, in other
      // bodies.
      if (const auto made = hulls.find({desc.mesh, material});
          made != hulls.end())
        return made->second;
      auto points = meshPoints(desc.mesh);
      if (points.empty())
        return {};
      result = JPH::ConvexHullShapeSettings(points, 0.0f, material).Create();
      if (result.IsValid())
        hulls.emplace(std::pair(desc.mesh, material), result.Get());
      break;
    }
    case PhCollisionShapeType::TriangleMesh: {
      // Only static geometry can be a triangle mesh in Jolt; a dynamic body
      // built from one falls back to its convex hull below.
      JPH::VertexList vertices;
      JPH::IndexedTriangleList triangles;
      if (!meshTriangles(desc.mesh, vertices, triangles))
        return {};
      JPH::PhysicsMaterialList materials;
      if (material)
        materials.push_back(material);
      result = JPH::MeshShapeSettings(vertices, triangles, std::move(materials))
                   .Create();
      break;
    }
    case PhCollisionShapeType::HeightField: {
      if (!desc.heights)
        return {};
      // Jolt's has as many corners one way as the other. Where a longer one
      // goes on, there is nothing to meet.
      const PhHeightField &ground = *desc.heights;
      const uint32_t side = std::max({ground.columns, ground.rows, 4u});
      JPH::HeightFieldShapeSettings settings;
      settings.mSampleCount = side;
      settings.mHeightSamples.resize(
          size_t{side} * side,
          JPH::HeightFieldShapeConstants::cNoCollisionValue);
      for (uint32_t row = 0; row < ground.rows; ++row)
        std::copy_n(&ground.values[size_t{row} * ground.columns],
                    ground.columns,
                    &settings.mHeightSamples[size_t{row} * side]);
      settings.mOffset = {-ground.half.x(), 0.0f, -ground.half.y()};
      settings.mScale = {2.0f * ground.half.x() / float(ground.columns - 1),
                         1.0f, 2.0f * ground.half.y() / float(ground.rows - 1)};
      if (material)
        settings.mMaterials.push_back(material);
      result = settings.Create();
      break;
    }
    }
    return result.IsValid() ? result.Get() : JPH::RefConst<JPH::Shape>();
  }

  JPH::RefConst<JPH::Shape>
  createBodyShape(const std::vector<PhPhysicsColliderDesc> &colliders,
                  PhPhysicsBodyMotion motion, std::string &primaryColliderId,
                  bool &sensor) {
    std::vector<std::pair<PhPhysicsColliderDesc, JPH::RefConst<JPH::Shape>>>
        shapes;
    for (const auto &collider : colliders) {
      auto shapeIt = shapesById.find(collider.shapeId);
      if (shapeIt == shapesById.end())
        continue;
      if (shapeIt->second.type == PhCollisionShapeType::HeightField &&
          motion == PhPhysicsBodyMotion::Dynamic)
        continue;
      const auto materialIt =
          joltMaterialsByColliderId.find(collider.colliderId);
      const JPH::PhysicsMaterial *material =
          materialIt != joltMaterialsByColliderId.end()
              ? materialIt->second.GetPtr()
              : nullptr;
      auto shape = createPrimitiveShape(shapeIt->second, material);
      if (!shape)
        continue;
      shapes.emplace_back(collider, shape);
      sensor = sensor || collider.trigger;
      if (primaryColliderId.empty()) {
        primaryColliderId = collider.colliderId;
      }
    }

    if (shapes.empty())
      return {};

    if (shapes.size() == 1) {
      const auto &collider = shapes.front().first;
      auto shape = shapes.front().second;
      if (isIdentityLike(collider.localTransform))
        return shape;

      JPH::RotatedTranslatedShapeSettings settings(
          toJolt(collider.localTransform.position()),
          toJolt(collider.localTransform.rotation()), shape.GetPtr());
      auto result = settings.Create();
      return result.IsValid() ? result.Get() : JPH::RefConst<JPH::Shape>();
    }

    JPH::StaticCompoundShapeSettings compound;
    for (const auto &[collider, shape] : shapes) {
      compound.AddShape(toJolt(collider.localTransform.position()),
                        toJolt(collider.localTransform.rotation()),
                        shape.GetPtr());
    }
    auto result = compound.Create();
    return result.IsValid() ? result.Get() : JPH::RefConst<JPH::Shape>();
  }

  void buildMaps(const PhPhysicsSceneSnapshot &snapshot) {
    desc = snapshot.world;
    tactileSensors = snapshot.tactileSensors;
    denseVolumetricDeformable =
        std::ranges::any_of(snapshot.deformables, [](const auto &deformable) {
          return deformable.dimension == 3 && deformable.vertices.size() >= 256;
        });
    shapesById.clear();
    materialsById.clear();
    materialDescsByJolt.clear();
    colliderDescsByJolt.clear();
    collidersByBodyId.clear();
    planeSurfaces.clear();
    staticBoxSurfaces.clear();

    std::unordered_set<const PhMesh3d *> meshes;
    for (const auto &shape : snapshot.shapes) {
      shapesById[shape.shapeId] = shape;
      meshes.insert(shape.mesh.get());
    }
    std::erase_if(hulls, [&](const auto &hull) {
      return !meshes.contains(hull.first.first.get());
    });
    for (const auto &material : snapshot.materials)
      materialsById[material.materialId] = material;
    std::unordered_map<std::string, JPH::RefConst<JPH::PhysicsMaterial>>
        nextJoltMaterials;
    for (const auto &collider : snapshot.colliders) {
      JPH::RefConst<JPH::PhysicsMaterial> joltMaterial;
      auto existing = joltMaterialsByColliderId.find(collider.colliderId);
      if (existing != joltMaterialsByColliderId.end())
        joltMaterial = existing->second;
      else
        joltMaterial = new JPH::PhysicsMaterialSimple(collider.colliderId,
                                                      JPH::Color::sGrey);
      if (const auto material = materialsById.find(collider.materialId);
          material != materialsById.end())
        materialDescsByJolt[joltMaterial.GetPtr()] = material->second;
      colliderDescsByJolt[joltMaterial.GetPtr()] = collider;
      nextJoltMaterials[collider.colliderId] = std::move(joltMaterial);
    }
    joltMaterialsByColliderId = std::move(nextJoltMaterials);
    for (const auto &collider : snapshot.colliders)
      collidersByBodyId[collider.bodyId].push_back(collider);
    for (const auto &body : snapshot.bodies) {
      if (body.motion != PhPhysicsBodyMotion::Static)
        continue;
      const auto colliders = collidersByBodyId.find(body.bodyId);
      if (colliders == collidersByBodyId.end())
        continue;
      for (const auto &collider : colliders->second) {
        const auto shape = shapesById.find(collider.shapeId);
        if (shape == shapesById.end())
          continue;
        const PhTransformf world =
            body.worldTransform * collider.localTransform;
        if (shape->second.type == PhCollisionShapeType::Plane) {
          planeSurfaces.push_back(
              {toJoltPosition(world.position()),
               toJolt(world.rotation() * PhVector3f::UnitY())});
        } else if (shape->second.type == PhCollisionShapeType::Box) {
          staticBoxSurfaces.push_back({toJoltPosition(world.position()),
                                       toJolt(world.rotation()),
                                       toJolt(shape->second.halfExtents)});
        }
      }
    }
  }

  // The shapes whose ground is another than the one that is met now.
  std::unordered_set<std::string>
  changedGrounds(const PhPhysicsSceneSnapshot &snapshot) const {
    std::unordered_set<std::string> changed;
    for (const auto &shape : snapshot.shapes) {
      const auto held = shapesById.find(shape.shapeId);
      if (held != shapesById.end() && held->second.heights != shape.heights)
        changed.insert(shape.shapeId);
    }
    return changed;
  }

  // What a body collides with, whatever it is called.
  uint64_t
  shapeKeyOf(const std::vector<PhPhysicsColliderDesc> &colliders) const {
    PhHash::Stream stream;
    for (const auto &collider : colliders) {
      const auto &rotation = collider.localTransform.rotation();
      stream << collider.localTransform.position() << rotation.w()
             << rotation.x() << rotation.y() << rotation.z();
      if (const auto found = shapesById.find(collider.shapeId);
          found != shapesById.end()) {
        const PhCollisionShapeDesc &shape = found->second;
        stream << static_cast<int>(shape.type) << shape.halfExtents
               << shape.radius << shape.height
               << static_cast<const void *>(shape.mesh.get())
               << phPhysicsGroundKey(shape);
      }
    }
    return stream.value();
  }

  // One of another size is another world, begun from the scene.
  bool hasGround(const std::vector<PhPhysicsColliderDesc> &colliders) const {
    return std::ranges::any_of(colliders, [&](const auto &collider) {
      const auto shape = shapesById.find(collider.shapeId);
      return shape != shapesById.end() &&
             shape->second.type == PhCollisionShapeType::HeightField;
    });
  }

  // With the centre of mass where the body has its own.
  static JPH::RefConst<JPH::Shape> centred(JPH::RefConst<JPH::Shape> shape,
                                           const PhPhysicsBodyDesc &body) {
    if (body.motion != PhPhysicsBodyMotion::Dynamic || !hasOwnInertia(body))
      return shape;
    const JPH::Vec3 centerOffset =
        toJolt(body.centerOfMass) - shape->GetCenterOfMass();
    if (centerOffset.LengthSq() > 1.0e-12f) {
      auto offsetResult =
          JPH::OffsetCenterOfMassShapeSettings(centerOffset, shape.GetPtr())
              .Create();
      if (offsetResult.IsValid())
        shape = offsetResult.Get();
    }
    return shape;
  }

  static bool isThin(const JPH::Shape &shape) {
    const JPH::Vec3 size = shape.GetLocalBounds().GetSize();
    return size.ReduceMin() < size.ReduceMax() * 0.02f;
  }

  // The bodies whose shapes are others than they were, or on a ground in
  // `grounds`, have them from now on; all else stays as it is, and what is near
  // wakes up. False when the world is to be built anew for one.
  bool changeShapes(const PhPhysicsSceneSnapshot &snapshot,
                    const std::unordered_set<std::string> &grounds) {
    std::optional<std::unordered_set<std::string_view>> held;
    bool isAny = false;
    for (const auto &body : snapshot.bodies) {
      const auto record = bodiesById.find(body.bodyId);
      const auto colliders = collidersByBodyId.find(body.bodyId);
      if (record == bodiesById.end() || colliders == collidersByBodyId.end())
        continue;
      const uint64_t key = shapeKeyOf(colliders->second);
      const bool isSame = key == record->second.shapeKey;
      if (isSame &&
          (grounds.empty() ||
           std::ranges::none_of(colliders->second, [&](const auto &collider) {
             return grounds.contains(collider.shapeId);
           })))
        continue;
      if (!isSame) {
        if (!held)
          held = heldBodies(snapshot);
        if (held->contains(body.bodyId) || hasGround(colliders->second))
          return false;
      }
      if (!changeShape(record->second, body, colliders->second))
        return false;
      record->second.shapeKey = key;
      isAny = true;
    }
    if (isAny)
      bodyChanges.take(snapshot);
    return true;
  }

  bool changeShape(BodyRecord &record, const PhPhysicsBodyDesc &body,
                   const std::vector<PhPhysicsColliderDesc> &colliders) {
    std::string primary;
    bool sensor = false;
    JPH::RefConst<JPH::Shape> shape =
        createBodyShape(colliders, body.motion, primary, sensor);
    if (!shape)
      return false;
    shape = centred(std::move(shape), body);
    const bool isDynamic = record.motion == PhPhysicsBodyMotion::Dynamic;
    // How it rests and is damped goes by that.
    if (isDynamic && isThin(*shape) != record.thin)
      return false;

    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    const JPH::BodyID id = record.joltId;
    JPH::AABox around =
        bodyInterface.GetTransformedShape(id).GetWorldSpaceBounds();
    bodyInterface.SetShape(id, shape, false, JPH::EActivation::DontActivate);
    if (isDynamic && !hasOwnInertia(body)) {
      JPH::MassProperties mass = shape->GetMassProperties();
      mass.ScaleToMass(record.mass);
      JPH::BodyLockWrite lock(physics.GetBodyLockInterfaceNoLock(), id);
      if (auto *motion =
              lock.Succeeded() ? lock.GetBody().GetMotionProperties() : nullptr)
        motion->SetMassProperties(motion->GetAllowedDOFs(), mass);
    }
    noteShape(record, *shape, colliders);
    around.Encapsulate(
        bodyInterface.GetTransformedShape(id).GetWorldSpaceBounds());
    around.ExpandBy(JPH::Vec3::sReplicate(0.1f));
    bodyInterface.ActivateBodiesInAABox(around, {}, {});
    return true;
  }

  // What is known of a body by its shape.
  void noteShape(BodyRecord &record, const JPH::Shape &shape,
                 const std::vector<PhPhysicsColliderDesc> &colliders) const {
    if (record.motion == PhPhysicsBodyMotion::Dynamic) {
      const JPH::Vec3 size = shape.GetLocalBounds().GetSize();
      record.fluidSemiaxes = 0.5f * toPh(size);
      record.displacedVolume =
          4.0f / 3.0f * std::numbers::pi_v<float> * record.fluidSemiaxes.x() *
          record.fluidSemiaxes.y() * record.fluidSemiaxes.z();
      record.characteristicRadius = 0.5f * size.ReduceMax();
      record.thin = isThin(shape);
      if (size.ReduceMin() == size.GetX())
        record.thinAxis = JPH::Vec3::sAxisX();
      else if (size.ReduceMin() == size.GetY())
        record.thinAxis = JPH::Vec3::sAxisY();
      else
        record.thinAxis = JPH::Vec3::sAxisZ();
    }
    record.sphereColliders.clear();
    record.boxColliders.clear();
    record.cylinderColliders.clear();
    for (const auto &collider : colliders) {
      const auto shapeIt = shapesById.find(collider.shapeId);
      if (collider.trigger || shapeIt == shapesById.end())
        continue;
      if (shapeIt->second.type == PhCollisionShapeType::Sphere) {
        record.sphereColliders.push_back(
            {toJolt(collider.localTransform.position()),
             positive(shapeIt->second.radius, 0.001f)});
        continue;
      }
      if (shapeIt->second.type == PhCollisionShapeType::Box) {
        record.boxColliders.push_back(
            {toJolt(collider.localTransform.position()),
             toJolt(collider.localTransform.rotation()),
             toJolt(shapeIt->second.halfExtents)});
        continue;
      }
      if (shapeIt->second.type != PhCollisionShapeType::Capsule &&
          shapeIt->second.type != PhCollisionShapeType::Cylinder)
        continue;
      const float radius = positive(shapeIt->second.radius, 0.001f);
      const float halfSegment =
          shapeIt->second.type == PhCollisionShapeType::Cylinder
              ? positive(shapeIt->second.height, 0.001f) * 0.5f
              : std::max(0.0f, shapeIt->second.height * 0.5f - radius);
      record.cylinderColliders.push_back(
          {toJolt(collider.localTransform.position()),
           toJolt(collider.localTransform.rotation()), radius, halfSegment});
    }
  }

  // Which record is each body's in the snapshot.
  void matchBodies(const PhPhysicsSceneSnapshot &snapshot) {
    bodies.clear();
    for (const auto &body : snapshot.bodies) {
      const auto record = bodiesById.find(body.bodyId);
      bodies.push_back(record != bodiesById.end() ? &record->second : nullptr);
    }
  }

  void addBody(const PhPhysicsBodyDesc &body) {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    auto colliderIt = collidersByBodyId.find(body.bodyId);

    std::string primaryColliderId;
    bool sensor = false;
    JPH::RefConst<JPH::Shape> shape =
        colliderIt != collidersByBodyId.end()
            ? createBodyShape(colliderIt->second, body.motion,
                              primaryColliderId, sensor)
            : JPH::RefConst<JPH::Shape>();
    // A body with no collider geometry -- MJCF's implicit worldbody, or any
    // body kept purely as a joint/tendon mount -- still has to exist, or
    // every joint attached to it is silently dropped and whatever hangs off
    // it free-falls. Give it a non-colliding placeholder shape instead of
    // skipping the body outright.
    if (!shape)
      shape = new JPH::EmptyShape();
    uint32_t layer = 0;
    uint32_t mask = 0;
    if (colliderIt != collidersByBodyId.end())
      for (const auto &collider : colliderIt->second) {
        layer |= collider.layer & 0x7fffu;
        mask |= collider.mask & 0x7fffu;
      }
    const JPH::ObjectLayer objectLayer =
        objectPairFilter.registerPolicy(layer, mask);
    const bool hasExplicitInertia = hasOwnInertia(body);
    shape = centred(std::move(shape), body);
    const bool thin = isThin(*shape);

    uint8_t allowedBits = static_cast<uint8_t>(JPH::EAllowedDOFs::All);
    const auto lockDof = [&](PhPhysicsLockFlag flag, JPH::EAllowedDOFs dof) {
      if (phPhysicsHasLock(body.lockFlags, flag))
        allowedBits &= ~static_cast<uint8_t>(dof);
    };
    lockDof(PhPhysicsLockFlag::PositionX, JPH::EAllowedDOFs::TranslationX);
    lockDof(PhPhysicsLockFlag::PositionY, JPH::EAllowedDOFs::TranslationY);
    lockDof(PhPhysicsLockFlag::PositionZ, JPH::EAllowedDOFs::TranslationZ);
    lockDof(PhPhysicsLockFlag::RotationX, JPH::EAllowedDOFs::RotationX);
    lockDof(PhPhysicsLockFlag::RotationY, JPH::EAllowedDOFs::RotationY);
    lockDof(PhPhysicsLockFlag::RotationZ, JPH::EAllowedDOFs::RotationZ);
    const auto allowedDofs = static_cast<JPH::EAllowedDOFs>(allowedBits);
    const PhPhysicsBodyMotion effectiveMotion =
        body.motion == PhPhysicsBodyMotion::Dynamic && allowedBits == 0
            ? PhPhysicsBodyMotion::Static
            : body.motion;

    JPH::BodyCreationSettings settings(
        shape.GetPtr(), toJoltPosition(body.worldTransform.position()),
        toJolt(body.worldTransform.rotation()), toJolt(effectiveMotion),
        objectLayer);
    PhVector3f linearVelocity = body.linearVelocity;
    PhVector3f angularVelocity = body.angularVelocity;
    if (phPhysicsHasLock(body.lockFlags, PhPhysicsLockFlag::PositionX))
      linearVelocity.x() = 0.0f;
    if (phPhysicsHasLock(body.lockFlags, PhPhysicsLockFlag::PositionY))
      linearVelocity.y() = 0.0f;
    if (phPhysicsHasLock(body.lockFlags, PhPhysicsLockFlag::PositionZ))
      linearVelocity.z() = 0.0f;
    if (phPhysicsHasLock(body.lockFlags, PhPhysicsLockFlag::RotationX))
      angularVelocity.x() = 0.0f;
    if (phPhysicsHasLock(body.lockFlags, PhPhysicsLockFlag::RotationY))
      angularVelocity.y() = 0.0f;
    if (phPhysicsHasLock(body.lockFlags, PhPhysicsLockFlag::RotationZ))
      angularVelocity.z() = 0.0f;
    settings.mLinearVelocity = toJolt(linearVelocity);
    settings.mAngularVelocity = toJolt(angularVelocity);
    settings.mIsSensor = sensor;
    settings.mMotionQuality = body.continuousCollision
                                  ? JPH::EMotionQuality::LinearCast
                                  : JPH::EMotionQuality::Discrete;
    if (effectiveMotion == PhPhysicsBodyMotion::Dynamic)
      settings.mAllowedDOFs = allowedDofs;
    settings.mGravityFactor = body.gravityScale;
    settings.mLinearDamping = std::max(0.0f, body.linearDamping);
    settings.mAngularDamping = std::max(0.0f, body.angularDamping);
    settings.mAllowSleeping = body.sleepEnabled;
    if (body.motion == PhPhysicsBodyMotion::Dynamic && thin) {
      settings.mAllowSleeping = false;
      if (body.fluidModel == PhPhysicsFluidModel::Drag) {
        settings.mLinearDamping = std::max(settings.mLinearDamping, 0.05f);
        settings.mAngularDamping = std::max(settings.mAngularDamping, 0.5f);
      }
    }

    if (!primaryColliderId.empty()) {
      auto materialIt =
          materialsById.find(colliderIt->second.front().materialId);
      if (materialIt != materialsById.end()) {
        settings.mFriction = materialIt->second.friction;
        settings.mRestitution = materialIt->second.restitution;
      }
    }

    if (effectiveMotion != PhPhysicsBodyMotion::Static) {
      settings.mMassPropertiesOverride.mMass = positive(body.mass, 0.001f);
      if (effectiveMotion == PhPhysicsBodyMotion::Dynamic &&
          hasExplicitInertia) {
        settings.mOverrideMassProperties =
            JPH::EOverrideMassProperties::MassAndInertiaProvided;
        const JPH::Mat44 rotation =
            JPH::Mat44::sRotation(toJolt(body.inertiaRotation));
        settings.mMassPropertiesOverride.mInertia =
            rotation * JPH::Mat44::sScale(toJolt(body.inertiaDiagonal)) *
            rotation.Inversed3x3();
      } else {
        settings.mOverrideMassProperties =
            JPH::EOverrideMassProperties::CalculateInertia;
      }
    }

    const auto activation = effectiveMotion == PhPhysicsBodyMotion::Static
                                ? JPH::EActivation::DontActivate
                                : JPH::EActivation::Activate;
    const auto joltId = bodyInterface.CreateAndAddBody(settings, activation);
    if (joltId.IsInvalid())
      return;

    BodyRecord record;
    record.bodyId = body.bodyId;
    record.nodeId = body.nodeId;
    record.colliderId = primaryColliderId;
    record.motion = effectiveMotion;
    record.sleepEnabled = body.sleepEnabled;
    record.fluidDesc = body;
    record.mass = effectiveMotion == PhPhysicsBodyMotion::Dynamic
                      ? positive(body.mass, 0.001f)
                      : 0.0f;
    static const std::vector<PhPhysicsColliderDesc> kNone;
    const auto &colliders =
        colliderIt != collidersByBodyId.end() ? colliderIt->second : kNone;
    noteShape(record, *shape, colliders);
    record.shapeKey = shapeKeyOf(colliders);
    record.previousWorldTransform = bodyInterface.GetWorldTransform(joltId);
    record.joltId = joltId;
    bodyIdsByJolt[joltId] = body.bodyId;
    bodiesById[body.bodyId] = std::move(record);
  }

  // Out of the world, and what it touched wakes up.
  void removeBody(const std::string &bodyId) {
    const auto found = bodiesById.find(bodyId);
    if (found == bodiesById.end())
      return;
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    const JPH::BodyID id = found->second.joltId;
    JPH::AABox around =
        bodyInterface.GetTransformedShape(id).GetWorldSpaceBounds();
    around.ExpandBy(JPH::Vec3::sReplicate(0.05f));
    bodyInterface.RemoveBody(id);
    bodyInterface.DestroyBody(id);
    bodyIdsByJolt.erase(id);
    bodiesById.erase(found);
    bodyInterface.ActivateBodiesInAABox(around, {}, {});
  }

  // Where only bodies came or went that nothing goes by, the rest goes on as it
  // is.
  bool changeBodies(const PhPhysicsSceneSnapshot &snapshot) {
    const auto change = bodyChanges.since(snapshot);
    if (!change)
      return false;
    for (const std::string &id : change->gone)
      removeBody(id);
    buildMaps(snapshot);
    for (const size_t i : change->come)
      addBody(snapshot.bodies[i]);
    topology = topologyOf(snapshot);
    bodyChanges.take(snapshot);
    return true;
  }

  void rebuildFromSnapshot(const PhPhysicsSceneSnapshot &snapshot) {
    const auto soft = softStates();
    clearConstraints();
    clearBodies();
    buildMaps(snapshot);
    topology = topologyOf(snapshot);
    structure = snapshot.structure;
    bodyChanges.take(snapshot);
    physics.SetGravity(toJolt(desc.gravity));
    objectPairFilter.setMode(desc.collisionFilterMode);
    objectPairFilter.reset();

    for (const auto &body : snapshot.bodies)
      addBody(body);

    createDeformables(snapshot);
    restoreSoft(soft);
    createConstraints(snapshot);
    createTendons(snapshot);
    createJointCouplings(snapshot);
    captureAdhesion(snapshot);
    applyJointActuators(snapshot);
    configureSpatialTendonActuators(snapshot);
    configureSliderCrankActuators(snapshot);
    physics.OptimizeBroadPhase();
    matchBodies(snapshot);
  }

  void applyPulls(float timestep) {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (const auto &[_, record] : bodiesById) {
      if (record.motion != PhPhysicsBodyMotion::Dynamic ||
          !record.fluidDesc.pull.isAny())
        continue;
      const PhVector3f pulled = phPhysicsPulled(
          record.fluidDesc.pull,
          toPh(bodyInterface.GetLinearVelocity(record.joltId)), timestep);
      const PhVector3f turned = phPhysicsPulled(
          record.fluidDesc.pull.turning(),
          toPh(bodyInterface.GetAngularVelocity(record.joltId)), timestep);
      if (pulled == PhVector3f::Zero() && turned == PhVector3f::Zero())
        continue;
      bodyInterface.ActivateBody(record.joltId);
      bodyInterface.AddForce(record.joltId, toJolt(pulled) * record.mass);
      // However heavy it is far from its middle. An axis that is locked stays.
      bodyInterface.AddLinearAndAngularVelocity(
          record.joltId, JPH::Vec3::sZero(), toJolt(turned) * timestep);
    }
  }

  void applyDeformablePulls(float timestep) {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    for (const auto &[_, record] : deformablesById) {
      if (std::ranges::none_of(record.pulls, &PhPhysicsPull::isAny))
        continue;
      bool isPulled = false;
      {
        JPH::BodyLockWrite lock(bodyLock, record.joltId);
        if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
          continue;
        auto *motion = static_cast<JPH::SoftBodyMotionProperties *>(
            lock.GetBody().GetMotionProperties());
        if (!motion || motion->GetVertices().size() != record.pulls.size())
          continue;
        // A vertex's velocity is turned as the body is, but is all of it: that
        // of the body is only their mean.
        const JPH::Quat rotation = lock.GetBody().GetRotation();
        auto &vertices = motion->GetVertices();
        for (size_t i = 0; i < vertices.size(); ++i) {
          if (vertices[i].mInvMass <= 0.0f)
            continue;
          const PhVector3f pulled =
              phPhysicsPulled(record.pulls[i],
                              toPh(rotation * vertices[i].mVelocity), timestep);
          vertices[i].mVelocity +=
              rotation.Conjugated() * toJolt(pulled) * timestep;
          isPulled = isPulled || pulled != PhVector3f::Zero();
        }
      }
      if (isPulled)
        bodyInterface.ActivateBody(record.joltId);
    }
  }

  void applyFluidForces() {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (const auto &[_, record] : bodiesById) {
      if (record.motion != PhPhysicsBodyMotion::Dynamic ||
          record.fluidDesc.fluidModel == PhPhysicsFluidModel::Disabled ||
          record.displacedVolume <= 0.0f)
        continue;

      const float density = desc.fluidDensity > 0.0f
                                ? desc.fluidDensity
                                : record.fluidDesc.fluidDensity;
      if (density <= 0.0f && desc.fluidViscosity <= 0.0f &&
          record.fluidDesc.fluidViscosity <= 0.0f)
        continue;

      if (!bodyInterface.IsActive(record.joltId)) {
        const float buoyancy = toJolt(desc.gravity).Length() * density *
                               record.displacedVolume *
                               std::max(0.0f, record.fluidDesc.buoyancyScale);
        const float weight =
            toJolt(desc.gravity).Length() *
            std::max(0.0f, bodyInterface.GetGravityFactor(record.joltId)) *
            record.mass;
        if (buoyancy <= weight * 1.01f)
          continue;
        bodyInterface.ActivateBody(record.joltId);
      }

      JPH::Vec3 velocity;
      JPH::Vec3 angularVelocity;
      bodyInterface.GetLinearAndAngularVelocity(record.joltId, velocity,
                                                angularVelocity);
      PhPhysicsBodyDesc fluidDesc = record.fluidDesc;
      if (record.thin &&
          fluidDesc.fluidModel == PhPhysicsFluidModel::Aerodynamic) {
        // Jolt's thin-body contact rotation feeds back into circulation more
        // strongly than the native ellipsoid model. Keep a layered card fan
        // from separating before its first external contact while retaining
        // orientation-dependent drag and post-contact lift.
        fluidDesc.kuttaLift *= cThinAerodynamicKuttaScale;
      }
      const auto fluid =
          phPhysicsFluidForces(fluidDesc, desc, record.fluidSemiaxes,
                               toPh(bodyInterface.GetRotation(record.joltId)),
                               toPh(velocity), toPh(angularVelocity));
      bodyInterface.AddForceAndTorque(record.joltId, toJolt(fluid.force),
                                      toJolt(fluid.torque),
                                      JPH::EActivation::DontActivate);
    }
  }

  // Joints map onto Jolt's constraints one for one, except that Jolt states
  // anchors and axes per body rather than once for the pair. The anchor arrives
  // in the child body's local frame, so it is placed through that body's
  // transform to give both sides the same world point.
  // Of what broke, nothing is left but the two bodies, which meet from now on.
  // False when the world is to be built anew: something else goes by that
  // joint, or it holds again.
  bool breakJoints(const PhPhysicsSceneSnapshot &snapshot) {
    for (const auto &joint : snapshot.joints) {
      if (joint.broken == brokenJoints.contains(joint.jointId))
        continue;
      if (!joint.broken || !jointCouplings.empty() || !snapshot.tendons.empty())
        return false;
      brokenJoints.insert(joint.jointId);
      hingesByJointId.erase(joint.jointId);
      jointConstraintsById.erase(joint.jointId);
      const auto found = std::ranges::find_if(loads, [&](const auto &load) {
        return std::ranges::count(load.jointIds, joint.jointId) > 0;
      });
      if (found == loads.end())
        continue;
      physics.RemoveConstraint(found->constraint);
      std::erase(constraints, found->constraint);
      const auto one = bodiesById.find(joint.bodyId);
      const auto two = bodiesById.find(joint.connectedBodyId);
      loads.erase(found);
      if (one == bodiesById.end() || two == bodiesById.end())
        continue;
      const auto isExcluded = [&](const auto &a, const auto &b) {
        return std::ranges::count(a.second.fluidDesc.collisionExclusions,
                                  b.first) > 0;
      };
      if (!isExcluded(*one, *two) && !isExcluded(*two, *one) &&
          std::ranges::none_of(snapshot.joints, [&](const auto &other) {
            return !other.broken &&
                   (joint.bodyId == other.bodyId ||
                    joint.bodyId == other.connectedBodyId) &&
                   (joint.connectedBodyId == other.bodyId ||
                    joint.connectedBodyId == other.connectedBodyId);
          }))
        passingBodyPairs.erase(
            bodyPairKey(one->second.joltId, two->second.joltId));
      auto &bodyInterface = physics.GetBodyInterfaceNoLock();
      for (const auto &body : {one, two})
        if (body->second.motion == PhPhysicsBodyMotion::Dynamic)
          bodyInterface.ActivateBody(body->second.joltId);
    }
    return true;
  }

  // What went through a constraint in the last step, in N and N m.
  static std::pair<float, float> loadOf(const JointLoad &load, float timestep) {
    const JPH::Constraint &constraint = *load.constraint;
    const auto length = [](const auto &...parts) {
      return std::sqrt((0.0f + ... + (parts * parts)));
    };
    float force = 0.0f, torque = 0.0f;
    switch (constraint.GetSubType()) {
    case JPH::EConstraintSubType::Fixed: {
      const auto &fixed = static_cast<const JPH::FixedConstraint &>(constraint);
      // It holds the body by its middle, and turns it at the anchor.
      const JPH::Body &held = *fixed.GetBody2();
      const JPH::RVec3 middle =
          held.GetCenterOfMassTransform() *
          fixed.GetConstraintToBody2Matrix().GetTranslation();
      const JPH::Vec3 arm(middle - held.GetWorldTransform() * load.anchor);
      const JPH::Vec3 pushed = fixed.GetTotalLambdaPosition();
      force = pushed.Length();
      torque = (fixed.GetTotalLambdaRotation() + arm.Cross(pushed)).Length();
      break;
    }
    case JPH::EConstraintSubType::Point:
      force = static_cast<const JPH::PointConstraint &>(constraint)
                  .GetTotalLambdaPosition()
                  .Length();
      break;
    case JPH::EConstraintSubType::SwingTwist: {
      const auto &ball =
          static_cast<const JPH::SwingTwistConstraint &>(constraint);
      force = ball.GetTotalLambdaPosition().Length();
      torque = length(ball.GetTotalLambdaTwist(), ball.GetTotalLambdaSwingY(),
                      ball.GetTotalLambdaSwingZ());
      break;
    }
    case JPH::EConstraintSubType::Hinge: {
      const auto &hinge = static_cast<const JPH::HingeConstraint &>(constraint);
      force = hinge.GetTotalLambdaPosition().Length();
      const auto across = hinge.GetTotalLambdaRotation();
      torque = length(across[0], across[1],
                      hinge.GetTotalLambdaRotationLimits() +
                          hinge.GetTotalLambdaMotor());
      break;
    }
    case JPH::EConstraintSubType::Slider: {
      const auto &slider =
          static_cast<const JPH::SliderConstraint &>(constraint);
      const auto across = slider.GetTotalLambdaPosition();
      force = length(across[0], across[1],
                     slider.GetTotalLambdaPositionLimits() +
                         slider.GetTotalLambdaMotor());
      torque = slider.GetTotalLambdaRotation().Length();
      break;
    }
    case JPH::EConstraintSubType::SixDOF: {
      const auto &six = static_cast<const JPH::SixDOFConstraint &>(constraint);
      force =
          (six.GetTotalLambdaPosition() + six.GetTotalLambdaMotorTranslation())
              .Length();
      torque =
          (six.GetTotalLambdaRotation() + six.GetTotalLambdaMotorRotation())
              .Length();
      break;
    }
    default:
      break;
    }
    return {force / timestep, torque / timestep};
  }

  void measureLoads(float timestep) {
    for (JointLoad &load : loads) {
      if (!load.canBreak)
        continue;
      const auto [force, torque] = loadOf(load, timestep);
      load.force = std::max(load.force, force);
      load.torque = std::max(load.torque, torque);
    }
  }

  void kick(const PhPhysicsSceneSnapshot &snapshot) {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (const PhPhysicsKick &kick : snapshot.kicks)
      if (const auto found = bodiesById.find(kick.bodyId);
          found != bodiesById.end() &&
          found->second.motion == PhPhysicsBodyMotion::Dynamic)
        bodyInterface.SetLinearAndAngularVelocity(found->second.joltId,
                                                  toJolt(kick.linearVelocity),
                                                  toJolt(kick.angularVelocity));
  }

  void createConstraints(const PhPhysicsSceneSnapshot &snapshot) {
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    // Jointed bodies pass through each other, except where the parent does not
    // move: a pendulum still hits the ground its pivot stands on.
    for (const auto &body : snapshot.bodies)
      for (const std::string &other : body.collisionExclusions) {
        const auto one = bodiesById.find(body.bodyId);
        const auto two = bodiesById.find(other);
        if (one != bodiesById.end() && two != bodiesById.end())
          passingBodyPairs.insert(
              bodyPairKey(one->second.joltId, two->second.joltId));
      }
    std::unordered_set<std::string> staticBodies;
    for (const auto &body : snapshot.bodies)
      if (body.motion == PhPhysicsBodyMotion::Static)
        staticBodies.insert(body.bodyId);
    for (const auto &joint : snapshot.joints) {
      if (joint.broken) {
        brokenJoints.insert(joint.jointId);
        continue;
      }
      auto childIt = bodiesById.find(joint.bodyId);
      auto parentIt = bodiesById.find(joint.connectedBodyId);
      if (childIt == bodiesById.end() || parentIt == bodiesById.end())
        continue;
      std::vector<const PhPhysicsJointDesc *> siblings;
      for (const auto &candidate : snapshot.joints)
        if (candidate.bodyId == joint.bodyId &&
            candidate.connectedBodyId == joint.connectedBodyId &&
            (candidate.type == PhPhysicsJointType::Hinge ||
             candidate.type == PhPhysicsJointType::Slider))
          siblings.push_back(&candidate);
      const bool compound = siblings.size() > 1;
      if (compound && siblings.front() != &joint)
        continue;
      if (!staticBodies.contains(joint.connectedBodyId))
        passingBodyPairs.insert(
            bodyPairKey(childIt->second.joltId, parentIt->second.joltId));

      JPH::BodyLockWrite childLock(bodyLock, childIt->second.joltId);
      JPH::BodyLockWrite parentLock(bodyLock, parentIt->second.joltId);
      if (!childLock.Succeeded() || !parentLock.Succeeded())
        continue;
      JPH::Body &child = childLock.GetBody();
      JPH::Body &parent = parentLock.GetBody();

      const JPH::RVec3 anchor =
          child.GetWorldTransform() * toJolt(joint.anchor);
      const JPH::Vec3 axis = (child.GetRotation() * toJolt(joint.axis))
                                 .NormalizedOr(JPH::Vec3::sAxisY());
      const bool limited = joint.lowerLimit != joint.upperLimit;
      // From how the child stands now to how it would at 0.
      const JPH::Quat toZero =
          joint.zero ? (parent.GetRotation() * toJolt(*joint.zero) *
                        child.GetRotation().Conjugated())
                           .Normalized()
                     : JPH::Quat::sIdentity();

      JPH::Ref<JPH::Constraint> constraint;
      if (compound) {
        const auto worldAxis = [&](const PhPhysicsJointDesc &value) {
          return (child.GetRotation() * toJolt(value.axis))
              .NormalizedOr(JPH::Vec3::sAxisX());
        };
        const auto first = std::find_if(
            siblings.begin(), siblings.end(), [](const auto *item) {
              return item->type == PhPhysicsJointType::Slider;
            });
        const JPH::Vec3 frameX =
            worldAxis(**(first != siblings.end() ? first : siblings.begin()));
        JPH::Vec3 frameY = frameX.GetNormalizedPerpendicular();
        for (const auto *candidate : siblings) {
          JPH::Vec3 projected = worldAxis(*candidate) -
                                frameX * frameX.Dot(worldAxis(*candidate));
          if (projected.LengthSq() > 1.0e-6f) {
            frameY = projected.Normalized();
            break;
          }
        }
        const JPH::Vec3 frameZ = frameX.Cross(frameY).Normalized();
        const std::array<JPH::Vec3, 3> frameAxes{frameX, frameY, frameZ};

        JPH::SixDOFConstraintSettings settings;
        settings.mPosition1 = settings.mPosition2 = anchor;
        settings.mAxisX1 = settings.mAxisX2 = frameX;
        settings.mAxisY1 = settings.mAxisY2 = frameY;
        for (int i = 0; i < JPH::SixDOFConstraintSettings::EAxis::Num; ++i)
          settings.MakeFixedAxis(
              static_cast<JPH::SixDOFConstraintSettings::EAxis>(i));

        struct AxisBinding {
          const PhPhysicsJointDesc *joint = nullptr;
          int axis = -1;
          float sign = 1.0f;
        };
        std::vector<AxisBinding> bindings;
        for (const auto *candidate : siblings) {
          const JPH::Vec3 candidateAxis = worldAxis(*candidate);
          int localAxis = 0;
          float alignment = candidateAxis.Dot(frameAxes[0]);
          for (int i = 1; i < 3; ++i) {
            const float value = candidateAxis.Dot(frameAxes[i]);
            if (std::abs(value) > std::abs(alignment)) {
              localAxis = i;
              alignment = value;
            }
          }
          const int constraintAxis =
              localAxis +
              (candidate->type == PhPhysicsJointType::Hinge ? 3 : 0);
          const auto sixAxis =
              static_cast<JPH::SixDOFConstraintSettings::EAxis>(constraintAxis);
          if (candidate->lowerLimit != candidate->upperLimit) {
            const float firstLimit = alignment * candidate->lowerLimit;
            const float secondLimit = alignment * candidate->upperLimit;
            settings.SetLimitedAxis(sixAxis, std::min(firstLimit, secondLimit),
                                    std::max(firstLimit, secondLimit));
          } else {
            settings.MakeFreeAxis(sixAxis);
          }
          bindings.push_back(
              {candidate, constraintAxis, alignment < 0.0f ? -1.0f : 1.0f});
        }
        constraint = settings.Create(parent, child);
        if (constraint) {
          physics.AddConstraint(constraint);
          constraints.push_back(constraint);
          loads.push_back({.constraint = constraint});
          for (const auto &binding : bindings) {
            loads.back().take(*binding.joint);
            const JPH::Vec3 candidateAxis = worldAxis(*binding.joint);
            jointConstraintsById[binding.joint->jointId] = {
                constraint,
                binding.joint->type,
                candidateAxis,
                parentIt->second.joltId,
                childIt->second.joltId,
                binding.joint->damping,
                binding.joint->initialPosition,
                binding.axis,
                binding.sign};
          }
        }
        continue;
      }
      switch (joint.type) {
      case PhPhysicsJointType::Hinge: {
        JPH::HingeConstraintSettings settings;
        settings.mPoint1 = settings.mPoint2 = anchor;
        settings.mHingeAxis2 = axis;
        settings.mNormalAxis2 = axis.GetNormalizedPerpendicular();
        settings.mHingeAxis1 = toZero * settings.mHingeAxis2;
        settings.mNormalAxis1 = toZero * settings.mNormalAxis2;
        if (limited) {
          settings.mLimitsMin = joint.lowerLimit;
          settings.mLimitsMax = joint.upperLimit;
        }
        applyDrive(settings.mMotorSettings, settings.mLimitsSpringSettings,
                   joint);
        // Its motor is the drag, until an actuator takes it.
        const bool drags = joint.damping > 0.0f && !joint.motorEnabled;
        if (drags)
          drag(settings.mMotorSettings, joint.damping);
        constraint = settings.Create(parent, child);
        if (drags)
          static_cast<JPH::HingeConstraint *>(constraint.GetPtr())
              ->SetMotorState(JPH::EMotorState::PositionAndVelocity);
        break;
      }
      case PhPhysicsJointType::Slider: {
        JPH::SliderConstraintSettings settings;
        settings.mPoint1 = settings.mPoint2 = anchor;
        settings.mSliderAxis1 = settings.mSliderAxis2 = axis;
        settings.mNormalAxis1 = settings.mNormalAxis2 =
            axis.GetNormalizedPerpendicular();
        if (limited) {
          settings.mLimitsMin = joint.lowerLimit;
          settings.mLimitsMax = joint.upperLimit;
        }
        applyDrive(settings.mMotorSettings, settings.mLimitsSpringSettings,
                   joint);
        constraint = settings.Create(parent, child);
        break;
      }
      case PhPhysicsJointType::Ball: {
        // A point constraint leaves rotation free, which is what a ball joint
        // is that neither stops nor drags.
        if (joint.swingLimit > 0.0f || joint.twistLimit > 0.0f ||
            joint.damping > 0.0f) {
          constraint = socket(parent, child, anchor, axis, toZero, joint);
          break;
        }
        JPH::PointConstraintSettings settings;
        settings.mPoint1 = settings.mPoint2 = anchor;
        constraint = settings.Create(parent, child);
        break;
      }
      case PhPhysicsJointType::Fixed:
      case PhPhysicsJointType::Generic6Dof: {
        // No six-degree-of-freedom description reaches us, so the closest
        // honest reading of one is a weld.
        JPH::FixedConstraintSettings settings;
        settings.mAutoDetectPoint = true;
        constraint = settings.Create(parent, child);
        break;
      }
      }
      if (constraint) {
        physics.AddConstraint(constraint);
        constraints.push_back(constraint);
        loads.push_back({.constraint = constraint});
        loads.back().take(joint);
        if (joint.type == PhPhysicsJointType::Hinge)
          hingesByJointId[joint.jointId] = {constraint, axis,
                                            childIt->second.joltId};
        if (joint.type == PhPhysicsJointType::Hinge ||
            joint.type == PhPhysicsJointType::Slider)
          jointConstraintsById[joint.jointId] = {constraint,
                                                 joint.type,
                                                 axis,
                                                 parentIt->second.joltId,
                                                 childIt->second.joltId,
                                                 joint.damping,
                                                 joint.initialPosition};
      }
    }
  }

  // Tendons. A cord between two points is a distance constraint outright; a
  // routed one has no equivalent, so each leg becomes its own constraint and
  // the total length budget is split across them by their rest lengths. That
  // holds the path's overall length but lets each leg act independently, so a
  // cord cannot slide around its waypoints the way a real one does.
  void createTendons(const PhPhysicsSceneSnapshot &snapshot) {
    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    for (const auto &tendon : snapshot.tendons) {
      if (!tendon.jointTerms.empty()) {
        createJointCoupling(tendon);
        continue;
      }
      if (tendon.attachments.size() < 2)
        continue;
      if (tendon.minLength == tendon.maxLength)
        continue;

      // World points, and the rest length of each leg to divide the budget by.
      std::vector<JPH::RVec3> points;
      std::vector<JPH::BodyID> bodies;
      std::vector<float> divisors;
      float currentDivisor = 1.0f;
      for (const auto &attachment : tendon.attachments) {
        if (attachment.pulleyDivisor > 0.0f)
          currentDivisor = attachment.pulleyDivisor;
        auto it = bodiesById.find(attachment.bodyId);
        if (it == bodiesById.end()) {
          points.clear();
          break;
        }
        JPH::BodyLockRead lock(bodyLock, it->second.joltId);
        if (!lock.Succeeded()) {
          points.clear();
          break;
        }
        if (attachment.type == PhPhysicsTendonAttachmentType::Point ||
            attachment.wrappingActive) {
          points.push_back(lock.GetBody().GetWorldTransform() *
                           toJolt(attachment.localAnchor));
          bodies.push_back(it->second.joltId);
          divisors.push_back(currentDivisor);
        }
        if (attachment.wrappingActive) {
          points.push_back(lock.GetBody().GetWorldTransform() *
                           toJolt(attachment.localExitAnchor));
          bodies.push_back(it->second.joltId);
          divisors.push_back(currentDivisor);
        }
      }
      if (points.size() < 2)
        continue;

      // Pulley branch divisor per attachment: a branch's path length counts
      // divided by its divisor, so a leg's contribution to the tendon length is
      // its geometric length / divisor. Weighting the budget by that, and
      // scaling each leg's allowed distance back up by the divisor, reproduces
      // the pulley ratio in the split-constraint approximation.
      std::vector<float> legs(points.size() - 1);
      float total = 0.0f;
      for (size_t i = 0; i + 1 < points.size(); ++i) {
        const float restLen =
            static_cast<float>((points[i + 1] - points[i]).Length());
        legs[i] = restLen / divisors[i]; // tendon-length contribution
        total += legs[i];
      }
      if (total <= 0.0f)
        continue;

      for (size_t i = 0; i + 1 < points.size(); ++i) {
        if (bodies[i] == bodies[i + 1])
          continue;
        const float share = legs[i] / total;
        JPH::BodyLockWrite a(bodyLock, bodies[i]);
        JPH::BodyLockWrite b(bodyLock, bodies[i + 1]);
        if (!a.Succeeded() || !b.Succeeded())
          continue;
        JPH::DistanceConstraintSettings settings;
        settings.mPoint1 = points[i];
        settings.mPoint2 = points[i + 1];
        settings.mMinDistance = tendon.minLength * share * divisors[i];
        settings.mMaxDistance = tendon.maxLength * share * divisors[i];
        if (JPH::Ref<JPH::Constraint> constraint =
                settings.Create(a.GetBody(), b.GetBody())) {
          physics.AddConstraint(constraint);
          constraints.push_back(constraint);
        }
      }
    }
  }

  // A fixed tendon couples joint coordinates. Two terms is a gear ratio between
  // two hinges, which Jolt states directly; more terms, or joints that are not
  // hinges, have no equivalent and are left out rather than half-applied.
  void createJointCoupling(const PhPhysicsTendonDesc &tendon) {
    if (tendon.jointTerms.size() != 2)
      return;
    auto first = hingesByJointId.find(tendon.jointTerms[0].jointId);
    auto second = hingesByJointId.find(tendon.jointTerms[1].jointId);
    if (first == hingesByJointId.end() || second == hingesByJointId.end())
      return;
    const float lead = tendon.jointTerms[0].coefficient;
    if (lead == 0.0f)
      return;

    JPH::GearConstraintSettings settings;
    settings.mHingeAxis1 = first->second.axis;
    settings.mHingeAxis2 = second->second.axis;
    settings.mRatio = -tendon.jointTerms[1].coefficient / lead;

    auto &bodyLock = physics.GetBodyLockInterfaceNoLock();
    JPH::BodyLockWrite a(bodyLock, first->second.child);
    JPH::BodyLockWrite b(bodyLock, second->second.child);
    if (!a.Succeeded() || !b.Succeeded())
      return;
    JPH::Ref<JPH::Constraint> constraint =
        settings.Create(a.GetBody(), b.GetBody());
    if (!constraint)
      return;
    static_cast<JPH::GearConstraint *>(constraint.GetPtr())
        ->SetConstraints(first->second.constraint, second->second.constraint);
    physics.AddConstraint(constraint);
    constraints.push_back(constraint);
  }

  // Joint equalities (jointA = polycoef(jointB)). Only the linear term is
  // portable: the dependent joint's rate about its hinge axis is slaved to the
  // driver's each step (Jolt's GearConstraint drives the pair to a standstill
  // in a closed chain rather than to the ratio, so a direct velocity coupler is
  // both more reliable and a closer reading of the equality). A single-joint
  // equality or a non-hinge coordinate has no rate form and is left out.
  void createJointCouplings(const PhPhysicsSceneSnapshot &snapshot) {
    jointCouplings.clear();
    for (const auto &coupling : snapshot.jointCouplings) {
      if (coupling.jointId2.empty())
        continue;
      auto a = jointConstraintsById.find(coupling.jointId1); // dependent
      auto b = jointConstraintsById.find(coupling.jointId2); // driver
      if (a == jointConstraintsById.end() || b == jointConstraintsById.end() ||
          a->second.type != b->second.type)
        continue;
      const float ratio = coupling.polycoef[1]; // qA = c1 * qB
      if (ratio == 0.0f)
        continue;
      jointCouplings.push_back(
          {&a->second, &b->second, coupling.polycoef[0], ratio});
    }
  }

  float jointPosition(const JointConstraintRecord &joint) const {
    if (joint.sixDofAxis >= 0) {
      const auto *six =
          static_cast<const JPH::SixDOFConstraint *>(joint.constraint.GetPtr());
      const int component = joint.sixDofAxis % 3;
      const float coordinate =
          joint.type == PhPhysicsJointType::Slider
              ? six->GetTargetPositionCS()[component]
              : six->GetRotationInConstraintSpace().GetEulerAngles()[component];
      return joint.initialPosition + joint.sixDofSign * coordinate;
    }
    if (joint.type == PhPhysicsJointType::Slider)
      return joint.initialPosition +
             static_cast<JPH::SliderConstraint *>(joint.constraint.GetPtr())
                 ->GetCurrentPosition();
    return joint.initialPosition +
           static_cast<JPH::HingeConstraint *>(joint.constraint.GetPtr())
               ->GetCurrentAngle();
  }

  float jointVelocity(const JointConstraintRecord &joint) const {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    if (joint.type == PhPhysicsJointType::Slider)
      return joint.axis.Dot(bodyInterface.GetLinearVelocity(joint.child) -
                            bodyInterface.GetLinearVelocity(joint.parent));
    return joint.axis.Dot(bodyInterface.GetAngularVelocity(joint.child) -
                          bodyInterface.GetAngularVelocity(joint.parent));
  }

  // Slave each dependent joint's rate to the driver's, including the position
  // correction needed to keep slider equalities from drifting apart.
  void applyJointCouplings(float timestep) {
    if (timestep <= 0.0f)
      return;
    constexpr float correctionFraction = 0.2f;
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (const auto &coupling : jointCouplings) {
      if (!coupling.dependent || !coupling.driver)
        continue;
      const float positionError =
          jointPosition(*coupling.dependent) -
          (coupling.offset + coupling.ratio * jointPosition(*coupling.driver));
      const float target = coupling.ratio * jointVelocity(*coupling.driver) -
                           correctionFraction * positionError / timestep;
      const float current = jointVelocity(*coupling.dependent);
      if (coupling.dependent->type == PhPhysicsJointType::Slider) {
        JPH::Vec3 velocity =
            bodyInterface.GetLinearVelocity(coupling.dependent->child);
        velocity += coupling.dependent->axis * (target - current);
        bodyInterface.SetLinearVelocity(coupling.dependent->child, velocity);
      } else {
        JPH::Vec3 velocity =
            bodyInterface.GetAngularVelocity(coupling.dependent->child);
        velocity += coupling.dependent->axis * (target - current);
        bodyInterface.SetAngularVelocity(coupling.dependent->child, velocity);
      }
    }
  }

  void stabilizeCompoundJointVelocities() {
    constexpr float maximumHingeSpeed = 16.0f;
    constexpr float maximumSliderSpeed = 0.5f;
    const bool hasCable =
        std::ranges::any_of(deformablesById, [](const auto &entry) {
          return entry.second.dimension == 1;
        });
    if (!hasCable)
      return;
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (const auto &[_, joint] : jointConstraintsById) {
      if (joint.sixDofAxis < 0)
        continue;
      const auto child =
          std::ranges::find_if(bodiesById, [&](const auto &entry) {
            return entry.second.joltId == joint.child;
          });
      if (child == bodiesById.end() || child->second.cylinderColliders.empty())
        continue;
      if (joint.type == PhPhysicsJointType::Slider) {
        const JPH::Vec3 parentVelocity =
            bodyInterface.GetLinearVelocity(joint.parent);
        const float relativeSpeed = std::clamp(
            (bodyInterface.GetLinearVelocity(joint.child) - parentVelocity)
                .Dot(joint.axis),
            -maximumSliderSpeed, maximumSliderSpeed);
        bodyInterface.SetLinearVelocity(
            joint.child, parentVelocity + joint.axis * relativeSpeed);
        continue;
      }
      if (joint.type != PhPhysicsJointType::Hinge)
        continue;
      const JPH::Vec3 parentVelocity =
          bodyInterface.GetAngularVelocity(joint.parent);
      const float relativeSpeed = std::clamp(
          (bodyInterface.GetAngularVelocity(joint.child) - parentVelocity)
              .Dot(joint.axis),
          -maximumHingeSpeed, maximumHingeSpeed);
      bodyInterface.SetAngularVelocity(
          joint.child, parentVelocity + joint.axis * relativeSpeed);
    }
  }

  // Actuators that drive a joint (MuJoCo's <position>/<velocity>/<motor>),
  // reproduced with Jolt's own constraint motor: Position and Velocity as a
  // native servo (matching kp/kv carried in the actuator's gain), Motor as a
  // raw torque/force applied directly along the joint axis every step. Called
  // once per syncFromScene, cheaply re-applying every targeted joint's motor
  // configuration -- simpler than tracking which actuators actually changed.
  void applyJointActuators(const PhPhysicsSceneSnapshot &snapshot) {
    motorForceByJoint.clear();
    jointVelocityDrives.clear();
    bodyWrenches.clear();
    const auto configure = [&](const PhPhysicsActuatorDesc &act,
                               JointConstraintRecord &rec, float target) {
      physics.GetBodyInterfaceNoLock().ActivateBody(rec.child);
      if (act.type == PhPhysicsActuatorType::Motor) {
        if (target != 0.0f)
          motorForceByJoint.push_back({rec.child, rec.axis, target,
                                       rec.type == PhPhysicsJointType::Slider});
        return;
      }

      if (rec.sixDofAxis >= 0) {
        auto *six =
            static_cast<JPH::SixDOFConstraint *>(rec.constraint.GetPtr());
        const auto axis =
            static_cast<JPH::SixDOFConstraint::EAxis>(rec.sixDofAxis);
        if (act.type == PhPhysicsActuatorType::Velocity) {
          six->SetMotorState(axis, JPH::EMotorState::Off);
          jointVelocityDrives.push_back(
              {rec.parent, rec.child, rec.axis, target,
               act.gain > 0.0f ? act.gain : 1.0f,
               rec.type == PhPhysicsJointType::Slider});
          return;
        }
        JPH::MotorSettings &motor = six->GetMotorSettings(axis);
        const float strength = act.gain > 0.0f ? act.gain : 10.0f;
        motor.mSpringSettings.mMode = JPH::ESpringMode::StiffnessAndDamping;
        motor.mSpringSettings.mStiffness = strength;
        motor.mSpringSettings.mDamping =
            act.damping > 0.0f ? act.damping
                               : (rec.damping > 0.0f ? rec.damping : 1.0f);
        const float limit =
            act.type == PhPhysicsActuatorType::Position ? strength : FLT_MAX;
        motor.mMinForceLimit = motor.mMinTorqueLimit = -limit;
        motor.mMaxForceLimit = motor.mMaxTorqueLimit = limit;
        const int component = rec.sixDofAxis % 3;
        const float value = rec.sixDofSign * target;
        if (act.type == PhPhysicsActuatorType::Position) {
          six->SetMotorState(axis, JPH::EMotorState::Position);
          if (rec.type == PhPhysicsJointType::Slider) {
            JPH::Vec3 position = six->GetTargetPositionCS();
            position.SetComponent(component,
                                  value - rec.sixDofSign * rec.initialPosition);
            six->SetTargetPositionCS(position);
          } else {
            JPH::Vec3 rotation = JPH::Vec3::sZero();
            rotation.SetComponent(component,
                                  value - rec.sixDofSign * rec.initialPosition);
            six->SetTargetOrientationCS(JPH::Quat::sEulerAngles(rotation));
          }
        } else {
          six->SetMotorState(axis, JPH::EMotorState::Velocity);
          if (rec.type == PhPhysicsJointType::Slider) {
            JPH::Vec3 velocity = six->GetTargetVelocityCS();
            velocity.SetComponent(component, value);
            six->SetTargetVelocityCS(velocity);
          } else {
            JPH::Vec3 velocity = six->GetTargetAngularVelocityCS();
            velocity.SetComponent(component, value);
            six->SetTargetAngularVelocityCS(velocity);
          }
        }
        return;
      }

      const bool isHinge = rec.type == PhPhysicsJointType::Hinge;
      auto *hinge =
          isHinge ? static_cast<JPH::HingeConstraint *>(rec.constraint.GetPtr())
                  : nullptr;
      auto *slider =
          !isHinge
              ? static_cast<JPH::SliderConstraint *>(rec.constraint.GetPtr())
              : nullptr;
      JPH::MotorSettings &motor =
          isHinge ? hinge->GetMotorSettings() : slider->GetMotorSettings();
      if (act.type == PhPhysicsActuatorType::Position) {
        const float stiffness = act.gain > 0.0f ? act.gain : 10.0f;
        motor.mSpringSettings.mMode = JPH::ESpringMode::StiffnessAndDamping;
        motor.mSpringSettings.mStiffness = stiffness;
        motor.mSpringSettings.mDamping =
            act.damping > 0.0f ? act.damping
                               : (rec.damping > 0.0f ? rec.damping : 1.0f);
        motor.mMinTorqueLimit = motor.mMinForceLimit = -FLT_MAX;
        motor.mMaxTorqueLimit = motor.mMaxForceLimit = FLT_MAX;
        if (isHinge) {
          hinge->SetMotorState(JPH::EMotorState::Position);
          hinge->SetTargetAngle(target - rec.initialPosition);
        } else {
          slider->SetMotorState(JPH::EMotorState::Position);
          slider->SetTargetPosition(target - rec.initialPosition);
        }
      } else {
        const float limit = act.gain > 0.0f ? act.gain : FLT_MAX;
        motor.mMinTorqueLimit = motor.mMinForceLimit = -limit;
        motor.mMaxTorqueLimit = motor.mMaxForceLimit = limit;
        if (isHinge) {
          hinge->SetMotorState(JPH::EMotorState::Velocity);
          hinge->SetTargetAngularVelocity(target);
        } else {
          slider->SetMotorState(JPH::EMotorState::Velocity);
          slider->SetTargetVelocity(target);
        }
      }
    };

    for (const auto &act : snapshot.actuators) {
      const float ctrl = phPhysicsActuatorControl(
          act.type, act.control, act.ctrlMin, act.ctrlMax, act.gain, act.bias);
      const float target = act.gear * ctrl;

      if (act.target == PhPhysicsActuatorTarget::Wrench) {
        auto body = bodiesById.find(act.targetId);
        if (body == bodiesById.end() || ctrl == 0.0f)
          continue;
        // One unit of control exerts the gears, stated in the wrench frame.
        const JPH::Quat frame = toJolt(act.wrenchFrame.rotation());
        bodyWrenches.push_back({body->second.joltId,
                                toJolt(act.wrenchFrame.position()),
                                frame * toJolt(act.forceGear) * ctrl,
                                frame * toJolt(act.torqueGear) * ctrl});
        physics.GetBodyInterfaceNoLock().ActivateBody(body->second.joltId);
        continue;
      }

      if (act.target == PhPhysicsActuatorTarget::Tendon) {
        auto tendon = std::find_if(
            snapshot.tendons.begin(), snapshot.tendons.end(),
            [&](const auto &value) { return value.tendonId == act.targetId; });
        if (tendon == snapshot.tendons.end() || tendon->jointTerms.empty())
          continue;
        float current = 0.0f;
        float squaredCoefficients = 0.0f;
        std::vector<std::pair<JointConstraintRecord *, float>> joints;
        for (const auto &term : tendon->jointTerms) {
          auto joint = jointConstraintsById.find(term.jointId);
          if (joint == jointConstraintsById.end())
            continue;
          current += term.coefficient * jointPosition(joint->second);
          squaredCoefficients += term.coefficient * term.coefficient;
          joints.emplace_back(&joint->second, term.coefficient);
        }
        if (joints.empty() || squaredCoefficients <= 0.0f)
          continue;
        for (const auto &[joint, coefficient] : joints) {
          float jointTarget = act.type == PhPhysicsActuatorType::Motor
                                  ? coefficient * target
                                  : coefficient * target / squaredCoefficients;
          if (act.type == PhPhysicsActuatorType::Position)
            jointTarget = jointPosition(*joint) + coefficient *
                                                      (target - current) /
                                                      squaredCoefficients;
          configure(act, *joint, jointTarget);
        }
        continue;
      }
      if (act.target != PhPhysicsActuatorTarget::Joint)
        continue;
      auto it = jointConstraintsById.find(act.targetId);
      if (it == jointConstraintsById.end())
        continue;
      configure(act, it->second, target);
    }
  }

  void configureSpatialTendonActuators(const PhPhysicsSceneSnapshot &snapshot) {
    spatialTendonActuators.clear();
    for (const auto &actuator : snapshot.actuators) {
      if (actuator.target != PhPhysicsActuatorTarget::Tendon)
        continue;
      const auto tendon =
          std::ranges::find_if(snapshot.tendons, [&](const auto &value) {
            return value.tendonId == actuator.targetId;
          });
      if (tendon == snapshot.tendons.end() || !tendon->jointTerms.empty())
        continue;

      SpatialTendonActuator record;
      record.actuatorId = actuator.actuatorId;
      record.type = actuator.type;
      record.gear = actuator.gear;
      record.controlMin = actuator.ctrlMin;
      record.controlMax = actuator.ctrlMax;
      record.control = actuator.control;
      record.gain = actuator.gain;
      record.damping = actuator.damping;
      record.bias = actuator.bias;
      record.muscle = actuator.muscle;
      float divisor = 1.0f;
      for (const auto &attachment : tendon->attachments) {
        if (attachment.pulleyDivisor > 0.0f)
          divisor = attachment.pulleyDivisor;
        auto body = bodiesById.find(attachment.bodyId);
        if (body == bodiesById.end()) {
          record.points.clear();
          break;
        }
        if (attachment.type == PhPhysicsTendonAttachmentType::Point ||
            attachment.wrappingActive)
          record.points.push_back(
              {body->second.joltId, toJolt(attachment.localAnchor), divisor,
               body->second.motion == PhPhysicsBodyMotion::Dynamic});
        if (attachment.wrappingActive)
          record.points.push_back(
              {body->second.joltId, toJolt(attachment.localExitAnchor), divisor,
               body->second.motion == PhPhysicsBodyMotion::Dynamic});
      }
      if (record.points.size() >= 2) {
        spatialTendonStates.try_emplace(record.actuatorId);
        spatialTendonActuators.push_back(std::move(record));
      }
    }
  }

  void applySpatialTendonActuators(float timestep) {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (const auto &actuator : spatialTendonActuators) {
      std::vector<JPH::RVec3> points;
      points.reserve(actuator.points.size());
      for (const auto &point : actuator.points)
        points.push_back(bodyInterface.GetWorldTransform(point.body) *
                         point.localAnchor);

      float length = 0.0f;
      for (size_t i = 0; i + 1 < points.size(); ++i)
        length += static_cast<float>((points[i + 1] - points[i]).Length()) /
                  actuator.points[i].divisor;
      auto &state = spatialTendonStates[actuator.actuatorId];
      const float velocity =
          state.initialized ? (length - state.previousLength) / timestep : 0.0f;
      state.previousLength = length;
      state.initialized = true;

      const float control = phPhysicsActuatorControl(
          actuator.type, actuator.control, actuator.controlMin,
          actuator.controlMax, actuator.gain, actuator.bias);
      float pathForce = 0.0f;
      if (actuator.type == PhPhysicsActuatorType::Muscle) {
        state.activation = phPhysicsMuscleActivation(
            actuator.muscle, control, state.activation, timestep);
        const float gearMagnitude = std::abs(actuator.gear);
        const float tension =
            phPhysicsMuscleTension(actuator.muscle, length * gearMagnitude,
                                   velocity * gearMagnitude, state.activation);
        pathForce = -tension * actuator.gear;
      } else if (actuator.type == PhPhysicsActuatorType::Position) {
        pathForce = actuator.gain * (actuator.gear * control - length) -
                    actuator.damping * velocity;
      } else if (actuator.type == PhPhysicsActuatorType::Velocity) {
        pathForce = actuator.gain * (actuator.gear * control - velocity);
      } else {
        pathForce = actuator.gear * control;
      }

      for (size_t i = 0; i + 1 < points.size(); ++i) {
        JPH::Vec3 direction = JPH::Vec3(points[i + 1] - points[i]);
        const float segmentLength = direction.Length();
        if (segmentLength <= 1e-8f)
          continue;
        direction /= segmentLength;
        const JPH::Vec3 force =
            -pathForce * direction / actuator.points[i].divisor;
        if (actuator.points[i].dynamic)
          bodyInterface.AddForce(actuator.points[i].body, force, points[i]);
        if (actuator.points[i + 1].dynamic)
          bodyInterface.AddForce(actuator.points[i + 1].body, -force,
                                 points[i + 1]);
      }
    }
  }

  void configureSliderCrankActuators(const PhPhysicsSceneSnapshot &snapshot) {
    sliderCrankActuators.clear();
    for (const auto &actuator : snapshot.actuators) {
      if (actuator.target != PhPhysicsActuatorTarget::SliderCrank)
        continue;
      const auto &transmission = actuator.sliderCrank;
      auto crank = bodiesById.find(transmission.crankBodyId);
      auto slider = bodiesById.find(transmission.sliderBodyId);
      if (crank == bodiesById.end() || slider == bodiesById.end() ||
          transmission.crankLength <= 0.0f)
        continue;
      sliderCrankActuators.push_back(
          {crank->second.joltId, slider->second.joltId,
           toJolt(transmission.crankLocalAnchor),
           toJolt(transmission.sliderLocalAnchor),
           toJolt(transmission.sliderLocalAxis), actuator.type,
           transmission.crankLength, actuator.gear, actuator.ctrlMin,
           actuator.ctrlMax, actuator.control, actuator.gain, actuator.damping,
           actuator.bias, crank->second.motion == PhPhysicsBodyMotion::Dynamic,
           slider->second.motion == PhPhysicsBodyMotion::Dynamic});
    }
  }

  void applySliderCrankActuators() {
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (const auto &actuator : sliderCrankActuators) {
      const JPH::RMat44 crankTransform =
          bodyInterface.GetWorldTransform(actuator.crankBody);
      const JPH::RMat44 sliderTransform =
          bodyInterface.GetWorldTransform(actuator.sliderBody);
      const JPH::RVec3 crankPoint = crankTransform * actuator.crankLocalAnchor;
      const JPH::RVec3 sliderPoint =
          sliderTransform * actuator.sliderLocalAnchor;
      const JPH::Vec3 sliderAxis =
          sliderTransform.GetRotation().Multiply3x3(actuator.sliderLocalAxis);
      const auto state = phPhysicsSliderCrankState(
          toPh(JPH::Vec3(crankPoint)), toPh(JPH::Vec3(sliderPoint)),
          toPh(sliderAxis), actuator.crankLength, actuator.gear);

      const auto pointVelocity = [&](JPH::BodyID body, JPH::RVec3Arg point) {
        return bodyInterface.GetLinearVelocity(body) +
               bodyInterface.GetAngularVelocity(body).Cross(JPH::Vec3(
                   point - bodyInterface.GetCenterOfMassPosition(body)));
      };
      const JPH::Vec3 vectorVelocity =
          pointVelocity(actuator.crankBody, crankPoint) -
          pointVelocity(actuator.sliderBody, sliderPoint);
      const JPH::Vec3 axisVelocity =
          bodyInterface.GetAngularVelocity(actuator.sliderBody)
              .Cross(sliderAxis);
      const float lengthVelocity =
          toJolt(state.lengthByVector).Dot(vectorVelocity) +
          toJolt(state.lengthByAxis).Dot(axisVelocity);

      const float control = phPhysicsActuatorControl(
          actuator.type, actuator.control, actuator.controlMin,
          actuator.controlMax, actuator.gain, actuator.bias);
      float effort = control;
      if (actuator.type == PhPhysicsActuatorType::Position)
        effort = actuator.gain * (control - state.length) -
                 actuator.damping * lengthVelocity;
      else if (actuator.type == PhPhysicsActuatorType::Velocity)
        effort = actuator.gain * (control - lengthVelocity);

      const JPH::Vec3 crankForce = toJolt(state.lengthByVector) * effort;
      const JPH::Vec3 axisTorque =
          sliderAxis.Cross(toJolt(state.lengthByAxis)) * effort;
      if (actuator.crankDynamic)
        bodyInterface.AddForce(actuator.crankBody, crankForce, crankPoint);
      if (actuator.sliderDynamic) {
        bodyInterface.AddForce(actuator.sliderBody, -crankForce, sliderPoint);
        bodyInterface.AddTorque(actuator.sliderBody, axisTorque);
      }
    }
  }

  // Direct torque/force for Motor-type joint actuators, applied every physics
  // substep (a constant drive, unlike the constraint-level servos above which
  // Jolt itself re-applies every substep on its own).
  void applyJointMotorForces() {
    if (motorForceByJoint.empty() && jointVelocityDrives.empty() &&
        bodyWrenches.empty())
      return;
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (const auto &wrench : bodyWrenches) {
      JPH::RVec3 position;
      JPH::Quat rotation;
      bodyInterface.GetPositionAndRotation(wrench.body, position, rotation);
      bodyInterface.AddForce(wrench.body, rotation * wrench.force,
                             position + rotation * wrench.point);
      bodyInterface.AddTorque(wrench.body, rotation * wrench.torque);
    }
    for (const auto &m : motorForceByJoint) {
      if (m.linear)
        bodyInterface.AddForce(m.body, m.axis * m.magnitude);
      else
        bodyInterface.AddTorque(m.body, m.axis * m.magnitude);
    }
    for (const auto &drive : jointVelocityDrives) {
      const JPH::Vec3 childVelocity =
          drive.linear ? bodyInterface.GetLinearVelocity(drive.child)
                       : bodyInterface.GetAngularVelocity(drive.child);
      const JPH::Vec3 parentVelocity =
          drive.linear ? bodyInterface.GetLinearVelocity(drive.parent)
                       : bodyInterface.GetAngularVelocity(drive.parent);
      const float effort =
          drive.gain *
          (drive.target - (childVelocity - parentVelocity).Dot(drive.axis));
      if (drive.linear) {
        bodyInterface.AddForce(drive.child, drive.axis * effort);
        bodyInterface.AddForce(drive.parent, -drive.axis * effort);
      } else {
        bodyInterface.AddTorque(drive.child, drive.axis * effort);
        bodyInterface.AddTorque(drive.parent, -drive.axis * effort);
      }
    }
  }

  // Snapshot the adhesion actuators' effective force (gain * clamped control)
  // so step() can apply it without the snapshot in hand.
  void captureAdhesion(const PhPhysicsSceneSnapshot &snapshot) {
    std::lock_guard lock(contactMutex);
    adhesionForceByBody.clear();
    for (const auto &act : snapshot.actuators) {
      if (act.target != PhPhysicsActuatorTarget::Body || act.gain == 0.0f)
        continue;
      float ctrl = act.control;
      if (act.ctrlMin != act.ctrlMax)
        ctrl = std::clamp(ctrl, act.ctrlMin, act.ctrlMax);
      const float force = act.gain * ctrl;
      if (force != 0.0f && bodiesById.count(act.targetId))
        adhesionForceByBody[act.targetId] = force;
    }
  }

  void clearAdhesionContacts() {
    std::lock_guard lock(contactMutex);
    adhesionContactsByBody.clear();
  }

  void clearTactileContacts() {
    std::lock_guard lock(contactMutex);
    tactileContacts.clear();
  }

  // Pull each adhesion body toward its contacts, sharing the force across them,
  // with an equal-and-opposite pull on any dynamic partner so it is carried.
  void applyAdhesion(float timestep) {
    std::lock_guard lock(contactMutex);
    if (adhesionForceByBody.empty() || adhesionContactsByBody.empty())
      return;
    auto &bodyInterface = physics.GetBodyInterfaceNoLock();
    for (auto &[bodyId, contacts] : adhesionContactsByBody) {
      auto force = adhesionForceByBody.find(bodyId);
      if (force == adhesionForceByBody.end() || contacts.empty())
        continue;
      auto record = bodiesById.find(bodyId);
      if (record == bodiesById.end())
        continue;
      const float per =
          force->second * timestep / static_cast<float>(contacts.size());
      for (const auto &contact : contacts) {
        const JPH::Vec3 impulse =
            contact.dir.NormalizedOr(JPH::Vec3::sZero()) * per;
        bodyInterface.AddImpulse(record->second.joltId, impulse, contact.point);
        auto other = bodiesById.find(contact.otherBodyId);
        if (other != bodiesById.end() &&
            other->second.motion == PhPhysicsBodyMotion::Dynamic)
          bodyInterface.AddImpulse(other->second.joltId, -impulse,
                                   contact.point);
      }
    }
  }

  // Damping and stiffness describe the degree of freedom itself; Jolt carries
  // them as spring settings on the limits plus a motor for driven joints.
  static JPH::Ref<JPH::Constraint> socket(JPH::Body &parent, JPH::Body &child,
                                          JPH::RVec3Arg anchor,
                                          JPH::Vec3Arg axis,
                                          JPH::QuatArg toZero,
                                          const PhPhysicsJointDesc &joint) {
    JPH::SwingTwistConstraintSettings settings;
    settings.mPosition1 = settings.mPosition2 = anchor;
    settings.mTwistAxis2 = axis;
    settings.mPlaneAxis2 = axis.GetNormalizedPerpendicular();
    settings.mTwistAxis1 = toZero * settings.mTwistAxis2;
    settings.mPlaneAxis1 = toZero * settings.mPlaneAxis2;
    const auto limit = [](float angle) {
      return angle > 0.0f ? std::min(angle, JPH::JPH_PI) : JPH::JPH_PI;
    };
    settings.mNormalHalfConeAngle = settings.mPlaneHalfConeAngle =
        limit(joint.swingLimit);
    settings.mTwistMaxAngle = limit(joint.twistLimit);
    settings.mTwistMinAngle = -settings.mTwistMaxAngle;
    drag(settings.mSwingMotorSettings, joint.damping);
    drag(settings.mTwistMotorSettings, joint.damping);
    auto *made = static_cast<JPH::SwingTwistConstraint *>(
        settings.Create(parent, child));
    if (joint.damping > 0.0f) {
      made->SetSwingMotorState(JPH::EMotorState::PositionAndVelocity);
      made->SetTwistMotorState(JPH::EMotorState::PositionAndVelocity);
    }
    return made;
  }
  // A motor that goes nowhere and resists by how fast it is turned. ⚠️ Only as
  // PositionAndVelocity: for Position, Jolt asks for a stiffness.
  static void drag(JPH::MotorSettings &motor, float damping) {
    motor.mSpringSettings.mMode = JPH::ESpringMode::StiffnessAndDamping;
    motor.mSpringSettings.mStiffness = 0.0f;
    motor.mSpringSettings.mDamping = damping;
  }

  static void applyDrive(JPH::MotorSettings &motor, JPH::SpringSettings &spring,
                         const PhPhysicsJointDesc &joint) {
    if (joint.stiffness > 0.0f || joint.damping > 0.0f) {
      spring.mMode = JPH::ESpringMode::StiffnessAndDamping;
      spring.mStiffness = joint.stiffness;
      spring.mDamping = joint.damping;
    }
    if (joint.motorEnabled && joint.motorStrength > 0.0f) {
      motor.mSpringSettings.mMode = JPH::ESpringMode::StiffnessAndDamping;
      motor.mSpringSettings.mStiffness = joint.motorStrength;
      motor.mSpringSettings.mDamping = joint.damping;
    }
  }

  bool topologyMatches(const PhPhysicsSceneSnapshot &snapshot) const {
    return topology == topologyOf(snapshot);
  }

  JoltRuntimeGuard runtime;
  PhPhysicsWorldDesc desc;
  SingleBroadPhaseLayer broadPhaseLayer;
  ObjectVsBroadPhaseFilter objectVsBroadPhaseFilter;
  ObjectPairFilter objectPairFilter;
  JPH::TempAllocatorImpl tempAllocator;
  JPH::JobSystemThreadPool jobSystem;
  // Reached only through the NoLock body interfaces: every call is on this
  // world's thread and outside physics.Update(), and the contact callbacks use
  // only the bodies Jolt hands them. The locking ones map bodies onto a pool of
  // 2 mutexes per core: touching one body while holding another throws
  // "Resource deadlock avoided" when the two share a mutex, which only a
  // machine with few cores makes likely.
  JPH::PhysicsSystem physics;
  ContactSink contactSink;
  std::unordered_map<std::string, BodyRecord> bodiesById;
  std::unordered_map<std::string, DeformableRecord> deformablesById;
  std::unordered_map<JPH::BodyID, std::string> bodyIdsByJolt;
  std::unordered_set<uint64_t> passingBodyPairs;
  std::vector<JPH::Ref<JPH::Constraint>> constraints;
  std::vector<JointLoad> loads;
  std::unordered_set<std::string> brokenJoints;
  PhPhysicsBodyChanges bodyChanges;
  // Of what each body that tells is struck with: guarded by contactMutex.
  struct Struck {
    JPH::BodyID one, two;
    PhVector3f normal; // from `one` to `two`
    float whole = 0.0f;
    std::vector<std::pair<PhVector3f, float>> points;
  };
  std::vector<Struck> struck; // in the step under way, a manifold each
  PhPhysicsHits hits;
  float timestep = 0.0f;
  std::unordered_map<std::string, HingeRecord> hingesByJointId;
  // Hinge and slider constraints, keyed by joint id, for actuators that drive
  // a joint (MuJoCo's <position>/<velocity>/<motor>) rather than a body
  // (adhesion) or a pair of joints (coupling). axis/child are world-space at
  // creation and the driven body, used to apply a raw Motor-type (torque or
  // force) actuator directly when a constraint-level motor is not the right
  // fit for it.
  std::unordered_map<std::string, JointConstraintRecord> jointConstraintsById;
  // Raw torque/force for Motor-type joint actuators (rebuilt each
  // syncFromScene by applyJointActuators, consumed each substep by
  // applyJointMotorForces).
  std::vector<JointMotorForce> motorForceByJoint;
  // Wrench actuators' pushes (rebuilt each syncFromScene, applied each
  // substep with the motor forces).
  std::vector<BodyWrench> bodyWrenches;
  std::vector<JointVelocityDrive> jointVelocityDrives;
  std::vector<SpatialTendonActuator> spatialTendonActuators;
  std::vector<SliderCrankActuator> sliderCrankActuators;
  std::unordered_map<std::string, SpatialTendonState> spatialTendonStates;
  std::vector<CouplingRecord> jointCouplings;
  std::unordered_map<std::string, PhCollisionShapeDesc> shapesById;
  // Of the meshes that are told of, each with the material that is in it.
  std::map<
      std::pair<std::shared_ptr<const PhMesh3d>, const JPH::PhysicsMaterial *>,
      JPH::RefConst<JPH::Shape>>
      hulls;
  std::unordered_map<std::string, PhPhysicsMaterialDesc> materialsById;
  std::unordered_map<std::string, JPH::RefConst<JPH::PhysicsMaterial>>
      joltMaterialsByColliderId;
  std::unordered_map<const JPH::PhysicsMaterial *, PhPhysicsMaterialDesc>
      materialDescsByJolt;
  std::unordered_map<const JPH::PhysicsMaterial *, PhPhysicsColliderDesc>
      colliderDescsByJolt;
  std::unordered_map<std::string, std::vector<PhPhysicsColliderDesc>>
      collidersByBodyId;
  std::mutex contactMutex;
  std::vector<PhPhysicsContactEvent> contactEvents;
  std::vector<PhPhysicsContactEvent> tactileContacts;
  std::vector<PhPhysicsTactileSensorDesc> tactileSensors;
  std::vector<PlaneSurface> planeSurfaces;
  std::vector<StaticBoxSurface> staticBoxSurfaces;
  uint64_t topology = 0;
  uint64_t structure = 0; // of the snapshot it has
  // The record of each of its bodies.
  std::vector<BodyRecord *> bodies;
  bool denseVolumetricDeformable = false;

  // Adhesion actuators: target body -> maximum force (gain * clamped control).
  // Each step the body's live contacts pull it toward what it touches, so a
  // driven body sticks to and can carry the surfaces it is in contact with --
  // Jolt has no native adhesion, so this reproduces the effect via impulses.
  std::unordered_map<std::string, float> adhesionForceByBody;
  struct AdhesionContact {
    std::string otherBodyId;
    JPH::Vec3 dir; // world direction from the target toward the other body
    JPH::RVec3 point;
  };
  std::unordered_map<std::string, std::vector<AdhesionContact>>
      adhesionContactsByBody;
};

PhJoltWorld::PhJoltWorld(const PhPhysicsWorldDesc &desc)
    : _impl(std::make_unique<Impl>(desc)) {}

PhJoltWorld::~PhJoltWorld() = default;

void PhJoltWorld::rebuild(const PhPhysicsSceneSnapshot &snapshot) {
  _impl->rebuildFromSnapshot(snapshot);
}

void PhJoltWorld::syncFromScene(const PhPhysicsSceneSnapshot &snapshot) {
  // Nothing but how the bodies move, and what moves them, is another.
  const bool isSame =
      snapshot.structure && snapshot.structure == _impl->structure;
  if (!isSame) {
    const auto grounds = _impl->changedGrounds(snapshot);
    if ((!_impl->topologyMatches(snapshot) && !_impl->changeBodies(snapshot)) ||
        !_impl->breakJoints(snapshot)) {
      _impl->rebuildFromSnapshot(snapshot);
      _impl->kick(snapshot);
      return;
    }
    _impl->buildMaps(snapshot);
    if (!_impl->changeShapes(snapshot, grounds)) {
      _impl->rebuildFromSnapshot(snapshot);
      _impl->kick(snapshot);
      return;
    }
    _impl->matchBodies(snapshot);
    _impl->structure = snapshot.structure;
    for (auto &load : _impl->loads)
      load.canBreak = false;
    for (const auto &joint : snapshot.joints)
      if (joint.breakForce > 0.0f || joint.breakTorque > 0.0f)
        for (auto &load : _impl->loads)
          if (std::ranges::count(load.jointIds, joint.jointId))
            load.canBreak = true;
  }
  _impl->objectPairFilter.setMode(snapshot.world.collisionFilterMode);
  _impl->captureAdhesion(snapshot);
  _impl->applyJointActuators(snapshot);
  _impl->configureSpatialTendonActuators(snapshot);
  _impl->configureSliderCrankActuators(snapshot);
  _impl->physics.SetGravity(toJolt(snapshot.world.gravity));

  for (const auto &deformable : snapshot.deformables)
    if (const auto found = _impl->deformablesById.find(deformable.deformableId);
        found != _impl->deformablesById.end())
      found->second.pulls = deformable.pulls;
  auto &bodyInterface = _impl->physics.GetBodyInterfaceNoLock();
  for (size_t i = 0; i < snapshot.bodies.size(); ++i) {
    if (!_impl->bodies[i])
      continue;
    const PhPhysicsBodyDesc &body = snapshot.bodies[i];
    auto &record = *_impl->bodies[i];
    if (isSame && body.motion != PhPhysicsBodyMotion::Kinematic) {
      record.fluidDesc.pull = body.pull;
      continue;
    }
    record.fluidDesc = body;
    if (body.motion == PhPhysicsBodyMotion::Static) {
      bodyInterface.SetPositionAndRotationWhenChanged(
          record.joltId, toJoltPosition(body.worldTransform.position()),
          toJolt(body.worldTransform.rotation()),
          JPH::EActivation::DontActivate);
    } else if (body.motion == PhPhysicsBodyMotion::Kinematic) {
      bodyInterface.MoveKinematic(
          record.joltId, toJoltPosition(body.worldTransform.position()),
          toJolt(body.worldTransform.rotation()), 1.0f / 60.0f);
    }
    bodyInterface.SetGravityFactor(record.joltId, body.gravityScale);
    JPH::BodyLockWrite lock(_impl->physics.GetBodyLockInterfaceNoLock(),
                            record.joltId);
    if (lock.Succeeded() && lock.GetBody().GetMotionProperties()) {
      auto *motion = lock.GetBody().GetMotionProperties();
      motion->SetLinearDamping(std::max(0.0f, body.linearDamping));
      motion->SetAngularDamping(std::max(0.0f, body.angularDamping));
    }
  }
  _impl->kick(snapshot);
}

void PhJoltWorld::step(double fixedDt) {
  if (fixedDt <= 0.0)
    return;
  const int steps =
      phPhysicsSubstepCount(_impl->desc, fixedDt, _impl->longestStep());
  const float timestep = static_cast<float>(fixedDt / steps);
  for (int step = 0; step < steps; ++step) {
    _impl->applyFluidForces();
    _impl->applyPulls(timestep);
    _impl->applyDeformablePulls(timestep);
    _impl->applyDeformablePins();
    _impl->applyDeformableFluidDrag(timestep);
    _impl->applyDeformableWind(timestep);
    _impl->applyJointMotorForces();
    _impl->applySpatialTendonActuators(timestep);
    _impl->applySliderCrankActuators();
    _impl->resetContactSupport();
    _impl->clearAdhesionContacts();
    _impl->clearTactileContacts();
    _impl->applyInterpolatedShapeMatching(timestep, true);
    _impl->captureSurfaceContactState();
    _impl->timestep = timestep;
    _impl->physics.Update(timestep, 1, &_impl->tempAllocator,
                          &_impl->jobSystem);
    _impl->measureLoads(timestep);
    _impl->takeHits();
    _impl->keepVolumes(timestep);
    _impl->resolveSurfaceRigidContacts();
    _impl->stabilizeBoxesInDeformableGrips(timestep);
    _impl->stabilizeDirectShapeMatchedVolumesOnContact(timestep);
    _impl->dampDirectShapeMatchedVolumesAtStaticObstacles(timestep);
    _impl->applyInterpolatedShapeMatching(timestep, true);
    _impl->applyInterpolatedShapeMatching(timestep, false);
    _impl->stabilizeClosedCablePulleys();
    _impl->stabilizeCompoundJointVelocities();
    _impl->resolveCableCylinderContacts();
    _impl->stabilizeVolumetricDeformablesOnPlane(timestep);
    _impl->applyJointCouplings(timestep);
    _impl->applyAdhesion(timestep);
    _impl->allowSleepingNearPlane();
    _impl->removeSmallSeparatingVelocity();
    _impl->applyDeformablePins();
    _impl->stabilizeCompoundJointVelocities();
  }
}

void PhJoltWorld::writeBack(PhPhysicsWriteBack &out) {
  _impl->hits.take(out.hits);
  for (auto &load : _impl->loads) {
    if (load.canBreak)
      for (const std::string &id : load.jointIds)
        out.joints.push_back({id, load.force, load.torque});
    load.force = load.torque = 0.0f;
  }
  auto &bodyInterface = _impl->physics.GetBodyInterfaceNoLock();
  out.bodies.reserve(out.bodies.size() + _impl->bodiesById.size());
  for (const auto &[_, record] : _impl->bodiesById) {
    if (record.motion == PhPhysicsBodyMotion::Static)
      continue;

    JPH::RVec3 position;
    JPH::Quat rotation;
    JPH::Vec3 linearVelocity;
    JPH::Vec3 angularVelocity;
    bodyInterface.GetPositionAndRotation(record.joltId, position, rotation);
    bodyInterface.GetLinearAndAngularVelocity(record.joltId, linearVelocity,
                                              angularVelocity);

    PhPhysicsBodyWriteBack &body = out.bodies.emplace_back();
    body.bodyId = record.bodyId;
    body.nodeId = record.nodeId;
    body.worldTransform = toPhTransform(position, rotation);
    body.transformIsWorld = true;
    body.hasTransform = true;
    body.linearVelocity = toPh(linearVelocity);
    body.angularVelocity = toPh(angularVelocity);
    body.hasVelocity = true;
  }
  for (const auto &[_, record] : _impl->deformablesById) {
    JPH::BodyLockRead lock(_impl->physics.GetBodyLockInterfaceNoLock(),
                           record.joltId);
    if (!lock.Succeeded() || !lock.GetBody().IsSoftBody())
      continue;
    const auto *motion = static_cast<const JPH::SoftBodyMotionProperties *>(
        lock.GetBody().GetMotionProperties());
    if (!motion)
      continue;
    const JPH::RMat44 transform = lock.GetBody().GetCenterOfMassTransform();
    PhPhysicsDeformableWriteBack deformable;
    deformable.deformableId = record.deformableId;
    deformable.nodeId = record.nodeId;
    deformable.worldVertices.reserve(motion->GetVertices().size());
    for (const auto &vertex : motion->GetVertices())
      deformable.worldVertices.push_back(toPh(transform * vertex.mPosition));
    out.deformables.push_back(std::move(deformable));
  }
  std::vector<PhPhysicsContactEvent> contacts;
  {
    std::lock_guard lock(_impl->contactMutex);
    contacts = _impl->tactileContacts;
  }
  for (const auto &sensorDesc : _impl->tactileSensors) {
    auto body = _impl->bodiesById.find(sensorDesc.bodyId);
    if (body == _impl->bodiesById.end())
      continue;
    JPH::RVec3 position;
    JPH::Quat rotation;
    bodyInterface.GetPositionAndRotation(body->second.joltId, position,
                                         rotation);
    PhPhysicsTactileSensorWriteBack sensor;
    sensor.sensorId = sensorDesc.sensorId;
    sensor.nodeId = sensorDesc.nodeId;
    sensor.values = phPhysicsSampleTactile(
        sensorDesc, toPhTransform(position, rotation), contacts);
    out.tactileSensors.push_back(std::move(sensor));
  }
}

PhPhysicsRaycastResult
PhJoltWorld::raycast(const PhPhysicsRaycastQuery &query) {
  PhPhysicsRaycastResult result;
  if (query.distance <= 0.0f || query.direction.squaredNorm() <= 0.0f)
    return result;

  const auto direction = query.direction.normalized();
  JPH::RRayCast ray(toJoltPosition(query.origin),
                    toJolt(direction * query.distance));
  JPH::RayCastResult hit;
  if (!_impl->physics.GetNarrowPhaseQuery().CastRay(ray, hit))
    return result;

  auto recordNameIt = _impl->bodyIdsByJolt.find(hit.mBodyID);
  if (recordNameIt == _impl->bodyIdsByJolt.end())
    return result;
  auto recordIt = _impl->bodiesById.find(recordNameIt->second);
  if (recordIt == _impl->bodiesById.end())
    return result;

  result.hit = true;
  result.closest.bodyId = recordIt->second.bodyId;
  result.closest.nodeId = recordIt->second.nodeId;
  result.closest.colliderId = recordIt->second.colliderId;
  result.closest.distance = hit.mFraction * query.distance;
  result.closest.position = query.origin + direction * result.closest.distance;
  return result;
}

std::vector<PhPhysicsContactEvent> PhJoltWorld::drainContactEvents() {
  std::lock_guard lock(_impl->contactMutex);
  auto events = std::move(_impl->contactEvents);
  _impl->contactEvents.clear();
  return events;
}
