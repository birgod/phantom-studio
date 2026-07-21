#include "PhJoltWorld.hpp"
#include <PhMesh3d.hpp>
#include <numbers>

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
#include <Jolt/Physics/Collision/PhysicsMaterialSimple.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/GearConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/PlaneShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/RegisterTypes.h>
// clang-format on
#include <algorithm>
#include <cmath>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <utility>

namespace {
constexpr JPH::uint cMaxBodies = 65536;
constexpr JPH::uint cNumBodyMutexes = 0;
constexpr JPH::uint cMaxBodyPairs = 65536;
constexpr JPH::uint cMaxContactConstraints = 10240;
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
    return (a.layer & b.mask) != 0 && (b.layer & a.mask) != 0;
  }

private:
  struct Policy {
    uint32_t layer = 0;
    uint32_t mask = 0;
  };
  std::vector<Policy> _policies{{}};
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

std::string topologyOf(const PhPhysicsSceneSnapshot &snapshot) {
  std::ostringstream stream;
  for (const auto &shape : snapshot.shapes)
    stream << 's' << shape.shapeId << ':' << static_cast<int>(shape.type) << ':'
           << shape.halfExtents.transpose() << ':' << shape.radius << ':'
           << shape.height << ':' << shape.mesh.get() << ';';
  for (const auto &collider : snapshot.colliders)
    stream << 'c' << collider.colliderId << ':' << collider.bodyId << ':'
           << collider.shapeId << ':' << collider.materialId << ':'
           << collider.trigger << ':' << collider.layer << ':' << collider.mask
           << ':' << collider.contactMargin << ':'
           << collider.localTransform.position().transpose() << ':'
           << collider.localTransform.rotation().w() << ':'
           << collider.localTransform.rotation().x() << ':'
           << collider.localTransform.rotation().y() << ':'
           << collider.localTransform.rotation().z() << ';';
  for (const auto &body : snapshot.bodies)
    stream << 'b' << body.bodyId << ':' << body.nodeId << ':'
           << static_cast<int>(body.motion) << ':' << body.mass << ':'
           << body.centerOfMass.transpose() << ':'
           << body.inertiaDiagonal.transpose() << ':'
           << body.inertiaRotation.w() << ':' << body.inertiaRotation.x() << ':'
           << body.inertiaRotation.y() << ':' << body.inertiaRotation.z() << ':'
           << body.lockFlags << ':' << body.continuousCollision << ':'
           << body.sleepEnabled << ';';
  for (const auto &joint : snapshot.joints)
    stream << 'j' << joint.jointId << ':' << joint.bodyId << ':'
           << joint.connectedBodyId << ':' << static_cast<int>(joint.type)
           << ':' << joint.anchor.transpose() << ':' << joint.axis.transpose()
           << ':' << joint.lowerLimit << ':' << joint.upperLimit << ':'
           << joint.stiffness << ':' << joint.damping << ';';
  for (const auto &tendon : snapshot.tendons) {
    stream << 't' << tendon.tendonId << ':' << tendon.minLength << ':'
           << tendon.maxLength;
    for (const auto &attachment : tendon.attachments)
      stream << ':' << attachment.bodyId << ':'
             << attachment.localAnchor.transpose();
    for (const auto &term : tendon.jointTerms)
      stream << ':' << term.jointId << ':' << term.coefficient;
    stream << ';';
  }
  for (const auto &material : snapshot.materials)
    stream << 'm' << material.materialId << ':' << material.friction << ':'
           << material.rollingFriction << ':' << material.torsionalFriction
           << ':' << material.restitution << ';';
  return stream.str();
}
} // namespace

struct PhJoltWorld::Impl {
  struct BodyRecord {
    std::string bodyId;
    std::string nodeId;
    std::string colliderId;
    PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Static;
    bool fluidInteraction = false;
    float fluidDensity = 0.0f;
    float fluidViscosity = 0.0f;
    float mass = 0.0f;
    JPH::Vec3 projectedAreas = JPH::Vec3::sZero();
    JPH::Vec3 thinAxis = JPH::Vec3::sZero();
    float displacedVolume = 0.0f;
    float characteristicRadius = 0.0f;
    float directStaticUpSupportAlignment = 0.0f;
    bool thin = false;
    bool sleepEnabled = true;
    JPH::BodyID joltId;
  };

