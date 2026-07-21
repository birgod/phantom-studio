#include "PhBulletWorld.hpp"
#include <PhMesh3d.hpp>

#include <btBulletDynamicsCommon.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <sstream>
#include <unordered_map>
#include <utility>

namespace {
btVector3 toBullet(const PhVector3f &value) {
  return {value.x(), value.y(), value.z()};
}

PhVector3f toPh(const btVector3 &value) {
  return {value.x(), value.y(), value.z()};
}

btQuaternion toBullet(const PhQuaternionf &value) {
  return {value.x(), value.y(), value.z(), value.w()};
}

PhQuaternionf toPh(const btQuaternion &value) {
  return {value.w(), value.x(), value.y(), value.z()};
}

btTransform toBullet(const PhTransformf &value) {
  return btTransform(toBullet(value.rotation()), toBullet(value.position()));
}

PhTransformf toPh(const btTransform &value) {
  PhTransformf transform;
  transform.setPosition(toPh(value.getOrigin()));
  transform.setRotation(toPh(value.getRotation()));
  return transform;
}

btScalar positive(float value, float fallback = 0.001f) {
  return value > 0.0f ? static_cast<btScalar>(value)
                      : static_cast<btScalar>(fallback);
}

btScalar toBulletDamping(float rate) {
  return static_cast<btScalar>(1.0 - std::exp(-std::max(0.0f, rate)));
}

short filterBits(uint32_t value) { return static_cast<short>(value & 0x7fffu); }

btTransform jointFrame(const btVector3 &origin, const btVector3 &axis) {
  btTransform frame;
  frame.setIdentity();
  frame.setOrigin(origin);
  const btVector3 normalized =
      axis.length2() > SIMD_EPSILON ? axis.normalized() : btVector3(1, 0, 0);
  frame.setRotation(shortestArcQuat(btVector3(1, 0, 0), normalized));
  return frame;
}

std::string topologyOf(const PhPhysicsSceneSnapshot &snapshot) {
  std::ostringstream stream;
  for (const auto &shape : snapshot.shapes) {
    stream << 's' << shape.shapeId << ':' << static_cast<int>(shape.type) << ':'
           << shape.halfExtents.x() << ':' << shape.halfExtents.y() << ':'
           << shape.halfExtents.z() << ':' << shape.radius << ':'
           << shape.height << ':' << shape.mesh.get() << ';';
  }
  for (const auto &collider : snapshot.colliders) {
    stream << 'c' << collider.colliderId << ':' << collider.bodyId << ':'
           << collider.shapeId << ':' << collider.materialId << ':'
           << collider.trigger << ':' << collider.layer << ':' << collider.mask
           << ':' << collider.contactMargin << ':'
           << collider.localTransform.position().transpose() << ':'
           << collider.localTransform.rotation().w() << ':'
           << collider.localTransform.rotation().x() << ':'
           << collider.localTransform.rotation().y() << ':'
           << collider.localTransform.rotation().z() << ';';
  }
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
  for (const auto &joint : snapshot.joints)
    stream << 'j' << joint.jointId << ':' << joint.bodyId << ':'
           << joint.connectedBodyId << ':' << static_cast<int>(joint.type)
           << ':' << joint.anchor.transpose() << ':' << joint.axis.transpose()
           << ':' << joint.lowerLimit << ':' << joint.upperLimit << ';';
  for (const auto &tendon : snapshot.tendons) {
    stream << 't' << tendon.tendonId << ':' << tendon.minLength << ':'
           << tendon.maxLength;
    for (const auto &attachment : tendon.attachments)
      stream << ':' << attachment.bodyId << ':'
             << attachment.localAnchor.transpose();
    for (const auto &term : tendon.jointTerms)
      stream << ":j:" << term.jointId << ':' << term.coefficient;
    stream << ';';
  }
  for (const auto &material : snapshot.materials)
    stream << 'm' << material.materialId << ':' << material.friction << ':'
           << material.rollingFriction << ':' << material.torsionalFriction
           << ':' << material.restitution << ';';
  return stream.str();
}
} // namespace

struct PhBulletWorld::Impl {
  struct BodyRecord {
    std::string bodyId;
    std::string nodeId;
    std::string colliderId;
    PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Static;
    PhPhysicsBodyDesc fluidDesc;
    PhVector3f fluidSemiaxes{0.0f, 0.0f, 0.0f};
    btScalar displacedVolume = 0;
    btTransform bodyToPhysics = btTransform::getIdentity();
    std::unique_ptr<btDefaultMotionState> motionState;
    std::unique_ptr<btRigidBody> body;
  };

  struct TendonLeg {
    BodyRecord *a = nullptr;
    BodyRecord *b = nullptr;
    btVector3 localAnchorA{0, 0, 0};
    btVector3 localAnchorB{0, 0, 0};
    btScalar minLength = 0;
    btScalar maxLength = 0;
  };

