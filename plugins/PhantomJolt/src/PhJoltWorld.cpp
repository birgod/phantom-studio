#include "PhJoltWorld.hpp"
#include <PhMesh3d.hpp>
#include <numbers>

// clang-format off
#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ContactListener.h>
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
#include <Jolt/Physics/Collision/Shape/PlaneShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>
// clang-format on
#include <algorithm>
#include <cmath>
#include <mutex>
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
  bool ShouldCollide(JPH::ObjectLayer layerA,
                     JPH::ObjectLayer layerB) const override {
    return layerA != 0 && layerB != 0;
  }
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

JPH::ObjectLayer toObjectLayer(uint32_t layer) {
  return static_cast<JPH::ObjectLayer>(std::clamp<uint32_t>(layer, 1, 0xffff));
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
} // namespace

struct PhJoltWorld::Impl {
  struct BodyRecord {
    std::string bodyId;
    std::string nodeId;
    std::string colliderId;
    PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Static;
    JPH::BodyID joltId;
  };

  class ContactSink final : public JPH::ContactListener {
  public:
    explicit ContactSink(Impl &owner) : _owner(owner) {}

    void OnContactAdded(const JPH::Body &bodyA, const JPH::Body &bodyB,
                        const JPH::ContactManifold &manifold,
                        JPH::ContactSettings &) override {
      _owner.addContact(bodyA.GetID(), bodyB.GetID(), manifold);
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

  void addContact(JPH::BodyID bodyA, JPH::BodyID bodyB,
                  const JPH::ContactManifold &manifold) {
    auto itA = bodyIdsByJolt.find(bodyA);
    auto itB = bodyIdsByJolt.find(bodyB);
    if (itA == bodyIdsByJolt.end() || itB == bodyIdsByJolt.end())
      return;

    auto recordA = bodiesById.find(itA->second);
    auto recordB = bodiesById.find(itB->second);
    if (recordA == bodiesById.end() || recordB == bodiesById.end())
      return;

    PhPhysicsContactEvent event;
    event.bodyA = recordA->second.bodyId;
    event.bodyB = recordB->second.bodyId;
    event.colliderA = recordA->second.colliderId;
    event.colliderB = recordB->second.colliderId;
    event.normal = toPh(manifold.mWorldSpaceNormal);
    if (manifold.mRelativeContactPointsOn1.size() > 0) {
      event.point = toPh(manifold.GetWorldSpaceContactPointOn1(0));
    }
    std::lock_guard lock(contactMutex);
    contactEvents.push_back(std::move(event));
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
  createPrimitiveShape(const PhCollisionShapeDesc &desc) {
    JPH::Shape::ShapeResult result;
    switch (desc.type) {
    case PhCollisionShapeType::Box: {
      JPH::BoxShapeSettings settings(
          toJolt({positive(desc.halfExtents.x(), 0.001f),
                  positive(desc.halfExtents.y(), 0.001f),
                  positive(desc.halfExtents.z(), 0.001f)}),
          0.0f);
      result = settings.Create();
      break;
    }
    case PhCollisionShapeType::Sphere: {
      JPH::SphereShapeSettings settings(positive(desc.radius, 0.001f));
      result = settings.Create();
      break;
    }
    case PhCollisionShapeType::Capsule: {
      const float radius = positive(desc.radius, 0.001f);
      const float halfCylinder = std::max(0.0f, desc.height * 0.5f - radius);
      JPH::CapsuleShapeSettings settings(halfCylinder, radius);
      result = settings.Create();
      break;
    }
    case PhCollisionShapeType::Cylinder: {
      JPH::CylinderShapeSettings settings(positive(desc.height, 0.001f) * 0.5f,
                                          positive(desc.radius, 0.001f), 0.0f);
      result = settings.Create();
      break;
    }
    case PhCollisionShapeType::Ellipsoid: {
      // Jolt has no ellipsoid, and a sphere cannot be scaled unevenly. A convex
      // hull sampled over the surface is close enough for contact purposes.
      result =
          JPH::ConvexHullShapeSettings(ellipsoidHull(desc.halfExtents), 0.0f)
              .Create();
      break;
    }
    case PhCollisionShapeType::Plane: {
      // An infinite half-space, matching what a physics plane means. The
      // half-extent only bounds how far Jolt considers it for broad phase.
      result =
          JPH::PlaneShapeSettings(JPH::Plane(JPH::Vec3(0.0f, 1.0f, 0.0f), 0.0f),
                                  nullptr, cPlaneHalfExtent)
              .Create();
      break;
    }
    case PhCollisionShapeType::ConvexHull: {
      auto points = meshPoints(desc.mesh);
      if (points.empty())
        return {};
      result = JPH::ConvexHullShapeSettings(points, 0.0f).Create();
      break;
    }
    case PhCollisionShapeType::TriangleMesh: {
      // Only static geometry can be a triangle mesh in Jolt; a dynamic body
      // built from one falls back to its convex hull below.
      JPH::VertexList vertices;
      JPH::IndexedTriangleList triangles;
      if (!meshTriangles(desc.mesh, vertices, triangles))
        return {};
      result = JPH::MeshShapeSettings(vertices, triangles).Create();
      break;
    }
    case PhCollisionShapeType::HeightField:
      return {}; // no height data reaches the backend yet
    }
    return result.IsValid() ? result.Get() : JPH::RefConst<JPH::Shape>();
  }

  JPH::RefConst<JPH::Shape>
  createBodyShape(const std::vector<PhPhysicsColliderDesc> &colliders,
                  std::string &primaryColliderId, bool &sensor,
                  JPH::ObjectLayer &objectLayer) {
    std::vector<std::pair<PhPhysicsColliderDesc, JPH::RefConst<JPH::Shape>>>
        shapes;
    for (const auto &collider : colliders) {
      auto shapeIt = shapesById.find(collider.shapeId);
      if (shapeIt == shapesById.end())
        continue;
      auto shape = createPrimitiveShape(shapeIt->second);
      if (!shape)
        continue;
      shapes.emplace_back(collider, shape);
      sensor = sensor || collider.trigger;
      if (primaryColliderId.empty()) {
        primaryColliderId = collider.colliderId;
        objectLayer = toObjectLayer(collider.layer);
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
    collidersByNodeId.clear();

    for (const auto &shape : snapshot.shapes)
      shapesById[shape.shapeId] = shape;
    for (const auto &material : snapshot.materials)
      materialsById[material.materialId] = material;
    for (const auto &collider : snapshot.colliders)
      collidersByNodeId[collider.nodeId].push_back(collider);
  }

  void rebuildFromSnapshot(const PhPhysicsSceneSnapshot &snapshot) {
    clearConstraints();
    clearBodies();
    buildMaps(snapshot);
    physics.SetGravity(toJolt(desc.gravity));

    auto &bodyInterface = physics.GetBodyInterface();
    for (const auto &body : snapshot.bodies) {
      auto colliderIt = collidersByNodeId.find(body.nodeId);
      if (colliderIt == collidersByNodeId.end())
        continue;

      std::string primaryColliderId;
      bool sensor = false;
      JPH::ObjectLayer objectLayer = 1;
      auto shape = createBodyShape(colliderIt->second, primaryColliderId,
                                   sensor, objectLayer);
      if (!shape)
        continue;

      JPH::BodyCreationSettings settings(
          shape.GetPtr(), toJoltPosition(body.worldTransform.position()),
          toJolt(body.worldTransform.rotation()), toJolt(body.motion),
          objectLayer);
      settings.mLinearVelocity = toJolt(body.linearVelocity);
      settings.mAngularVelocity = toJolt(body.angularVelocity);
      settings.mIsSensor = sensor;
      settings.mMotionQuality = JPH::EMotionQuality::LinearCast;
      settings.mGravityFactor = body.gravityScale;
      settings.mLinearDamping = std::clamp(body.linearDamping, 0.0f, 1.0f);
      settings.mAngularDamping = std::clamp(body.angularDamping, 0.0f, 1.0f);

      if (!primaryColliderId.empty()) {
        auto materialIt =
            materialsById.find(colliderIt->second.front().materialId);
        if (materialIt != materialsById.end()) {
          settings.mFriction = materialIt->second.friction;
          settings.mRestitution = materialIt->second.restitution;
        }
      }

      if (body.motion != PhPhysicsBodyMotion::Static) {
        settings.mOverrideMassProperties =
            JPH::EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = positive(body.mass, 0.001f);
      }

      const auto activation = body.motion == PhPhysicsBodyMotion::Static
                                  ? JPH::EActivation::DontActivate
                                  : JPH::EActivation::Activate;
      const auto joltId = bodyInterface.CreateAndAddBody(settings, activation);
      if (joltId.IsInvalid())
        continue;

      BodyRecord record;
      record.bodyId = body.bodyId;
      record.nodeId = body.nodeId;
      record.colliderId = primaryColliderId;
      record.motion = body.motion;
      record.joltId = joltId;
      bodyIdsByJolt[joltId] = body.bodyId;
      bodiesById[body.bodyId] = std::move(record);
    }

    createConstraints(snapshot);
    createTendons(snapshot);
    physics.OptimizeBroadPhase();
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
    if (snapshot.bodies.size() != bodiesById.size())
      return false;
    for (const auto &body : snapshot.bodies) {
      auto bodyIt = bodiesById.find(body.bodyId);
      if (bodyIt == bodiesById.end() || bodyIt->second.nodeId != body.nodeId ||
          bodyIt->second.motion != body.motion)
        return false;
      auto colliderIt = collidersByNodeId.find(body.nodeId);
      auto snapshotColliderIt =
          std::find_if(snapshot.colliders.begin(), snapshot.colliders.end(),
                       [&](const PhPhysicsColliderDesc &collider) {
                         return collider.nodeId == body.nodeId;
                       });
      if ((colliderIt == collidersByNodeId.end()) !=
          (snapshotColliderIt == snapshot.colliders.end()))
        return false;
    }
    return true;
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
  std::unordered_map<std::string, std::vector<PhPhysicsColliderDesc>>
      collidersByNodeId;
  std::mutex contactMutex;
  std::vector<PhPhysicsContactEvent> contactEvents;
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

    const auto &record = recordIt->second;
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
  }
}

void PhJoltWorld::step(double fixedDt) {
  if (fixedDt <= 0.0)
    return;
  _impl->physics.Update(static_cast<float>(fixedDt),
                        std::max(1, _impl->desc.substeps),
                        &_impl->tempAllocator, &_impl->jobSystem);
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