  struct PlaneSurface {
    JPH::RVec3 point;
    JPH::Vec3 normal;
  };

  class ContactSink final : public JPH::ContactListener {
  public:
    explicit ContactSink(Impl &owner) : _owner(owner) {}

    void OnContactAdded(const JPH::Body &bodyA, const JPH::Body &bodyB,
                        const JPH::ContactManifold &manifold,
                        JPH::ContactSettings &settings) override {
      _owner.configureContactResponse(bodyA, bodyB, manifold, settings);
      _owner.recordContact(bodyA.GetID(), bodyB.GetID(), manifold, true);
    }

    void OnContactPersisted(const JPH::Body &bodyA, const JPH::Body &bodyB,
                            const JPH::ContactManifold &manifold,
                            JPH::ContactSettings &settings) override {
      _owner.configureContactResponse(bodyA, bodyB, manifold, settings);
      _owner.recordContact(bodyA.GetID(), bodyB.GetID(), manifold, false);
    }

  private:
    Impl &_owner;
  };

  explicit Impl(const PhPhysicsWorldDesc &worldDesc)
      : runtime(), desc(worldDesc), tempAllocator(cTempAllocatorSize),
        jobSystem(
            JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers,
            std::max(1, static_cast<int>(std::thread::hardware_concurrency()) -
                            1)),
        contactSink(*this) {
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
    settings.mManifoldToleranceSq = 1.0e-8f;
    settings.mMaxPenetrationDistance = 0.002f;
    settings.mContactPointPreserveLambdaMaxDistSq = 2.5e-7f;
    settings.mNumVelocitySteps = 20;
    settings.mNumPositionSteps = 4;
    settings.mTimeBeforeSleep = 0.1f;
    settings.mPointVelocitySleepThreshold = 0.05f;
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
  }

  void clearBodies() {
    auto &bodyInterface = physics.GetBodyInterface();
    for (const auto &[_, record] : bodiesById) {
      if (!record.joltId.IsInvalid()) {
        bodyInterface.RemoveBody(record.joltId);
        bodyInterface.DestroyBody(record.joltId);
      }
    }
    bodiesById.clear();
    bodyIdsByJolt.clear();
    contactEvents.clear();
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
    if (publishEvent) {
      PhPhysicsContactEvent event;
      event.bodyA = recordA->second.bodyId;
      event.bodyB = recordB->second.bodyId;
      event.colliderA = recordA->second.colliderId;
      event.colliderB = recordB->second.colliderId;
      event.normal = toPh(manifold.mWorldSpaceNormal);
      if (manifold.mRelativeContactPointsOn1.size() > 0)
        event.point = toPh(manifold.GetWorldSpaceContactPointOn1(0));
      contactEvents.push_back(std::move(event));
    }
  }

  void configureContactResponse(const JPH::Body &bodyA, const JPH::Body &bodyB,
                                const JPH::ContactManifold &manifold,
                                JPH::ContactSettings &settings) const {
    constexpr float faceInverseInertiaScale = 4.0f;
    constexpr float edgeInverseInertiaScale = 24.0f;
    const auto scaleFor = [&](const JPH::Body &body) {
      const auto idIt = bodyIdsByJolt.find(body.GetID());
      if (idIt == bodyIdsByJolt.end())
        return 1.0f;
      const auto recordIt = bodiesById.find(idIt->second);
      if (recordIt == bodiesById.end() || !recordIt->second.thin)
        return 1.0f;
      const JPH::Vec3 broadFaceNormal =
          body.GetRotation() * recordIt->second.thinAxis;
      const float faceAlignment =
          std::abs(broadFaceNormal.Dot(manifold.mWorldSpaceNormal));
      return faceAlignment > 0.995f ? faceInverseInertiaScale
                                    : edgeInverseInertiaScale;
    };
    settings.mInvInertiaScale1 = scaleFor(bodyA);
    settings.mInvInertiaScale2 = scaleFor(bodyB);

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
    settings.mCombinedFriction =
        phPhysicsCombineMaterialValue(frictionA, frictionB, 10.0f);
    settings.mCombinedRestitution =
        phPhysicsCombineMaterialValue(restitutionA, restitutionB, 1.0f);
  }