  explicit Impl(const PhPhysicsWorldDesc &worldDesc)
      : desc(worldDesc),
        collisionConfiguration(
            std::make_unique<btDefaultCollisionConfiguration>()),
        dispatcher(std::make_unique<btCollisionDispatcher>(
            collisionConfiguration.get())),
        broadphase(std::make_unique<btDbvtBroadphase>()),
        solver(std::make_unique<btSequentialImpulseConstraintSolver>()),
        world(std::make_unique<btDiscreteDynamicsWorld>(
            dispatcher.get(), broadphase.get(), solver.get(),
            collisionConfiguration.get())) {
    world->setGravity(toBullet(desc.gravity));
    auto &solverInfo = world->getSolverInfo();
    solverInfo.m_numIterations = 20;
    solverInfo.m_splitImpulse = true;
    solverInfo.m_splitImpulsePenetrationThreshold = btScalar(0);
  }

  ~Impl() { clear(); }

  void clear() {
    for (auto &constraint : constraints)
      world->removeConstraint(constraint.get());
    constraints.clear();
    for (auto &[_, record] : bodiesById)
      world->removeRigidBody(record.body.get());
    bodiesByObject.clear();
    bodiesById.clear();
    tendonLegs.clear();
    shapes.clear();
    triangleMeshes.clear();
    contactEvents.clear();
  }

  template <class Shape, class... Args> Shape *makeShape(Args &&...args) {
    auto shape = std::make_unique<Shape>(std::forward<Args>(args)...);
    auto *result = shape.get();
    shapes.push_back(std::move(shape));
    return result;
  }

  btCollisionShape *createConvexHull(const PhCollisionShapeDesc &desc) {
    if (!desc.mesh || !desc.mesh->isValid())
      return nullptr;
    auto *hull = makeShape<btConvexHullShape>();
    const auto *vertices = reinterpret_cast<const PhMesh3d::Vertex *>(
        desc.mesh->getVertexData().data());
    for (uint32_t i = 0; i < desc.mesh->getVertexCount(); ++i)
      hull->addPoint(toBullet(vertices[i].position), false);
    hull->recalcLocalAabb();
    hull->optimizeConvexHull();
    return hull;
  }

  btCollisionShape *createEllipsoid(const PhVector3f &halfExtents) {
    constexpr int rings = 8;
    constexpr int segments = 16;
    auto *hull = makeShape<btConvexHullShape>();
    const btScalar rx = positive(halfExtents.x());
    const btScalar ry = positive(halfExtents.y());
    const btScalar rz = positive(halfExtents.z());
    hull->addPoint(btVector3(0, ry, 0), false);
    hull->addPoint(btVector3(0, -ry, 0), false);
    for (int ring = 1; ring < rings; ++ring) {
      const float phi = std::numbers::pi_v<float> * ring / rings;
      const float y = std::cos(phi);
      const float radius = std::sin(phi);
      for (int segment = 0; segment < segments; ++segment) {
        const float theta =
            2.0f * std::numbers::pi_v<float> * segment / segments;
        hull->addPoint(btVector3(rx * radius * std::cos(theta), ry * y,
                                 rz * radius * std::sin(theta)),
                       false);
      }
    }
    hull->recalcLocalAabb();
    hull->optimizeConvexHull();
    return hull;
  }

  btCollisionShape *createTriangleMesh(const PhCollisionShapeDesc &desc) {
    if (!desc.mesh || !desc.mesh->isValid() || desc.mesh->getIndexCount() < 3)
      return nullptr;
    auto mesh = std::make_unique<btTriangleMesh>(true, false);
    const auto *vertices = reinterpret_cast<const PhMesh3d::Vertex *>(
        desc.mesh->getVertexData().data());
    const auto *indices =
        reinterpret_cast<const uint32_t *>(desc.mesh->getIndexData().data());
    int triangleCount = 0;
    for (uint32_t i = 0; i + 2 < desc.mesh->getIndexCount(); i += 3) {
      if (indices[i] >= desc.mesh->getVertexCount() ||
          indices[i + 1] >= desc.mesh->getVertexCount() ||
          indices[i + 2] >= desc.mesh->getVertexCount())
        continue;
      mesh->addTriangle(toBullet(vertices[indices[i]].position),
                        toBullet(vertices[indices[i + 1]].position),
                        toBullet(vertices[indices[i + 2]].position), true);
      ++triangleCount;
    }
    if (triangleCount == 0)
      return nullptr;
    auto *meshData = mesh.get();
    triangleMeshes.push_back(std::move(mesh));
    return makeShape<btBvhTriangleMeshShape>(meshData, true, true);
  }

  btCollisionShape *createShape(const PhCollisionShapeDesc &desc,
                                PhPhysicsBodyMotion motion) {
    switch (desc.type) {
    case PhCollisionShapeType::Box:
      return makeShape<btBoxShape>(btVector3(positive(desc.halfExtents.x()),
                                             positive(desc.halfExtents.y()),
                                             positive(desc.halfExtents.z())));
    case PhCollisionShapeType::Sphere:
      return makeShape<btSphereShape>(positive(desc.radius));
    case PhCollisionShapeType::Capsule: {
      const btScalar radius = positive(desc.radius);
      const btScalar cylinderHeight =
          std::max(btScalar(0), positive(desc.height) - btScalar(2) * radius);
      return makeShape<btCapsuleShape>(radius, cylinderHeight);
    }
    case PhCollisionShapeType::Cylinder:
      return makeShape<btCylinderShape>(btVector3(
          positive(desc.radius), positive(desc.height) * btScalar(0.5),
          positive(desc.radius)));
    case PhCollisionShapeType::Ellipsoid:
      return createEllipsoid(desc.halfExtents);
    case PhCollisionShapeType::Plane:
      return makeShape<btStaticPlaneShape>(btVector3(0, 1, 0), btScalar(0));
    case PhCollisionShapeType::ConvexHull:
      return createConvexHull(desc);
    case PhCollisionShapeType::TriangleMesh:
      return motion == PhPhysicsBodyMotion::Static ? createTriangleMesh(desc)
                                                   : createConvexHull(desc);
    case PhCollisionShapeType::HeightField:
      return nullptr;
    }
    return nullptr;
  }

  btCollisionShape *
  createBodyShape(const std::vector<PhPhysicsColliderDesc> &bodyColliders,
                  PhPhysicsBodyMotion motion, std::string &primaryColliderId,
                  bool &trigger, short &group, short &mask) {
    std::vector<std::pair<const PhPhysicsColliderDesc *, btCollisionShape *>>
        parts;
    for (const auto &collider : bodyColliders) {
      auto shapeIt = shapesById.find(collider.shapeId);
      if (shapeIt == shapesById.end())
        continue;
      auto *shape = createShape(shapeIt->second, motion);
      if (!shape)
        continue;
      if (collider.contactMargin > 0.0f)
        shape->setMargin(collider.contactMargin);
      else if (shape->isConvex() &&
               shapeIt->second.type != PhCollisionShapeType::Sphere &&
               shapeIt->second.type != PhCollisionShapeType::Capsule) {
        btVector3 minimum, maximum;
        shape->getAabb(btTransform::getIdentity(), minimum, maximum);
        const btVector3 halfExtents = (maximum - minimum) * btScalar(0.5);
        const btScalar safeMargin = std::max(
            btScalar(1e-6),
            std::min({halfExtents.x(), halfExtents.y(), halfExtents.z()}) *
                btScalar(0.1));
        if (shape->getMargin() > safeMargin)
          shape->setMargin(safeMargin);
      }
      parts.emplace_back(&collider, shape);
      trigger = trigger || collider.trigger;
      group = static_cast<short>(group | filterBits(collider.layer));
      mask = static_cast<short>(mask | filterBits(collider.mask));
      if (primaryColliderId.empty()) {
        primaryColliderId = collider.colliderId;
      }
    }
    if (parts.empty())
      return nullptr;
    if (parts.size() == 1 &&
        parts.front().first->localTransform.position().squaredNorm() < 1e-8f &&
        parts.front().first->localTransform.rotation().isApprox(
            PhQuaternionf::Identity()))
      return parts.front().second;

    auto *compound = makeShape<btCompoundShape>();
    for (const auto &[collider, shape] : parts)
      compound->addChildShape(toBullet(collider->localTransform), shape);
    compound->recalculateLocalAabb();
    return compound;
  }

  void buildMaps(const PhPhysicsSceneSnapshot &snapshot) {
    desc = snapshot.world;
    shapesById.clear();
    materialsById.clear();
    collidersByBodyId.clear();
    for (const auto &shape : snapshot.shapes)
      shapesById[shape.shapeId] = shape;
    for (const auto &material : snapshot.materials)
      materialsById[material.materialId] = material;
    for (const auto &collider : snapshot.colliders)
      collidersByBodyId[collider.bodyId].push_back(collider);
  }