  void resetContactSupport() {
    for (auto &[_, record] : bodiesById)
      record.directStaticUpSupportAlignment = 0.0f;
  }

  void allowSleepingNearPlane() {
    auto &bodyLock = physics.GetBodyLockInterface();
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
    auto &bodyInterface = physics.GetBodyInterface();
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
    const auto *vertices = reinterpret_cast<const PhMesh3d::Vertex *>(
        mesh->getVertexData().data());
    points.reserve(mesh->getVertexCount());
    for (uint32_t i = 0; i < mesh->getVertexCount(); ++i)
      points.push_back(JPH::Vec3(vertices[i].position.x(),
                                 vertices[i].position.y(),
                                 vertices[i].position.z()));
    return points;
  }

  static bool meshTriangles(const std::shared_ptr<const PhMesh3d> &mesh,
                            JPH::VertexList &outVertices,
                            JPH::IndexedTriangleList &outTriangles) {
    if (!mesh || !mesh->isValid() || mesh->getIndexCount() < 3)
      return false;
    const auto *vertices = reinterpret_cast<const PhMesh3d::Vertex *>(
        mesh->getVertexData().data());
    for (uint32_t i = 0; i < mesh->getVertexCount(); ++i)
      outVertices.push_back(JPH::Float3(vertices[i].position.x(),
                                        vertices[i].position.y(),
                                        vertices[i].position.z()));
    const auto *indices =
        reinterpret_cast<const uint32_t *>(mesh->getIndexData().data());
    for (uint32_t i = 0; i + 2 < mesh->getIndexCount(); i += 3)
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
      auto points = meshPoints(desc.mesh);
      if (points.empty())
        return {};
      result = JPH::ConvexHullShapeSettings(points, 0.0f, material).Create();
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
    case PhCollisionShapeType::HeightField:
      return {}; // no height data reaches the backend yet
    }
    return result.IsValid() ? result.Get() : JPH::RefConst<JPH::Shape>();
  }

  JPH::RefConst<JPH::Shape>
  createBodyShape(const std::vector<PhPhysicsColliderDesc> &colliders,
                  std::string &primaryColliderId, bool &sensor) {
    std::vector<std::pair<PhPhysicsColliderDesc, JPH::RefConst<JPH::Shape>>>
        shapes;
    for (const auto &collider : colliders) {
      auto shapeIt = shapesById.find(collider.shapeId);
      if (shapeIt == shapesById.end())
        continue;
      const auto materialIt = joltMaterialsById.find(collider.materialId);
      const JPH::PhysicsMaterial *material =
          materialIt != joltMaterialsById.end() ? materialIt->second.GetPtr()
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
    shapesById.clear();
    materialsById.clear();
    materialDescsByJolt.clear();
    collidersByBodyId.clear();
    planeSurfaces.clear();

    for (const auto &shape : snapshot.shapes)
      shapesById[shape.shapeId] = shape;
    std::unordered_map<std::string, JPH::RefConst<JPH::PhysicsMaterial>>
        nextJoltMaterials;
    for (const auto &material : snapshot.materials) {
      materialsById[material.materialId] = material;
      JPH::RefConst<JPH::PhysicsMaterial> joltMaterial;
      auto existing = joltMaterialsById.find(material.materialId);
      if (existing != joltMaterialsById.end())
        joltMaterial = existing->second;
      else
        joltMaterial = new JPH::PhysicsMaterialSimple(material.materialId,
                                                      JPH::Color::sGrey);
      materialDescsByJolt[joltMaterial.GetPtr()] = material;
      nextJoltMaterials[material.materialId] = std::move(joltMaterial);
    }
    joltMaterialsById = std::move(nextJoltMaterials);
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
        if (shape == shapesById.end() ||
            shape->second.type != PhCollisionShapeType::Plane)
          continue;
        const PhTransformf world =
            body.worldTransform * collider.localTransform;
        planeSurfaces.push_back(
            {toJoltPosition(world.position()),
             toJolt(world.rotation() * PhVector3f::UnitY())});
      }
    }
  }

  void rebuildFromSnapshot(const PhPhysicsSceneSnapshot &snapshot) {
    clearConstraints();
    clearBodies();
    buildMaps(snapshot);
    topology = topologyOf(snapshot);
    physics.SetGravity(toJolt(desc.gravity));
    objectPairFilter.reset();

    auto &bodyInterface = physics.GetBodyInterface();
    for (const auto &body : snapshot.bodies) {
      auto colliderIt = collidersByBodyId.find(body.bodyId);
      if (colliderIt == collidersByBodyId.end())
        continue;

      std::string primaryColliderId;
      bool sensor = false;
      auto shape =
          createBodyShape(colliderIt->second, primaryColliderId, sensor);
      if (!shape)
        continue;
      uint32_t layer = 0;
      uint32_t mask = 0;
      for (const auto &collider : colliderIt->second) {
        layer |= collider.layer & 0x7fffu;
        mask |= collider.mask & 0x7fffu;
      }
      const JPH::ObjectLayer objectLayer =
          objectPairFilter.registerPolicy(layer, mask);
      const bool hasExplicitInertia = body.inertiaDiagonal.x() > 0.0f &&
                                      body.inertiaDiagonal.y() > 0.0f &&
                                      body.inertiaDiagonal.z() > 0.0f;
      if (body.motion == PhPhysicsBodyMotion::Dynamic && hasExplicitInertia) {
        const JPH::Vec3 centerOffset =
            toJolt(body.centerOfMass) - shape->GetCenterOfMass();
        if (centerOffset.LengthSq() > 1.0e-12f) {
          auto offsetResult =
              JPH::OffsetCenterOfMassShapeSettings(centerOffset, shape.GetPtr())
                  .Create();
          if (offsetResult.IsValid())
            shape = offsetResult.Get();
        }
      }
      const JPH::Vec3 shapeDimensions = shape->GetLocalBounds().GetSize();
      const float smallestDimension =
          std::min({shapeDimensions.GetX(), shapeDimensions.GetY(),
                    shapeDimensions.GetZ()});
      const float largestDimension =
          std::max({shapeDimensions.GetX(), shapeDimensions.GetY(),
                    shapeDimensions.GetZ()});
      const bool thin = smallestDimension < largestDimension * 0.02f;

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
        if (body.fluidInteraction) {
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
        continue;

      BodyRecord record;
      record.bodyId = body.bodyId;
      record.nodeId = body.nodeId;
      record.colliderId = primaryColliderId;
      record.motion = effectiveMotion;
      record.sleepEnabled = body.sleepEnabled;
      record.fluidInteraction = body.fluidInteraction;
      record.fluidDensity = body.fluidDensity;
      record.fluidViscosity = body.fluidViscosity;
      record.mass = effectiveMotion == PhPhysicsBodyMotion::Dynamic
                        ? positive(body.mass, 0.001f)
                        : 0.0f;
      if (effectiveMotion == PhPhysicsBodyMotion::Dynamic) {
        record.projectedAreas =
            JPH::Vec3(shapeDimensions.GetY() * shapeDimensions.GetZ(),
                      shapeDimensions.GetX() * shapeDimensions.GetZ(),
                      shapeDimensions.GetX() * shapeDimensions.GetY());
        record.displacedVolume = shapeDimensions.GetX() *
                                 shapeDimensions.GetY() *
                                 shapeDimensions.GetZ();
        record.characteristicRadius = 0.5f * largestDimension;
        record.thin = thin;
        if (smallestDimension == shapeDimensions.GetX())
          record.thinAxis = JPH::Vec3::sAxisX();
        else if (smallestDimension == shapeDimensions.GetY())
          record.thinAxis = JPH::Vec3::sAxisY();
        else
          record.thinAxis = JPH::Vec3::sAxisZ();
      }
      record.joltId = joltId;
      bodyIdsByJolt[joltId] = body.bodyId;
      bodiesById[body.bodyId] = std::move(record);
    }

    createConstraints(snapshot);
    createTendons(snapshot);
    physics.OptimizeBroadPhase();
  }

  void applyFluidForces() {
    constexpr float dragCoefficient = 1.0f;
    constexpr float angularDragCoefficient = 1.0f;
    auto &bodyInterface = physics.GetBodyInterface();
    for (const auto &[_, record] : bodiesById) {
      if (record.motion != PhPhysicsBodyMotion::Dynamic ||
          !record.fluidInteraction || record.displacedVolume <= 0.0f)
        continue;

      const float density =
          desc.fluidDensity > 0.0f ? desc.fluidDensity : record.fluidDensity;
      const float viscosity = desc.fluidViscosity > 0.0f
                                  ? desc.fluidViscosity
                                  : record.fluidViscosity;
      if (density <= 0.0f && viscosity <= 0.0f)
        continue;

      if (!bodyInterface.IsActive(record.joltId)) {
        const float buoyancy =
            toJolt(desc.gravity).Length() * density * record.displacedVolume;
        const float weight = toJolt(desc.gravity).Length() *
                             bodyInterface.GetGravityFactor(record.joltId) *
                             record.mass;
        if (buoyancy <= weight * 1.01f)
          continue;
        bodyInterface.ActivateBody(record.joltId);
      }

      JPH::Vec3 velocity;
      JPH::Vec3 angularVelocity;
      bodyInterface.GetLinearAndAngularVelocity(record.joltId, velocity,
                                                angularVelocity);
      const float speed = velocity.Length();
      JPH::Vec3 force =
          -toJolt(desc.gravity) * density * record.displacedVolume;
      if (speed > 1.0e-6f && density > 0.0f) {
        const JPH::Quat rotation = bodyInterface.GetRotation(record.joltId);
        const JPH::Vec3 localDirection =
            rotation.Conjugated() * (velocity / speed);
        const float projectedArea =
            std::abs(localDirection.GetX()) * record.projectedAreas.GetX() +
            std::abs(localDirection.GetY()) * record.projectedAreas.GetY() +
            std::abs(localDirection.GetZ()) * record.projectedAreas.GetZ();
        force -=
            0.5f * density * dragCoefficient * projectedArea * speed * velocity;
      }
      if (speed > 1.0e-6f && viscosity > 0.0f)
        force -= 6.0f * std::numbers::pi_v<float> * viscosity *
                 record.characteristicRadius * velocity;

      JPH::Vec3 torque = JPH::Vec3::sZero();
      const float angularSpeed = angularVelocity.Length();
      if (angularSpeed > 1.0e-6f && density > 0.0f) {
        const float area = std::max({record.projectedAreas.GetX(),
                                     record.projectedAreas.GetY(),
                                     record.projectedAreas.GetZ()});
        const float radius3 = record.characteristicRadius *
                              record.characteristicRadius *
                              record.characteristicRadius;
        torque = -0.5f * density * angularDragCoefficient * area * radius3 *
                 angularSpeed * angularVelocity;
      }
      bodyInterface.AddForceAndTorque(record.joltId, force, torque,
                                      JPH::EActivation::DontActivate);
    }
  }

  // Joints map onto Jolt's constraints one for one, except that Jolt states
  // anchors and axes per body rather than once for the pair. The anchor arrives
  // in the child body's local frame, so it is placed through that body's
  // transform to give both sides the same world point.
  void createConstraints(const PhPhysicsSceneSnapshot &snapshot) {
    auto &bodyLock = physics.GetBodyLockInterface();
    for (const auto &joint : snapshot.joints) {
      auto childIt = bodiesById.find(joint.bodyId);
      auto parentIt = bodiesById.find(joint.connectedBodyId);
      if (childIt == bodiesById.end() || parentIt == bodiesById.end())
        continue;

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

      JPH::Ref<JPH::Constraint> constraint;
      switch (joint.type) {
      case PhPhysicsJointType::Hinge: {
        JPH::HingeConstraintSettings settings;
        settings.mPoint1 = settings.mPoint2 = anchor;
        settings.mHingeAxis1 = settings.mHingeAxis2 = axis;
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
        // is. Jolt's cone constraint would add a swing limit we are not given.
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
        if (joint.type == PhPhysicsJointType::Hinge)
          hingesByJointId[joint.jointId] = {constraint, axis,
                                            childIt->second.joltId};
      }
    }
  }

  // Tendons. A cord between two points is a distance constraint outright; a
  // routed one has no equivalent, so each leg becomes its own constraint and
  // the total length budget is split across them by their rest lengths. That
  // holds the path's overall length but lets each leg act independently, so a
  // cord cannot slide around its waypoints the way a real one does.
  void createTendons(const PhPhysicsSceneSnapshot &snapshot) {
    auto &bodyLock = physics.GetBodyLockInterface();
    for (const auto &tendon : snapshot.tendons) {
      if (!tendon.jointTerms.empty()) {
        createJointCoupling(tendon);
        continue;
      }
      if (tendon.attachments.size() < 2)
        continue;

      // World points, and the rest length of each leg to divide the budget by.
      std::vector<JPH::RVec3> points;
      std::vector<JPH::BodyID> bodies;
      for (const auto &attachment : tendon.attachments) {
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
        points.push_back(lock.GetBody().GetWorldTransform() *
                         toJolt(attachment.localAnchor));
        bodies.push_back(it->second.joltId);
      }
      if (points.size() < 2)
        continue;

      std::vector<float> legs(points.size() - 1);
      float total = 0.0f;
      for (size_t i = 0; i + 1 < points.size(); ++i) {
        legs[i] = static_cast<float>((points[i + 1] - points[i]).Length());
        total += legs[i];
      }
      if (total <= 0.0f)
        continue;

      for (size_t i = 0; i + 1 < points.size(); ++i) {
        const float share = legs[i] / total;
        JPH::BodyLockWrite a(bodyLock, bodies[i]);
        JPH::BodyLockWrite b(bodyLock, bodies[i + 1]);
        if (!a.Succeeded() || !b.Succeeded())
          continue;
        JPH::DistanceConstraintSettings settings;
        settings.mPoint1 = points[i];
        settings.mPoint2 = points[i + 1];
        settings.mMinDistance = tendon.minLength * share;
        settings.mMaxDistance = tendon.maxLength * share;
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

    auto &bodyLock = physics.GetBodyLockInterface();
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

  // Damping and stiffness describe the degree of freedom itself; Jolt carries
  // them as spring settings on the limits plus a motor for driven joints.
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
  JPH::PhysicsSystem physics;
  ContactSink contactSink;
  std::unordered_map<std::string, BodyRecord> bodiesById;
  std::unordered_map<JPH::BodyID, std::string> bodyIdsByJolt;
  std::vector<JPH::Ref<JPH::Constraint>> constraints;
  struct HingeRecord {
    JPH::Ref<JPH::Constraint> constraint;
    JPH::Vec3 axis;
    JPH::BodyID child;
  };
  std::unordered_map<std::string, HingeRecord> hingesByJointId;
  std::unordered_map<std::string, PhCollisionShapeDesc> shapesById;
  std::unordered_map<std::string, PhPhysicsMaterialDesc> materialsById;
  std::unordered_map<std::string, JPH::RefConst<JPH::PhysicsMaterial>>
      joltMaterialsById;
  std::unordered_map<const JPH::PhysicsMaterial *, PhPhysicsMaterialDesc>
      materialDescsByJolt;
  std::unordered_map<std::string, std::vector<PhPhysicsColliderDesc>>
      collidersByBodyId;
  std::mutex contactMutex;
  std::vector<PhPhysicsContactEvent> contactEvents;
  std::vector<PlaneSurface> planeSurfaces;
  std::string topology;
};

PhJoltWorld::PhJoltWorld(const PhPhysicsWorldDesc &desc)
    : _impl(std::make_unique<Impl>(desc)) {}

PhJoltWorld::~PhJoltWorld() = default;

void PhJoltWorld::rebuild(const PhPhysicsSceneSnapshot &snapshot) {
  _impl->rebuildFromSnapshot(snapshot);
}

void PhJoltWorld::syncFromScene(const PhPhysicsSceneSnapshot &snapshot) {
  if (!_impl->topologyMatches(snapshot)) {
    _impl->rebuildFromSnapshot(snapshot);
    return;
  }

  _impl->buildMaps(snapshot);
  _impl->physics.SetGravity(toJolt(snapshot.world.gravity));

  auto &bodyInterface = _impl->physics.GetBodyInterface();
  for (const auto &body : snapshot.bodies) {
    auto recordIt = _impl->bodiesById.find(body.bodyId);
    if (recordIt == _impl->bodiesById.end())
      continue;

    auto &record = recordIt->second;
    record.fluidInteraction = body.fluidInteraction;
    record.fluidDensity = body.fluidDensity;
    record.fluidViscosity = body.fluidViscosity;
    if (body.motion == PhPhysicsBodyMotion::Static) {
      bodyInterface.SetPositionAndRotationWhenChanged(
          record.joltId, toJoltPosition(body.worldTransform.position()),
          toJolt(body.worldTransform.rotation()),
          JPH::EActivation::DontActivate);
    } else if (body.motion == PhPhysicsBodyMotion::Kinematic) {
      bodyInterface.MoveKinematic(
          record.joltId, toJoltPosition(body.worldTransform.position()),
          toJolt(body.worldTransform.rotation()), 1.0f / 60.0f);
      bodyInterface.SetLinearAndAngularVelocity(record.joltId,
                                                toJolt(body.linearVelocity),
                                                toJolt(body.angularVelocity));
    }
    bodyInterface.SetGravityFactor(record.joltId, body.gravityScale);
    JPH::BodyLockWrite lock(_impl->physics.GetBodyLockInterface(),
                            record.joltId);
    if (lock.Succeeded() && lock.GetBody().GetMotionProperties()) {
      auto *motion = lock.GetBody().GetMotionProperties();
      motion->SetLinearDamping(std::max(0.0f, body.linearDamping));
      motion->SetAngularDamping(std::max(0.0f, body.angularDamping));
    }
  }
}

void PhJoltWorld::step(double fixedDt) {
  if (fixedDt <= 0.0)
    return;
  const int steps = phPhysicsSubstepCount(_impl->desc, fixedDt);
  const float timestep = static_cast<float>(fixedDt / steps);
  for (int step = 0; step < steps; ++step) {
    _impl->applyFluidForces();
    _impl->resetContactSupport();
    _impl->physics.Update(timestep, 1, &_impl->tempAllocator,
                          &_impl->jobSystem);
    _impl->allowSleepingNearPlane();
    _impl->removeSmallSeparatingVelocity();
  }
}

void PhJoltWorld::writeBack(PhPhysicsWriteBack &out) {
  auto &bodyInterface = _impl->physics.GetBodyInterface();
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

    PhPhysicsBodyWriteBack body;
    body.bodyId = record.bodyId;
    body.nodeId = record.nodeId;
    body.worldTransform = toPhTransform(position, rotation);
    body.transformIsWorld = true;
    body.hasTransform = true;
    body.linearVelocity = toPh(linearVelocity);
    body.angularVelocity = toPh(angularVelocity);
    body.hasVelocity = true;
    out.bodies.push_back(std::move(body));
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