  void rebuildFromSnapshot(const PhPhysicsSceneSnapshot &snapshot) {
    clear();
    buildMaps(snapshot);
    topology = topologyOf(snapshot);
    world->setGravity(toBullet(desc.gravity));

    for (const auto &bodyDesc : snapshot.bodies) {
      auto collidersIt = collidersByBodyId.find(bodyDesc.bodyId);
      if (collidersIt == collidersByBodyId.end())
        continue;

      std::string colliderId;
      bool trigger = false;
      short group = 0;
      short mask = 0;
      auto *shape = createBodyShape(collidersIt->second, bodyDesc.motion,
                                    colliderId, trigger, group, mask);
      if (!shape)
        continue;

      const bool dynamic = bodyDesc.motion == PhPhysicsBodyMotion::Dynamic;
      const btScalar mass = dynamic ? positive(bodyDesc.mass) : btScalar(0);
      const bool hasExplicitInertia = dynamic &&
                                      bodyDesc.inertiaDiagonal.x() > 0.0f &&
                                      bodyDesc.inertiaDiagonal.y() > 0.0f &&
                                      bodyDesc.inertiaDiagonal.z() > 0.0f;
      btTransform bodyToPhysics = btTransform::getIdentity();
      if (hasExplicitInertia) {
        bodyToPhysics = btTransform(toBullet(bodyDesc.inertiaRotation),
                                    toBullet(bodyDesc.centerOfMass));
        auto *centeredShape = makeShape<btCompoundShape>();
        centeredShape->addChildShape(bodyToPhysics.inverse(), shape);
        shape = centeredShape;
      }
      btVector3 inertia(0, 0, 0);
      if (dynamic) {
        if (hasExplicitInertia)
          inertia = toBullet(bodyDesc.inertiaDiagonal);
        else
          shape->calculateLocalInertia(mass, inertia);
      }

      BodyRecord record;
      record.bodyId = bodyDesc.bodyId;
      record.nodeId = bodyDesc.nodeId;
      record.colliderId = colliderId;
      record.motion = bodyDesc.motion;
      record.fluidDesc = bodyDesc;
      record.bodyToPhysics = bodyToPhysics;
      record.motionState = std::make_unique<btDefaultMotionState>(
          toBullet(bodyDesc.worldTransform) * bodyToPhysics);
      btRigidBody::btRigidBodyConstructionInfo info(
          mass, record.motionState.get(), shape, inertia);
      info.m_linearDamping = toBulletDamping(bodyDesc.linearDamping);
      info.m_angularDamping = toBulletDamping(bodyDesc.angularDamping);
      if (!collidersIt->second.empty()) {
        auto materialIt =
            materialsById.find(collidersIt->second.front().materialId);
        if (materialIt != materialsById.end()) {
          info.m_friction = materialIt->second.friction;
          info.m_restitution = materialIt->second.restitution;
          info.m_rollingFriction = materialIt->second.rollingFriction;
          info.m_spinningFriction = materialIt->second.torsionalFriction;
        }
      }
      record.body = std::make_unique<btRigidBody>(info);
      btVector3 linearVelocity = toBullet(bodyDesc.linearVelocity);
      btVector3 angularVelocity = toBullet(bodyDesc.angularVelocity);
      if (phPhysicsHasLock(bodyDesc.lockFlags, PhPhysicsLockFlag::PositionX))
        linearVelocity.setX(0);
      if (phPhysicsHasLock(bodyDesc.lockFlags, PhPhysicsLockFlag::PositionY))
        linearVelocity.setY(0);
      if (phPhysicsHasLock(bodyDesc.lockFlags, PhPhysicsLockFlag::PositionZ))
        linearVelocity.setZ(0);
      if (phPhysicsHasLock(bodyDesc.lockFlags, PhPhysicsLockFlag::RotationX))
        angularVelocity.setX(0);
      if (phPhysicsHasLock(bodyDesc.lockFlags, PhPhysicsLockFlag::RotationY))
        angularVelocity.setY(0);
      if (phPhysicsHasLock(bodyDesc.lockFlags, PhPhysicsLockFlag::RotationZ))
        angularVelocity.setZ(0);
      record.body->setLinearVelocity(linearVelocity);
      record.body->setAngularVelocity(angularVelocity);
      record.body->setLinearFactor(
          {phPhysicsHasLock(bodyDesc.lockFlags, PhPhysicsLockFlag::PositionX)
               ? btScalar(0)
               : btScalar(1),
           phPhysicsHasLock(bodyDesc.lockFlags, PhPhysicsLockFlag::PositionY)
               ? btScalar(0)
               : btScalar(1),
           phPhysicsHasLock(bodyDesc.lockFlags, PhPhysicsLockFlag::PositionZ)
               ? btScalar(0)
               : btScalar(1)});
      record.body->setAngularFactor(
          {phPhysicsHasLock(bodyDesc.lockFlags, PhPhysicsLockFlag::RotationX)
               ? btScalar(0)
               : btScalar(1),
           phPhysicsHasLock(bodyDesc.lockFlags, PhPhysicsLockFlag::RotationY)
               ? btScalar(0)
               : btScalar(1),
           phPhysicsHasLock(bodyDesc.lockFlags, PhPhysicsLockFlag::RotationZ)
               ? btScalar(0)
               : btScalar(1)});
      if (bodyDesc.motion == PhPhysicsBodyMotion::Kinematic) {
        record.body->setCollisionFlags(record.body->getCollisionFlags() |
                                       btCollisionObject::CF_KINEMATIC_OBJECT);
        record.body->setActivationState(DISABLE_DEACTIVATION);
      }
      if (trigger)
        record.body->setCollisionFlags(
            record.body->getCollisionFlags() |
            btCollisionObject::CF_NO_CONTACT_RESPONSE);
      if (dynamic) {
        record.body->setSleepingThresholds(btScalar(0.03), btScalar(0.15));
        if (!bodyDesc.sleepEnabled)
          record.body->setActivationState(DISABLE_DEACTIVATION);
        btVector3 minimum, maximum;
        shape->getAabb(btTransform::getIdentity(), minimum, maximum);
        const btVector3 dimensions = maximum - minimum;
        const btVector3 halfExtents = dimensions * btScalar(0.5);
        const btScalar smallestHalfExtent =
            std::min({halfExtents.x(), halfExtents.y(), halfExtents.z()});
        record.fluidSemiaxes = toPh(halfExtents);
        record.displacedVolume = btScalar(4.0 / 3.0) * SIMD_PI *
                                 halfExtents.x() * halfExtents.y() *
                                 halfExtents.z();
        if (bodyDesc.continuousCollision && shape->isConvex() &&
            smallestHalfExtent > btScalar(0)) {
          record.body->setCcdMotionThreshold(smallestHalfExtent);
          record.body->setCcdSweptSphereRadius(smallestHalfExtent *
                                               btScalar(0.8));
        }
      }

      auto *object = record.body.get();
      world->addRigidBody(object, group, mask);
      if (dynamic)
        object->setGravity(toBullet(desc.gravity * bodyDesc.gravityScale));
      bodiesByObject[object] = bodyDesc.bodyId;
      bodiesById[bodyDesc.bodyId] = std::move(record);
    }
    createConstraints(snapshot);
    createTendons(snapshot);
  }

  void applyFluidForces() {
    for (auto &[_, record] : bodiesById) {
      if (record.motion != PhPhysicsBodyMotion::Dynamic ||
          record.fluidDesc.fluidModel == PhPhysicsFluidModel::Disabled ||
          record.displacedVolume <= btScalar(0))
        continue;

      const btScalar density = desc.fluidDensity > 0.0f
                                   ? btScalar(desc.fluidDensity)
                                   : btScalar(record.fluidDesc.fluidDensity);
      if (density <= btScalar(0) && desc.fluidViscosity <= 0.0f &&
          record.fluidDesc.fluidViscosity <= 0.0f)
        continue;

      auto &body = *record.body;
      if (!body.isActive()) {
        const btScalar mass = body.getInvMass() > btScalar(0)
                                  ? btScalar(1) / body.getInvMass()
                                  : btScalar(0);
        const btScalar buoyancy =
            toBullet(desc.gravity).length() * density * record.displacedVolume;
        const btScalar weight = body.getGravity().length() * mass;
        if (buoyancy <= weight * btScalar(1.01))
          continue;
        body.activate(true);
      }
      const PhTransformf bodyTransform =
          toPh(body.getWorldTransform() * record.bodyToPhysics.inverse());
      const auto fluid = phPhysicsFluidForces(
          record.fluidDesc, desc, record.fluidSemiaxes,
          bodyTransform.rotation(), toPh(body.getLinearVelocity()),
          toPh(body.getAngularVelocity()));
      body.applyCentralForce(toBullet(fluid.force));
      body.applyTorque(toBullet(fluid.torque));
    }
  }

  static btVector3 tendonWorldPoint(const BodyRecord &record,
                                    const btVector3 &localAnchor) {
    const btTransform bodyWorld =
        record.body->getWorldTransform() * record.bodyToPhysics.inverse();
    return bodyWorld * localAnchor;
  }

  void createTendons(const PhPhysicsSceneSnapshot &snapshot) {
    for (const auto &tendon : snapshot.tendons) {
      if (!tendon.jointTerms.empty() || tendon.attachments.size() < 2)
        continue;
      if (tendon.minLength == tendon.maxLength)
        continue;

      struct Endpoint {
        BodyRecord *body;
        btVector3 localAnchor;
        btVector3 worldPoint;
      };
      std::vector<Endpoint> endpoints;
      endpoints.reserve(tendon.attachments.size());
      for (const auto &attachment : tendon.attachments) {
        auto body = bodiesById.find(attachment.bodyId);
        if (body == bodiesById.end()) {
          endpoints.clear();
          break;
        }
        auto *record = &body->second;
        const btVector3 localAnchor = toBullet(attachment.localAnchor);
        endpoints.push_back(
            {record, localAnchor, tendonWorldPoint(*record, localAnchor)});
      }
      if (endpoints.size() < 2)
        continue;

      std::vector<btScalar> lengths(endpoints.size() - 1);
      btScalar totalLength = 0;
      for (size_t i = 0; i + 1 < endpoints.size(); ++i) {
        lengths[i] =
            (endpoints[i + 1].worldPoint - endpoints[i].worldPoint).length();
        totalLength += lengths[i];
      }
      if (totalLength <= SIMD_EPSILON)
        continue;

      for (size_t i = 0; i + 1 < endpoints.size(); ++i) {
        const btScalar share = lengths[i] / totalLength;
        tendonLegs.push_back(
            {endpoints[i].body, endpoints[i + 1].body, endpoints[i].localAnchor,
             endpoints[i + 1].localAnchor, btScalar(tendon.minLength) * share,
             btScalar(tendon.maxLength) * share});
      }
    }
  }

  void solveTendons(btScalar timestep) {
    constexpr btScalar correctionFraction = btScalar(0.2);
    constexpr btScalar maximumAngularAcceleration = btScalar(50.0);
    auto applyTendonImpulse = [&](btRigidBody &body,
                                  const btVector3 &worldPoint,
                                  const btVector3 &impulse) {
      body.applyCentralImpulse(impulse);
      if (body.getInvMass() <= btScalar(0))
        return;

      // Preserve the turning moment of an off-center attachment, but cap its
      // per-step angular response. Balloon knots are far from the center of a
      // very light body, so an uncapped point impulse can feed large angular
      // errors back into the rope constraint and make the system explode.
      const btVector3 relativePoint =
          worldPoint - body.getCenterOfMassPosition();
      btVector3 torqueImpulse =
          relativePoint.cross(impulse * body.getLinearFactor());
      const btVector3 angularDelta = body.getInvInertiaTensorWorld() *
                                     torqueImpulse * body.getAngularFactor();
      const btScalar maximumDelta = maximumAngularAcceleration * timestep;
      const btScalar deltaLength = angularDelta.length();
      if (deltaLength > maximumDelta)
        torqueImpulse *= maximumDelta / deltaLength;
      body.applyTorqueImpulse(torqueImpulse);
    };

    for (const auto &leg : tendonLegs) {
      if (!leg.a || !leg.b || leg.a == leg.b)
        continue;
      auto &a = *leg.a->body;
      auto &b = *leg.b->body;
      const btVector3 pointA = tendonWorldPoint(*leg.a, leg.localAnchorA);
      const btVector3 pointB = tendonWorldPoint(*leg.b, leg.localAnchorB);
      const btVector3 delta = pointB - pointA;
      const btScalar length = delta.length();
      if (length <= SIMD_EPSILON)
        continue;
      const btVector3 direction = delta / length;
      const btScalar relativeSpeed =
          (b.getLinearVelocity() - a.getLinearVelocity()).dot(direction);
      const btScalar denominator = a.getInvMass() + b.getInvMass();
      if (denominator <= SIMD_EPSILON)
        continue;

      btScalar impulse = 0;
      if (length > leg.maxLength) {
        const btScalar targetSpeed =
            -correctionFraction * (length - leg.maxLength) / timestep;
        if (relativeSpeed > targetSpeed)
          impulse = (relativeSpeed - targetSpeed) / denominator;
      } else {
        const btScalar maximumSeparatingSpeed =
            (leg.maxLength - length) / timestep;
        if (relativeSpeed > maximumSeparatingSpeed)
          impulse = (relativeSpeed - maximumSeparatingSpeed) / denominator;
      }
      if (impulse > 0) {
        applyTendonImpulse(a, pointA, impulse * direction);
        applyTendonImpulse(b, pointB, -impulse * direction);
      }

      if (length < leg.minLength) {
        const btScalar targetSpeed =
            correctionFraction * (leg.minLength - length) / timestep;
        const btScalar updatedRelativeSpeed =
            (b.getLinearVelocity() - a.getLinearVelocity()).dot(direction);
        if (updatedRelativeSpeed < targetSpeed) {
          const btScalar compressionImpulse =
              (targetSpeed - updatedRelativeSpeed) / denominator;
          applyTendonImpulse(a, pointA, -compressionImpulse * direction);
          applyTendonImpulse(b, pointB, compressionImpulse * direction);
        }
      }
      if (impulse > 0 || length < leg.minLength) {
        a.activate(true);
        b.activate(true);
      }
    }
  }

  void createConstraints(const PhPhysicsSceneSnapshot &snapshot) {
    for (const auto &joint : snapshot.joints) {
      auto childIt = bodiesById.find(joint.bodyId);
      auto parentIt = bodiesById.find(joint.connectedBodyId);
      if (childIt == bodiesById.end() || parentIt == bodiesById.end())
        continue;
      auto &child = *childIt->second.body;
      auto &parent = *parentIt->second.body;
      const btTransform childPhysicsWorld = child.getWorldTransform();
      const btTransform parentPhysicsWorld = parent.getWorldTransform();
      const btTransform childBodyWorld =
          childPhysicsWorld * childIt->second.bodyToPhysics.inverse();
      const btVector3 worldAnchor = childBodyWorld * toBullet(joint.anchor);
      const btVector3 childAnchor = childPhysicsWorld.inverse() * worldAnchor;
      const btVector3 parentAnchor = parentPhysicsWorld.inverse() * worldAnchor;
      const btVector3 bodyAxis = toBullet(joint.axis).length2() > SIMD_EPSILON
                                     ? toBullet(joint.axis).normalized()
                                     : btVector3(0, 1, 0);
      const btVector3 worldAxis = childBodyWorld.getBasis() * bodyAxis;
      const btVector3 childAxis =
          childPhysicsWorld.getBasis().inverse() * worldAxis;
      const btVector3 parentAxis =
          parentPhysicsWorld.getBasis().inverse() * worldAxis;
      const bool limited = joint.lowerLimit != joint.upperLimit;

      std::unique_ptr<btTypedConstraint> constraint;
      switch (joint.type) {
      case PhPhysicsJointType::Hinge: {
        auto hinge = std::make_unique<btHingeConstraint>(
            parent, child, parentAnchor, childAnchor, parentAxis, childAxis,
            true);
        if (limited)
          hinge->setLimit(joint.lowerLimit, joint.upperLimit);
        if (joint.motorEnabled && joint.motorStrength > 0.0f)
          hinge->enableAngularMotor(true, joint.motorTarget,
                                    joint.motorStrength);
        constraint = std::move(hinge);
        break;
      }
      case PhPhysicsJointType::Slider: {
        const btTransform bodyFrame =
            jointFrame(toBullet(joint.anchor), bodyAxis);
        const btTransform worldFrame = childBodyWorld * bodyFrame;
        const btTransform childFrame = childPhysicsWorld.inverse() * worldFrame;
        const btTransform parentFrame =
            parentPhysicsWorld.inverse() * worldFrame;
        auto slider = std::make_unique<btSliderConstraint>(
            parent, child, parentFrame, childFrame, true);
        if (limited) {
          slider->setLowerLinLimit(joint.lowerLimit);
          slider->setUpperLinLimit(joint.upperLimit);
        }
        if (joint.motorEnabled && joint.motorStrength > 0.0f) {
          slider->setPoweredLinMotor(true);
          slider->setTargetLinMotorVelocity(joint.motorTarget);
          slider->setMaxLinMotorForce(joint.motorStrength);
        }
        constraint = std::move(slider);
        break;
      }
      case PhPhysicsJointType::Ball:
        constraint = std::make_unique<btPoint2PointConstraint>(
            parent, child, parentAnchor, childAnchor);
        break;
      case PhPhysicsJointType::Fixed:
      case PhPhysicsJointType::Generic6Dof: {
        btTransform bodyFrame;
        bodyFrame.setIdentity();
        bodyFrame.setOrigin(toBullet(joint.anchor));
        const btTransform worldFrame = childBodyWorld * bodyFrame;
        const btTransform childFrame = childPhysicsWorld.inverse() * worldFrame;
        const btTransform parentFrame =
            parentPhysicsWorld.inverse() * worldFrame;
        constraint = std::make_unique<btFixedConstraint>(
            parent, child, parentFrame, childFrame);
        break;
      }
      }
      if (constraint) {
        world->addConstraint(constraint.get(), true);
        constraints.push_back(std::move(constraint));
      }
    }
  }

  void collectContacts() {
    const int manifoldCount = dispatcher->getNumManifolds();
    for (int i = 0; i < manifoldCount; ++i) {
      auto *manifold = dispatcher->getManifoldByIndexInternal(i);
      auto aIt = bodiesByObject.find(manifold->getBody0());
      auto bIt = bodiesByObject.find(manifold->getBody1());
      if (aIt == bodiesByObject.end() || bIt == bodiesByObject.end())
        continue;
      const auto recordA = bodiesById.find(aIt->second);
      const auto recordB = bodiesById.find(bIt->second);
      if (recordA == bodiesById.end() || recordB == bodiesById.end())
        continue;
      for (int pointIndex = 0; pointIndex < manifold->getNumContacts();
           ++pointIndex) {
        const auto &point = manifold->getContactPoint(pointIndex);
        if (point.getDistance() > 0.0f)
          continue;
        PhPhysicsContactEvent event;
        event.bodyA = recordA->second.bodyId;
        event.bodyB = recordB->second.bodyId;
        event.colliderA = recordA->second.colliderId;
        event.colliderB = recordB->second.colliderId;
        event.point = toPh(point.getPositionWorldOnB());
        event.normal = toPh(point.m_normalWorldOnB);
        event.impulse = point.getAppliedImpulse();
        contactEvents.push_back(std::move(event));
        break;
      }
    }
  }

  PhPhysicsWorldDesc desc;
  std::unique_ptr<btDefaultCollisionConfiguration> collisionConfiguration;
  std::unique_ptr<btCollisionDispatcher> dispatcher;
  std::unique_ptr<btBroadphaseInterface> broadphase;
  std::unique_ptr<btSequentialImpulseConstraintSolver> solver;
  std::unique_ptr<btDiscreteDynamicsWorld> world;
  std::unordered_map<std::string, BodyRecord> bodiesById;
  std::unordered_map<const btCollisionObject *, std::string> bodiesByObject;
  std::vector<std::unique_ptr<btTypedConstraint>> constraints;
  std::vector<TendonLeg> tendonLegs;
  std::vector<std::unique_ptr<btCollisionShape>> shapes;
  std::vector<std::unique_ptr<btTriangleMesh>> triangleMeshes;
  std::unordered_map<std::string, PhCollisionShapeDesc> shapesById;
  std::unordered_map<std::string, PhPhysicsMaterialDesc> materialsById;
  std::unordered_map<std::string, std::vector<PhPhysicsColliderDesc>>
      collidersByBodyId;
  std::vector<PhPhysicsContactEvent> contactEvents;
  std::string topology;
};

PhBulletWorld::PhBulletWorld(const PhPhysicsWorldDesc &desc)
    : _impl(std::make_unique<Impl>(desc)) {}

PhBulletWorld::~PhBulletWorld() = default;

void PhBulletWorld::rebuild(const PhPhysicsSceneSnapshot &snapshot) {
  _impl->rebuildFromSnapshot(snapshot);
}

void PhBulletWorld::syncFromScene(const PhPhysicsSceneSnapshot &snapshot) {
  if (_impl->topology != topologyOf(snapshot)) {
    _impl->rebuildFromSnapshot(snapshot);
    return;
  }
  _impl->desc = snapshot.world;
  _impl->world->setGravity(toBullet(snapshot.world.gravity));
  for (const auto &bodyDesc : snapshot.bodies) {
    auto recordIt = _impl->bodiesById.find(bodyDesc.bodyId);
    if (recordIt == _impl->bodiesById.end())
      continue;
    auto &body = *recordIt->second.body;
    recordIt->second.fluidDesc = bodyDesc;
    if (bodyDesc.motion != PhPhysicsBodyMotion::Dynamic) {
      const btTransform transform =
          toBullet(bodyDesc.worldTransform) * recordIt->second.bodyToPhysics;
      body.setWorldTransform(transform);
      if (body.getMotionState())
        body.getMotionState()->setWorldTransform(transform);
      body.setLinearVelocity(toBullet(bodyDesc.linearVelocity));
      body.setAngularVelocity(toBullet(bodyDesc.angularVelocity));
      body.activate(true);
    } else {
      body.setGravity(toBullet(snapshot.world.gravity * bodyDesc.gravityScale));
      body.setDamping(toBulletDamping(bodyDesc.linearDamping),
                      toBulletDamping(bodyDesc.angularDamping));
    }
  }
}

void PhBulletWorld::step(double fixedDt) {
  if (fixedDt <= 0.0)
    return;
  const int steps = phPhysicsSubstepCount(_impl->desc, fixedDt);
  const btScalar timestep = static_cast<btScalar>(fixedDt / steps);
  for (int step = 0; step < steps; ++step) {
    _impl->applyFluidForces();
    _impl->solveTendons(timestep);
    _impl->world->stepSimulation(timestep, 0, timestep);
  }
  _impl->collectContacts();
}

void PhBulletWorld::writeBack(PhPhysicsWriteBack &out) {
  for (const auto &[_, record] : _impl->bodiesById) {
    if (record.motion == PhPhysicsBodyMotion::Static)
      continue;
    PhPhysicsBodyWriteBack body;
    body.bodyId = record.bodyId;
    body.nodeId = record.nodeId;
    body.worldTransform =
        toPh(record.body->getWorldTransform() * record.bodyToPhysics.inverse());
    body.transformIsWorld = true;
    body.hasTransform = true;
    body.linearVelocity = toPh(record.body->getLinearVelocity());
    body.angularVelocity = toPh(record.body->getAngularVelocity());
    body.hasVelocity = true;
    out.bodies.push_back(std::move(body));
  }
}

PhPhysicsRaycastResult
PhBulletWorld::raycast(const PhPhysicsRaycastQuery &query) {
  PhPhysicsRaycastResult result;
  if (query.distance <= 0.0f || query.direction.squaredNorm() <= 0.0f)
    return result;
  const PhVector3f direction = query.direction.normalized();
  const btVector3 from = toBullet(query.origin);
  const btVector3 to = toBullet(query.origin + direction * query.distance);
  btCollisionWorld::ClosestRayResultCallback callback(from, to);
  callback.m_collisionFilterMask = filterBits(query.mask);
  _impl->world->rayTest(from, to, callback);
  if (!callback.hasHit())
    return result;
  auto bodyName = _impl->bodiesByObject.find(callback.m_collisionObject);
  if (bodyName == _impl->bodiesByObject.end())
    return result;
  auto record = _impl->bodiesById.find(bodyName->second);
  if (record == _impl->bodiesById.end())
    return result;
  result.hit = true;
  result.closest.bodyId = record->second.bodyId;
  result.closest.nodeId = record->second.nodeId;
  result.closest.colliderId = record->second.colliderId;
  result.closest.position = toPh(callback.m_hitPointWorld);
  result.closest.normal = toPh(callback.m_hitNormalWorld);
  result.closest.distance = (result.closest.position - query.origin).norm();
  return result;
}

std::vector<PhPhysicsContactEvent> PhBulletWorld::drainContactEvents() {
  auto events = std::move(_impl->contactEvents);
  _impl->contactEvents.clear();
  return events;
}
