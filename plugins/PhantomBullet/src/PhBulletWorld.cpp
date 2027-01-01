#include "PhBulletWorld.hpp"

#include <core/PhHash.hpp>
#include <core/PhMesh3d.hpp>
#include <physics/PhPhysicsBodyChanges.hpp>
#include <physics/PhPhysicsMuscle.hpp>
#include <render/PhHeightField.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <mutex>
#include <numbers>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <BulletCollision/CollisionDispatch/btManifoldResult.h>
#include <BulletCollision/CollisionShapes/btHeightfieldTerrainShape.h>
#include <BulletCollision/CollisionShapes/btShapeHull.h>
#include <BulletDynamics/ConstraintSolver/btConeTwistConstraint.h>
#include <BulletDynamics/ConstraintSolver/btGeneric6DofSpring2Constraint.h>
#include <BulletSoftBody/btDefaultSoftBodySolver.h>
#include <BulletSoftBody/btSoftBodyHelpers.h>
#include <BulletSoftBody/btSoftBodyRigidBodyCollisionConfiguration.h>
#include <BulletSoftBody/btSoftRigidDynamicsWorld.h>
#include <btBulletDynamicsCommon.h>

namespace {
struct ContactProperties {
  btVector3 linear{0, 0, 0};
  btVector3 angular{0, 0, 0};
  btScalar friction = btScalar(0.6);
  int contactDimensions = 3;
};

std::mutex gSurfaceCallbackMutex;
size_t gSurfaceCallbackUsers = 0;
ContactAddedCallback gPreviousContactAddedCallback = nullptr;

const ContactProperties *
contactProperties(const btCollisionObjectWrapper *wrapper) {
  if (!wrapper)
    return nullptr;
  return static_cast<const ContactProperties *>(
      wrapper->getCollisionShape()->getUserPointer());
}

btVector3 surfaceVelocityAt(const btCollisionObjectWrapper *wrapper,
                            const ContactProperties *properties,
                            const btVector3 &point) {
  if (!wrapper || !properties)
    return {0, 0, 0};
  const auto &world = wrapper->getWorldTransform();
  const btVector3 linear = world.getBasis() * properties->linear;
  const btVector3 angular = world.getBasis() * properties->angular;
  return linear + angular.cross(point - world.getOrigin());
}

bool surfaceContactAdded(btManifoldPoint &point,
                         const btCollisionObjectWrapper *objectA, int partA,
                         int indexA, const btCollisionObjectWrapper *objectB,
                         int partB, int indexB) {
  bool accepted = true;
  if (gPreviousContactAddedCallback)
    accepted = gPreviousContactAddedCallback(point, objectA, partA, indexA,
                                             objectB, partB, indexB);

  const auto *propertiesA = contactProperties(objectA);
  const auto *propertiesB = contactProperties(objectB);
  if (propertiesA || propertiesB) {
    const int dimensionsA = propertiesA ? propertiesA->contactDimensions : 3;
    const int dimensionsB = propertiesB ? propertiesB->contactDimensions : 3;
    if (std::max(dimensionsA, dimensionsB) < 3) {
      point.m_combinedFriction = 0.0f;
    } else {
      const btScalar frictionA =
          propertiesA ? propertiesA->friction
                      : objectA->getCollisionObject()->getFriction();
      const btScalar frictionB =
          propertiesB ? propertiesB->friction
                      : objectB->getCollisionObject()->getFriction();
      point.m_combinedFriction =
          phPhysicsCombineMaterialValue(frictionA, frictionB, 10.0f);
    }
  }

  const btVector3 relative =
      surfaceVelocityAt(objectB, propertiesB, point.getPositionWorldOnB()) -
      surfaceVelocityAt(objectA, propertiesA, point.getPositionWorldOnA());
  const btVector3 tangent =
      relative - point.m_normalWorldOnB * relative.dot(point.m_normalWorldOnB);
  if (tangent.length2() <= SIMD_EPSILON)
    return accepted;

  point.m_lateralFrictionDir1 = tangent.normalized();
  point.m_lateralFrictionDir2 =
      point.m_normalWorldOnB.cross(point.m_lateralFrictionDir1).normalized();
  point.m_contactMotion1 = relative.dot(point.m_lateralFrictionDir1);
  point.m_contactMotion2 = relative.dot(point.m_lateralFrictionDir2);
  point.m_contactPointFlags |= BT_CONTACT_FLAG_LATERAL_FRICTION_INITIALIZED;
  return accepted;
}

void retainSurfaceCallback() {
  std::lock_guard lock(gSurfaceCallbackMutex);
  if (gSurfaceCallbackUsers++ == 0) {
    gPreviousContactAddedCallback = gContactAddedCallback;
    gContactAddedCallback = &surfaceContactAdded;
  }
}

void releaseSurfaceCallback() {
  std::lock_guard lock(gSurfaceCallbackMutex);
  if (gSurfaceCallbackUsers > 0 && --gSurfaceCallbackUsers == 0) {
    if (gContactAddedCallback == &surfaceContactAdded)
      gContactAddedCallback = gPreviousContactAddedCallback;
    gPreviousContactAddedCallback = nullptr;
  }
}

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

uint64_t surfaceEdgeKey(uint32_t a, uint32_t b) {
  if (a > b)
    std::swap(a, b);
  return (static_cast<uint64_t>(a) << 32) | b;
}

std::unordered_set<uint64_t>
triangulationShearEdges(const std::vector<PhVector3f> &vertices,
                        const std::vector<uint32_t> &triangles,
                        const PhVector3f &scale) {
  std::unordered_map<uint64_t, std::vector<uint32_t>> oppositeVertices;
  for (size_t triangle = 0; triangle + 2 < triangles.size(); triangle += 3) {
    const std::array<uint32_t, 3> face{
        triangles[triangle], triangles[triangle + 1], triangles[triangle + 2]};
    for (int edge = 0; edge < 3; ++edge)
      oppositeVertices[surfaceEdgeKey(face[edge], face[(edge + 1) % 3])]
          .push_back(face[(edge + 2) % 3]);
  }

  constexpr float angleTolerance = 8.0f * std::numbers::pi_v<float> / 180.0f;
  const float squaredSinTolerance =
      std::sin(angleTolerance) * std::sin(angleTolerance);
  const float squaredCosTolerance =
      std::cos(angleTolerance) * std::cos(angleTolerance);
  std::unordered_set<uint64_t> result;
  for (const auto &[key, opposite] : oppositeVertices) {
    if (opposite.size() != 2 || opposite[0] == opposite[1])
      continue;
    const uint32_t a = static_cast<uint32_t>(key >> 32);
    const uint32_t b = static_cast<uint32_t>(key);
    if (a >= vertices.size() || b >= vertices.size() ||
        opposite[0] >= vertices.size() || opposite[1] >= vertices.size())
      continue;
    const PhVector3f pa = vertices[a].cwiseProduct(scale);
    const PhVector3f pb = vertices[b].cwiseProduct(scale);
    const PhVector3f pc = vertices[opposite[0]].cwiseProduct(scale);
    const PhVector3f pd = vertices[opposite[1]].cwiseProduct(scale);
    const PhVector3f normal0 = (pb - pa).cross(pc - pa);
    const PhVector3f normal1 = (pd - pa).cross(pb - pa);
    if (normal0.dot(normal0) <= 1.0e-12f || normal1.dot(normal1) <= 1.0e-12f ||
        normal0.dot(normal1) * normal0.dot(normal1) <
            squaredCosTolerance * normal0.dot(normal0) * normal1.dot(normal1))
      continue;
    const PhVector3f diagonal0 = pc - pa;
    const PhVector3f diagonal1 = pd - pa;
    if (diagonal0.dot(diagonal1) * diagonal0.dot(diagonal1) <
        squaredSinTolerance * diagonal0.dot(diagonal0) *
            diagonal1.dot(diagonal1))
      result.insert(key);
  }
  return result;
}

// Whether a body collides as triangle meshes and nothing else.
bool isMeshOnly(const btCollisionShape *shape) {
  if (!shape)
    return false;
  if (shape->getShapeType() == TRIANGLE_MESH_SHAPE_PROXYTYPE)
    return true;
  if (!shape->isCompound())
    return false;
  const auto *compound = static_cast<const btCompoundShape *>(shape);
  for (int child = 0; child < compound->getNumChildShapes(); ++child)
    if (compound->getChildShape(child)->getShapeType() !=
        TRIANGLE_MESH_SHAPE_PROXYTYPE)
      return false;
  return compound->getNumChildShapes() > 0;
}

class CollisionFilter final : public btOverlapFilterCallback {
public:
  void setMode(PhPhysicsCollisionFilterMode mode) { _mode = mode; }

  bool needBroadphaseCollision(btBroadphaseProxy *a,
                               btBroadphaseProxy *b) const override {
    // Bullet meets a deformable with a triangle mesh by visiting every
    // triangle under the deformable's bounds, each step. The world answers
    // that pair itself, from the triangles around each node.
    const auto *objectA =
        static_cast<const btCollisionObject *>(a->m_clientObject);
    const auto *objectB =
        static_cast<const btCollisionObject *>(b->m_clientObject);
    if (objectA && objectB) {
      const bool softA =
          objectA->getInternalType() == btCollisionObject::CO_SOFT_BODY;
      const bool softB =
          objectB->getInternalType() == btCollisionObject::CO_SOFT_BODY;
      if ((softA && isMeshOnly(objectB->getCollisionShape())) ||
          (softB && isMeshOnly(objectA->getCollisionShape())))
        return false;
    }
    const bool aAcceptsB =
        (a->m_collisionFilterGroup & b->m_collisionFilterMask) != 0;
    const bool bAcceptsA =
        (b->m_collisionFilterGroup & a->m_collisionFilterMask) != 0;
    return _mode == PhPhysicsCollisionFilterMode::Either
               ? aAcceptsB || bAcceptsA
               : aAcceptsB && bAcceptsA;
  }

private:
  PhPhysicsCollisionFilterMode _mode = PhPhysicsCollisionFilterMode::Mutual;
};

btTransform jointFrame(const btVector3 &origin, const btVector3 &axis) {
  btTransform frame;
  frame.setIdentity();
  frame.setOrigin(origin);
  const btVector3 normalized =
      axis.length2() > SIMD_EPSILON ? axis.normalized() : btVector3(1, 0, 0);
  frame.setRotation(shortestArcQuat(btVector3(1, 0, 0), normalized));
  return frame;
}

btTransform hingeFrame(const btVector3 &origin, const btVector3 &axis) {
  btTransform frame;
  frame.setIdentity();
  frame.setOrigin(origin);
  const btVector3 normalized =
      axis.length2() > SIMD_EPSILON ? axis.normalized() : btVector3(0, 1, 0);
  frame.setRotation(shortestArcQuat(btVector3(0, 0, 1), normalized));
  return frame;
}

void streamShape(PhHash::Stream &stream, const PhCollisionShapeDesc &shape) {
  stream << static_cast<int>(shape.type) << shape.halfExtents << shape.radius
         << shape.height << static_cast<const void *>(shape.mesh.get())
         << phPhysicsGroundKey(shape);
}

void streamPlace(PhHash::Stream &stream,
                 const PhPhysicsColliderDesc &collider) {
  const auto &rotation = collider.localTransform.rotation();
  stream << collider.localTransform.position() << rotation.w() << rotation.x()
         << rotation.y() << rotation.z();
}

// How large all that bodies collide with is, and where on them.
uint64_t shapesOf(const PhPhysicsSceneSnapshot &snapshot) {
  PhHash::Stream stream;
  for (const auto &shape : snapshot.shapes) {
    stream << shape.shapeId;
    streamShape(stream, shape);
  }
  for (const auto &collider : snapshot.colliders) {
    stream << collider.shapeId;
    streamPlace(stream, collider);
  }
  return stream.value();
}

// What a rebuild depends on. Not what shapesOf() tells of: see changeShapes().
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
           << joint.motorEnabled << ':' << joint.motorTarget << ':'
           << joint.motorStrength << ':' << joint.damping << ':'
           << joint.stiffness << ':' << joint.springReference << ':'
           << joint.armature << ':' << joint.frictionLoss << ':'
           << joint.swingLimit << ':' << joint.twistLimit << ':'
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
      stream << ":j:" << term.jointId << ':' << term.coefficient;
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
} // namespace

struct PhBulletWorld::Impl {
  // What a body collides with, and all that is made of.
  struct HeldShapes {
    std::vector<std::unique_ptr<btTriangleMesh>> meshes;
    std::vector<std::unique_ptr<ContactProperties>> properties;
    std::vector<std::unique_ptr<btCollisionShape>> shapes;
  };

  struct SphereColliderRecord {
    btVector3 localCenter{0, 0, 0};
    btScalar radius = 0;
    btVector3 previousWorldCenter{0, 0, 0};
  };

  struct CapsuleColliderRecord {
    btTransform localTransform = btTransform::getIdentity();
    btTransform previousWorldTransform = btTransform::getIdentity();
    btScalar radius = 0;
    btScalar halfSegment = 0;
  };

  struct BoxColliderRecord {
    btTransform localTransform = btTransform::getIdentity();
    btTransform previousWorldTransform = btTransform::getIdentity();
    btVector3 halfExtents{0, 0, 0};
    btScalar margin = 0;
    int sweepAxis = -1;
    btScalar sweepSign = 0;
  };

  struct PlaneColliderRecord {
    btTransform localTransform = btTransform::getIdentity();
    btScalar margin = 0;
  };

  struct MeshColliderRecord {
    btTransform localTransform = btTransform::getIdentity();
    const btBvhTriangleMeshShape *shape = nullptr;
  };

  struct BodyRecord {
    std::string bodyId;
    std::string nodeId;
    std::string colliderId;
    PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Static;
    PhPhysicsBodyDesc fluidDesc;
    PhVector3f fluidSemiaxes{0.0f, 0.0f, 0.0f};
    btScalar displacedVolume = 0;
    short collisionGroup = 1;
    short collisionMask = -1;
    btTransform bodyToPhysics = btTransform::getIdentity();
    std::vector<SphereColliderRecord> sphereColliders;
    std::vector<CapsuleColliderRecord> capsuleColliders;
    std::vector<BoxColliderRecord> boxColliders;
    std::vector<PlaneColliderRecord> planeColliders;
    std::vector<MeshColliderRecord> meshColliders;
    uint64_t shapeKey = 0; // shapeKeyOf its colliders
    HeldShapes held;       // longer than the body
    std::unique_ptr<btDefaultMotionState> motionState;
    std::unique_ptr<btRigidBody> body;
    bool deformableGripActive = false;
    btVector3 deformableGripNormal{0, 0, 0};
    btVector3 deformableGripPosition{0, 0, 0};
    btVector3 previousDeformableGripPosition{0, 0, 0};
  };

  // A constraint of the scene's joints, and the most it had to take since that
  // was last told.
  struct JointLoad {
    btTypedConstraint *constraint = nullptr;
    btVector3 anchor{0, 0, 0}; // in the frame of its body B, the child
    btJointFeedback feedback;
    std::vector<std::string> jointIds;
    bool canBreak = false;
    float force = 0.0f;
    float torque = 0.0f;

    // Bullet writes there as long as it is asked to.
    void ask(bool isAsked) {
      canBreak = isAsked;
      constraint->setJointFeedback(isAsked ? &feedback : nullptr);
    }
  };
  static bool canBreak(const PhPhysicsJointDesc &joint) {
    return joint.breakForce > 0.0f || joint.breakTorque > 0.0f;
  }

  struct TendonLeg {
    BodyRecord *a = nullptr;
    BodyRecord *b = nullptr;
    btVector3 localAnchorA{0, 0, 0};
    btVector3 localAnchorB{0, 0, 0};
    btScalar minLength = 0;
    btScalar maxLength = 0;
  };

  struct TendonActuatorPoint {
    BodyRecord *body = nullptr;
    btVector3 localAnchor{0, 0, 0};
    btScalar divisor = 1;
  };

  struct SpatialTendonActuator {
    std::string actuatorId;
    PhPhysicsActuatorType type = PhPhysicsActuatorType::Motor;
    btScalar gear = 1;
    btScalar controlMin = 0;
    btScalar controlMax = 0;
    btScalar control = 0;
    btScalar gain = 0;
    btScalar damping = 0;
    btScalar bias = 0;
    PhPhysicsMuscleDesc muscle;
    std::vector<TendonActuatorPoint> points;
  };

  struct SpatialTendonState {
    btScalar activation = 0;
    btScalar previousLength = 0;
    bool initialized = false;
  };

  struct SliderCrankActuator {
    BodyRecord *crankBody = nullptr;
    BodyRecord *sliderBody = nullptr;
    btVector3 crankLocalAnchor{0, 0, 0};
    btVector3 sliderLocalAnchor{0, 0, 0};
    btVector3 sliderLocalAxis{0, 1, 0};
    PhPhysicsActuatorType type = PhPhysicsActuatorType::Motor;
    btScalar crankLength = 0;
    btScalar gear = 1;
    btScalar controlMin = 0;
    btScalar controlMax = 0;
    btScalar control = 0;
    btScalar gain = 0;
    btScalar damping = 0;
    btScalar bias = 0;
  };

  struct DeformableRecord {
    struct VolumeConstraint {
      std::array<int, 4> vertices{};
      btScalar minimumSixVolume = 0;
    };

    struct Pin {
      int vertex = 0;
      BodyRecord *body = nullptr;
      btVector3 localAnchor{0, 0, 0};
    };

    std::string deformableId;
    std::string nodeId;
    int dimension = 0;
    bool strainEquality = false;
    bool stiffPinnedSurface = false;
    bool radial = false;
    std::unique_ptr<btSoftBody> body;
    btScalar internalDampingRate = 0; // along its links
    btScalar vertexDampingRate = 0;
    btScalar fluidDampingRate = 0;
    btScalar collisionRadius = 0;
    btScalar restLength = 0;
    btScalar shapeMatching = 0;
    btScalar shapeRecovery = 0;
    btScalar contactFriction = 0;
    short collisionGroup = 1;
    short collisionMask = -1;
    std::vector<btVector3> previousPositions;
    std::vector<VolumeConstraint> volumeConstraints;
    std::vector<int> closedLoop;
    std::vector<Pin> pins;
    std::vector<PhPhysicsPull> pulls; // of each node, or none
    std::vector<PhVector3f> authored;
  };

  struct JointConstraintRecord {
    btTypedConstraint *constraint = nullptr;
    PhPhysicsJointType type = PhPhysicsJointType::Hinge;
    btVector3 axis{0, 1, 0};
    btVector3 childLocalAxis{0, 1, 0};
    BodyRecord *parent = nullptr;
    BodyRecord *child = nullptr;
    btScalar initialPosition = 0;
    int sixDofAxis = -1;
    btScalar sixDofSign = 1;
  };

  struct JointActuatorRecord {
    JointConstraintRecord *joint = nullptr;
    PhPhysicsActuatorType type = PhPhysicsActuatorType::Motor;
    btScalar target = 0;
    btScalar gain = 0;
    btScalar damping = 0;
  };

  struct JointDampingRecord {
    PhPhysicsJointType type = PhPhysicsJointType::Hinge;
    BodyRecord *parent = nullptr;
    BodyRecord *child = nullptr;
    btVector3 childLocalAxis{0, 1, 0};
    btScalar damping = 0;
    btScalar frictionLoss = 0;
  };

  struct JointCouplingRecord {
    JointConstraintRecord *dependent = nullptr;
    JointConstraintRecord *driver = nullptr;
    btScalar offset = 0;
    btScalar ratio = 1;
  };

  explicit Impl(const PhPhysicsWorldDesc &worldDesc)
      : desc(worldDesc),
        collisionConfiguration(
            std::make_unique<btSoftBodyRigidBodyCollisionConfiguration>()),
        dispatcher(std::make_unique<btCollisionDispatcher>(
            collisionConfiguration.get())),
        broadphase(std::make_unique<btDbvtBroadphase>()),
        solver(std::make_unique<btSequentialImpulseConstraintSolver>()),
        softSolver(std::make_unique<btDefaultSoftBodySolver>()),
        world(std::make_unique<btSoftRigidDynamicsWorld>(
            dispatcher.get(), broadphase.get(), solver.get(),
            collisionConfiguration.get(), softSolver.get())) {
    collisionFilter.setMode(desc.collisionFilterMode);
    broadphase->getOverlappingPairCache()->setOverlapFilterCallback(
        &collisionFilter);
    world->setGravity(toBullet(desc.gravity));
    auto &worldInfo = world->getWorldInfo();
    worldInfo.m_gravity = toBullet(desc.gravity);
    auto &solverInfo = world->getSolverInfo();
    solverInfo.m_numIterations = 20;
    solverInfo.m_splitImpulse = true;
    solverInfo.m_splitImpulsePenetrationThreshold = btScalar(0);
    solverInfo.m_solverMode |= SOLVER_USE_2_FRICTION_DIRECTIONS |
                               SOLVER_ENABLE_FRICTION_DIRECTION_CACHING;
    // Ignore sub-0.05 mm penetration noise in tightly packed mechanisms.
    solverInfo.m_linearSlop = btScalar(5e-5);
  }

  ~Impl() { clear(); }

  // How a soft body was when the world was built anew.
  struct SoftState {
    std::vector<PhVector3f> authored;
    std::vector<std::pair<btVector3, btVector3>> points; // place and velocity
  };
  std::unordered_map<std::string, SoftState> softStates() const {
    std::unordered_map<std::string, SoftState> states;
    for (const auto &[id, record] : deformablesById) {
      SoftState &state = states[id];
      state.authored = record.authored;
      for (int i = 0; i < record.body->m_nodes.size(); ++i)
        state.points.emplace_back(record.body->m_nodes[i].m_x,
                                  record.body->m_nodes[i].m_v);
    }
    return states;
  }
  // The soft bodies that are the same as before go on from where they were: a
  // body added to the scene is no reason for a curtain to hang anew.
  void restoreSoft(const std::unordered_map<std::string, SoftState> &states) {
    for (auto &[id, record] : deformablesById) {
      const auto found = states.find(id);
      if (found == states.end() || found->second.authored != record.authored ||
          found->second.points.size() !=
              static_cast<size_t>(record.body->m_nodes.size()))
        continue;
      for (int i = 0; i < record.body->m_nodes.size(); ++i) {
        auto &node = record.body->m_nodes[i];
        const auto &[place, velocity] =
            found->second.points[static_cast<size_t>(i)];
        node.m_x = node.m_q = place;
        node.m_v = velocity;
        record.previousPositions[static_cast<size_t>(i)] = place;
      }
      record.body->updateNormals();
      record.body->updateBounds();
      world->updateSingleAabb(record.body.get());
    }
  }

  void clear() {
    for (auto &constraint : constraints)
      world->removeConstraint(constraint.get());
    constraints.clear();
    loads.clear();
    brokenJoints.clear();
    hits.clear();
    for (auto &[_, record] : deformablesById)
      world->removeSoftBody(record.body.get());
    deformablesById.clear();
    for (auto &[_, record] : bodiesById)
      world->removeRigidBody(record.body.get());
    bodiesByObject.clear();
    bodiesById.clear();
    tendonLegs.clear();
    spatialTendonActuators.clear();
    spatialTendonStates.clear();
    jointConstraintsById.clear();
    jointDamping.clear();
    jointActuators.clear();
    bodyWrenches.clear();
    jointCouplings.clear();
    adhesionForceByBody.clear();
    making = {};
    grounds.clear();
    contactEvents.clear();
    tactileContacts.clear();
    tactileSensors.clear();
  }

  using HullPoints = btAlignedObjectArray<btVector3>;

  // All that is made goes into `making`, for the body it is for to hold.
  template <class Shape, class... Args> Shape *makeShape(Args &&...args) {
    auto shape = std::make_unique<Shape>(std::forward<Args>(args)...);
    auto *result = shape.get();
    making.shapes.push_back(std::move(shape));
    return result;
  }

  btCollisionShape *createConvexHull(const PhCollisionShapeDesc &desc) {
    if (!desc.mesh || !desc.mesh->isValid())
      return nullptr;
    // Takes long to find: what breaks tells of the same ones again, in other
    // bodies.
    HullPoints &points = hulls[desc.mesh];
    if (points.size() == 0)
      findHull(desc, points);
    auto *hull = makeShape<btConvexHullShape>();
    for (int i = 0; i < points.size(); ++i)
      hull->addPoint(points[i], false);
    hull->recalcLocalAabb();
    return hull;
  }

  static void findHull(const PhCollisionShapeDesc &desc, HullPoints &points) {
    btConvexHullShape exact;
    const auto *vertices = reinterpret_cast<const PhMesh3d::Vertex *>(
        desc.mesh->vertexData().data());
    for (uint32_t i = 0; i < desc.mesh->vertexCount(); ++i)
      exact.addPoint(toBullet(vertices[i].position), false);
    exact.recalcLocalAabb();
    exact.optimizeConvexHull();

    // Every support query walks all of a hull's points, and a dense rounded
    // mesh leaves tens of thousands on its hull. Past what Jolt keeps too, the
    // hull is taken from its extremes along evenly spread directions.
    constexpr int maximumPoints = 256;
    if (exact.getNumPoints() > maximumPoints) {
      exact.setMargin(0);
      btShapeHull spread(&exact);
      spread.buildHull(0, 1);
      for (int i = 0; i < spread.numVertices(); ++i)
        points.push_back(spread.getVertexPointer()[i]);
    } else {
      for (int i = 0; i < exact.getNumPoints(); ++i)
        points.push_back(exact.getUnscaledPoints()[i]);
    }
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
    if (!desc.mesh || !desc.mesh->isValid() || desc.mesh->indexCount() < 3 ||
        desc.mesh->topology() != PhMesh3d::Topology::Triangles)
      return nullptr;
    auto mesh = std::make_unique<btTriangleMesh>(true, false);
    const auto *vertices = reinterpret_cast<const PhMesh3d::Vertex *>(
        desc.mesh->vertexData().data());
    const auto *indices =
        reinterpret_cast<const uint32_t *>(desc.mesh->indexData().data());
    // The mesh is indexed already. Having Bullet weld the vertices searches
    // every one it holds for each one added, which is seconds for a dense mesh.
    mesh->preallocateVertices(static_cast<int>(desc.mesh->vertexCount()));
    mesh->preallocateIndices(static_cast<int>(desc.mesh->indexCount()));
    for (uint32_t i = 0; i < desc.mesh->vertexCount(); ++i)
      mesh->findOrAddVertex(toBullet(vertices[i].position), false);
    int triangleCount = 0;
    for (uint32_t i = 0; i + 2 < desc.mesh->indexCount(); i += 3) {
      if (indices[i] >= desc.mesh->vertexCount() ||
          indices[i + 1] >= desc.mesh->vertexCount() ||
          indices[i + 2] >= desc.mesh->vertexCount())
        continue;
      mesh->addTriangleIndices(static_cast<int>(indices[i]),
                               static_cast<int>(indices[i + 1]),
                               static_cast<int>(indices[i + 2]));
      ++triangleCount;
    }
    if (triangleCount == 0)
      return nullptr;
    auto *meshData = mesh.get();
    making.meshes.push_back(std::move(mesh));
    return makeShape<btBvhTriangleMeshShape>(meshData, true, true);
  }

  btCollisionShape *createHeightField(const PhCollisionShapeDesc &desc) {
    if (!desc.heights)
      return nullptr;
    const PhHeightField &ground = *desc.heights;
    // Bullet reads the heights where they are, so that they are kept here, to
    // be written over by those of another picture (changeGrounds).
    auto &held = grounds.emplace_back(std::make_unique<Ground>());
    held->shapeId = desc.shapeId;
    held->heights = desc.heights;
    held->values = ground.values;
    // The middle between the least and the most is its origin. As far down as
    // up, that is where ours is.
    const btScalar most = std::max(
        {std::abs(ground.range.x()), std::abs(ground.range.y()), 1e-3f});
    auto *shape = makeShape<btHeightfieldTerrainShape>(
        static_cast<int>(ground.columns), static_cast<int>(ground.rows),
        held->values.data(), -most, most, 1, false);
    shape->setLocalScaling(
        {btScalar(2.0f * ground.half.x() / float(ground.columns - 1)),
         btScalar(1),
         btScalar(2.0f * ground.half.y() / float(ground.rows - 1))});
    return shape;
  }

  // Bodies stay as they are, and those that slept wake up.
  void changeGrounds(const PhPhysicsSceneSnapshot &snapshot) {
    std::unordered_set<std::string> changed;
    for (const auto &shape : snapshot.shapes)
      for (const auto &ground : grounds) {
        if (ground->shapeId != shape.shapeId ||
            ground->heights == shape.heights || !shape.heights ||
            shape.heights->values.size() != ground->values.size())
          continue;
        ground->heights = shape.heights;
        std::ranges::copy(shape.heights->values, ground->values.begin());
        changed.insert(shape.shapeId);
      }
    if (changed.empty())
      return;
    for (const auto &[bodyId, record] : bodiesById) {
      if (record.motion == PhPhysicsBodyMotion::Dynamic) {
        record.body->activate();
        continue;
      }
      const auto colliders = collidersByBodyId.find(bodyId);
      auto *proxy = record.body->getBroadphaseProxy();
      if (!proxy || colliders == collidersByBodyId.end() ||
          std::ranges::none_of(colliders->second, [&](const auto &collider) {
            return changed.contains(collider.shapeId);
          }))
        continue;
      // Bullet goes by where they touched before for as long as neither body
      // moves: what lay on it would stay in the air.
      world->getBroadphase()->getOverlappingPairCache()->cleanProxyFromPairs(
          proxy, world->getDispatcher());
    }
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
      return motion == PhPhysicsBodyMotion::Dynamic ? nullptr
                                                    : createHeightField(desc);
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
      const bool rawConvexHull =
          shapeIt->second.type == PhCollisionShapeType::ConvexHull ||
          shapeIt->second.type == PhCollisionShapeType::Ellipsoid ||
          (shapeIt->second.type == PhCollisionShapeType::TriangleMesh &&
           motion != PhPhysicsBodyMotion::Static);
      if (rawConvexHull) {
        // Unlike Bullet's box/cylinder primitives, btConvexHullShape does not
        // subtract its collision margin from the authored vertices. Leaving
        // even a "safe" default margin therefore inflates the actual surface.
        // Small, tightly packed mechanisms such as MuJoCo's 19 mm cubelets
        // start overlapped and fight their joints. The portable contract says
        // zero means no ahead-of-touching contact, so keep the hull exact.
        shape->setMargin(
            std::max(btScalar(0), btScalar(collider.contactMargin)));
      } else if (collider.contactMargin > 0.0f) {
        shape->setMargin(collider.contactMargin);
      } else if (shape->isConvex() &&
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
      auto properties = std::make_unique<ContactProperties>();
      properties->linear = toBullet(collider.surfaceLinearVelocity);
      properties->angular = toBullet(collider.surfaceAngularVelocity);
      if (const auto materialIt = materialsById.find(collider.materialId);
          materialIt != materialsById.end()) {
        properties->friction = materialIt->second.friction;
        properties->contactDimensions = materialIt->second.contactDimensions;
      }
      shape->setUserPointer(properties.get());
      making.properties.push_back(std::move(properties));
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
    tactileSensors = snapshot.tactileSensors;
    denseVolumetricDeformable =
        std::ranges::any_of(snapshot.deformables, [](const auto &deformable) {
          return deformable.dimension == 3 && deformable.vertices.size() >= 256;
        });
    collisionFilter.setMode(desc.collisionFilterMode);
    shapesById.clear();
    materialsById.clear();
    collidersByBodyId.clear();
    std::unordered_set<const PhMesh3d *> meshes;
    for (const auto &shape : snapshot.shapes) {
      shapesById[shape.shapeId] = shape;
      meshes.insert(shape.mesh.get());
    }
    std::erase_if(hulls, [&](const auto &hull) {
      return !meshes.contains(hull.first.get());
    });
    for (const auto &material : snapshot.materials)
      materialsById[material.materialId] = material;
    for (const auto &collider : snapshot.colliders)
      collidersByBodyId[collider.bodyId].push_back(collider);
  }

  static bool hasBendElasticity(PhPhysicsDeformableElastic2d elasticity) {
    return elasticity == PhPhysicsDeformableElastic2d::Bend ||
           elasticity == PhPhysicsDeformableElastic2d::Both;
  }

  // Whether deformables have a contact path of their own for every collider.
  bool isCustomCollisionOnly(const PhPhysicsSceneSnapshot &snapshot) const {
    return std::ranges::all_of(snapshot.colliders, [&](const auto &collider) {
      const auto shape = shapesById.find(collider.shapeId);
      if (shape == shapesById.end())
        return true;
      switch (shape->second.type) {
      case PhCollisionShapeType::Sphere:
      case PhCollisionShapeType::Capsule:
      case PhCollisionShapeType::Box:
      case PhCollisionShapeType::Plane:
      case PhCollisionShapeType::Cylinder:
        return true;
      default:
        return false;
      }
    });
  }

  // Bullet goes by a grid of distances it lays over what a soft body meets, a
  // quarter of a metre wide: over a table not much larger that is so far off
  // that a cloth sinks into it. As wide as the cloth's own, and with some to
  // the thinnest of what it may lie on.
  btScalar distanceGridWidth() const {
    btScalar width = btScalar(0.25);
    for (const auto &[_, record] : deformablesById) {
      const auto &links = record.body->m_links;
      btScalar length = 0;
      int count = 0;
      for (int i = 0; i < links.size(); ++i)
        if (!links[i].m_bbending) {
          length += links[i].m_rl;
          ++count;
        }
      if (count > 0)
        width = std::min(width, length / btScalar(count));
    }
    for (const auto &[_, record] : bodiesById)
      for (const auto &shape : record.held.shapes)
        if (shape->isConvex()) {
          btVector3 least, most;
          shape->getAabb(btTransform::getIdentity(), least, most);
          const btVector3 size = most - least;
          width = std::min(width, std::min({size.x(), size.y(), size.z()}) *
                                      btScalar(0.25));
        }
    return std::max(width, btScalar(0.01));
  }

  // All that is in it is forgotten: it knows shapes by their addresses, which
  // others have by now.
  void layDistanceGrid() {
    auto &distances = world->getWorldInfo().m_sparsesdf;
    distances.setDefaultVoxelsz(distanceGridWidth());
    distances.Reset();
  }

  void createDeformables(const PhPhysicsSceneSnapshot &snapshot) {
    auto &worldInfo = world->getWorldInfo();
    customCollisionOnly = isCustomCollisionOnly(snapshot);
    for (const auto &deformable : snapshot.deformables) {
      const bool shapeMatchedVolume =
          deformable.dimension == 3 &&
          (deformable.dof != PhPhysicsDeformableDof::Vertex ||
           (deformable.vertices.size() >= 256 &&
            deformable.equality != PhPhysicsDeformableEquality::None));
      const int elementSize = deformable.dimension == 1
                                  ? 2
                                  : (deformable.dimension == 2
                                         ? 3
                                         : (deformable.dimension == 3 ? 4 : 0));
      const std::vector<uint32_t> surfaceElements =
          phPhysicsDeformableSurfaceTriangles(deformable);
      const std::unordered_set<uint64_t> shearEdges =
          deformable.dimension == 2 &&
                  deformable.equality != PhPhysicsDeformableEquality::None &&
                  deformable.fixedVertices.size() >= 4
              ? triangulationShearEdges(deformable.vertices, surfaceElements,
                                        deformable.worldTransform.scale())
              : std::unordered_set<uint64_t>{};
      const size_t minimumVertices = deformable.dimension == 1 ? 2 : 3;
      if (elementSize == 0 || deformable.vertices.size() < minimumVertices ||
          deformable.elements.size() < static_cast<size_t>(elementSize) ||
          deformable.elements.size() % static_cast<size_t>(elementSize) != 0 ||
          (deformable.dimension != 1 && surfaceElements.empty()))
        continue;

      std::vector<btVector3> points;
      points.reserve(deformable.vertices.size());
      const PhVector3f scale = deformable.worldTransform.scale();
      for (const auto &vertex : deformable.vertices) {
        const PhVector3f scaled = vertex.cwiseProduct(scale);
        points.emplace_back(scaled.x(), scaled.y(), scaled.z());
      }

      bool valid = true;
      for (uint32_t index : deformable.elements) {
        if (index >= deformable.vertices.size()) {
          valid = false;
          break;
        }
      }
      if (!valid)
        continue;

      bool compactVolumetricBlock = false;
      if (deformable.dimension == 3 && points.size() >= 256) {
        btVector3 minimum = points.front();
        btVector3 maximum = minimum;
        for (const auto &point : points) {
          minimum.setMin(point);
          maximum.setMax(point);
        }
        const btVector3 span = maximum - minimum;
        const btScalar minimumSpan = std::min({span.x(), span.y(), span.z()});
        const btScalar maximumSpan = std::max({span.x(), span.y(), span.z()});
        compactVolumetricBlock = minimumSpan > SIMD_EPSILON &&
                                 maximumSpan <= minimumSpan * btScalar(2);
      }

      std::unique_ptr<btSoftBody> body;
      std::vector<DeformableRecord::VolumeConstraint> volumeConstraints;
      const btScalar minimumVolumeRatio =
          compactVolumetricBlock ? btScalar(0.5) : btScalar(0.6);
      if (deformable.dimension == 1) {
        std::vector<btScalar> masses(points.size(),
                                     positive(deformable.mass, 0.000001f) /
                                         static_cast<btScalar>(points.size()));
        body = std::make_unique<btSoftBody>(&worldInfo,
                                            static_cast<int>(points.size()),
                                            points.data(), masses.data());
        for (size_t i = 0; i < deformable.elements.size(); i += 2)
          body->appendLink(static_cast<int>(deformable.elements[i]),
                           static_cast<int>(deformable.elements[i + 1]),
                           nullptr, true);
      } else if (deformable.dimension == 2) {
        std::vector<btScalar> vertices;
        vertices.reserve(points.size() * 3);
        for (const auto &point : points) {
          vertices.push_back(point.x());
          vertices.push_back(point.y());
          vertices.push_back(point.z());
        }
        std::vector<int> triangles;
        triangles.reserve(surfaceElements.size());
        for (uint32_t index : surfaceElements)
          triangles.push_back(static_cast<int>(index));
        body.reset(btSoftBodyHelpers::CreateFromTriMesh(
            worldInfo, vertices.data(), triangles.data(),
            static_cast<int>(triangles.size() / 3), false));
      } else {
        std::vector<btScalar> masses(points.size(),
                                     positive(deformable.mass, 0.000001f) /
                                         static_cast<btScalar>(points.size()));
        body = std::make_unique<btSoftBody>(&worldInfo,
                                            static_cast<int>(points.size()),
                                            points.data(), masses.data());
        for (size_t i = 0; i < deformable.elements.size(); i += 4) {
          const int a = static_cast<int>(deformable.elements[i]);
          const int b = static_cast<int>(deformable.elements[i + 1]);
          int c = static_cast<int>(deformable.elements[i + 2]);
          int d = static_cast<int>(deformable.elements[i + 3]);
          btScalar sixVolume = (points[b] - points[a])
                                   .cross(points[c] - points[a])
                                   .dot(points[d] - points[a]);
          if (sixVolume < btScalar(0)) {
            std::swap(c, d);
            sixVolume = -sixVolume;
          }
          body->appendTetra(a, b, c, d);
          volumeConstraints.push_back(
              {{a, b, c, d}, minimumVolumeRatio * sixVolume});
          const std::array<std::pair<int, int>, 6> tetraEdges{{
              {a, b},
              {a, c},
              {a, d},
              {b, c},
              {b, d},
              {c, d},
          }};
          for (const auto &[u, v] : tetraEdges)
            body->appendLink(u, v, nullptr, true);
        }
        for (size_t i = 0; i < surfaceElements.size(); i += 3)
          body->appendFace(static_cast<int>(surfaceElements[i]),
                           static_cast<int>(surfaceElements[i + 1]),
                           static_cast<int>(surfaceElements[i + 2]));
        body->initializeDmInverse();
        body->m_tetraScratches.resize(body->m_tetras.size());
        body->m_tetraScratchesTn.resize(body->m_tetras.size());
      }
      if (!body)
        continue;

      body->transform(toBullet(deformable.worldTransform));
      if (deformable.dimension == 3)
        body->setVolumeMass(positive(deformable.mass, 0.000001f));
      else
        body->setTotalMass(positive(deformable.mass, 0.000001f),
                           deformable.dimension == 2);
      for (uint32_t vertex : deformable.fixedVertices)
        if (vertex < static_cast<uint32_t>(body->m_nodes.size()))
          body->setMass(static_cast<int>(vertex), 0);
      for (const auto &pin : deformable.pins) {
        // MuJoCo radial flexcomp's first vertex denotes its parent body's
        // center. Bullet soft-body anchors are one-way, so pinning it to the
        // collisionless parent drags the volume through the floor.
        if (deformable.dof == PhPhysicsDeformableDof::Radial)
          continue;
        if (pin.vertex < static_cast<uint32_t>(body->m_nodes.size()) &&
            bodiesById.count(pin.bodyId))
          body->setMass(static_cast<int>(pin.vertex), 0);
      }
      body->setTotalMass(positive(deformable.mass, 0.000001f));
      const btScalar effectiveThickness =
          deformable.dimension == 3 ? btScalar(1)
          : deformable.dof == PhPhysicsDeformableDof::Vertex
              ? btScalar(deformable.thickness)
              : btScalar(1);
      // Parallel tetrahedral links otherwise saturate Bullet's normalized
      // stiffness long before a volumetric Young modulus becomes soft.
      const bool interpolatedVolume =
          deformable.dimension == 3 &&
          deformable.dof != PhPhysicsDeformableDof::Vertex;
      const btScalar stiffnessReference =
          compactVolumetricBlock      ? btScalar(200'000)
          : interpolatedVolume        ? btScalar(100'000)
          : deformable.dimension == 3 ? btScalar(2'000'000)
                                      : btScalar(1'000);
      const btScalar stretch =
          deformable.equality != PhPhysicsDeformableEquality::None
              ? (deformable.edgeStiffness > 0.0f
                     ? std::clamp(btScalar(deformable.edgeStiffness) /
                                      (btScalar(deformable.edgeStiffness) +
                                       btScalar(1)),
                                  btScalar(0), btScalar(1))
                 : deformable.equality == PhPhysicsDeformableEquality::Strain
                     ? btScalar(0.6)
                     : btScalar(1))
              : std::clamp(
                    btScalar(deformable.young) * effectiveThickness /
                        (btScalar(deformable.young) * effectiveThickness +
                         stiffnessReference),
                    btScalar(0), btScalar(1));
      body->m_materials[0]->m_kLST = stretch;
      if (!shearEdges.empty()) {
        auto *shearMaterial = body->appendMaterial();
        // Bullet needs a small diagonal stabilizer to keep a loaded coarse
        // cloth from folding through itself. It remains far softer than the
        // authored grid edges and does not add any mesh topology.
        shearMaterial->m_kLST = btScalar(0.01);
        for (int linkIndex = 0; linkIndex < body->m_links.size(); ++linkIndex) {
          auto &link = body->m_links[linkIndex];
          const ptrdiff_t a = link.m_n[0] - &body->m_nodes[0];
          const ptrdiff_t b = link.m_n[1] - &body->m_nodes[0];
          if (a >= 0 && b >= 0 &&
              shearEdges.contains(surfaceEdgeKey(static_cast<uint32_t>(a),
                                                 static_cast<uint32_t>(b))))
            link.m_material = shearMaterial;
        }
      }
      if (hasBendElasticity(deformable.elastic2d) && deformable.young > 0.0f &&
          deformable.thickness > 0.0f) {
        const btScalar poisson = std::clamp(btScalar(deformable.poisson),
                                            btScalar(-0.99), btScalar(0.49));
        const btScalar thickness = deformable.thickness;
        const btScalar rigidity =
            deformable.young * thickness * thickness * thickness /
            (btScalar(12) *
             std::max(btScalar(0.0001), btScalar(1) - poisson * poisson));
        auto *bendMaterial = body->appendMaterial();
        bendMaterial->m_kLST = std::clamp(rigidity / (rigidity + btScalar(1)),
                                          btScalar(0), btScalar(1));
        body->generateBendingConstraints(2, bendMaterial);
      }
      // Links that share a vertex wait for each other, so that they are set
      // apart; what comes out is the same to the bit.
      if (body->m_links.size() > 1)
        btSoftBodyHelpers::ReoptimizeLinkOrder(body.get());

      body->m_cfg.kDP = btScalar(0);
      body->m_cfg.kDF = std::clamp(btScalar(deformable.friction.x()),
                                   btScalar(0), btScalar(1));
      body->m_cfg.kCHR = btScalar(1);
      body->m_cfg.kKHR = btScalar(1);
      body->m_cfg.kSHR = btScalar(1);
      // Dense tetrahedral grids already have thousands of linked constraints;
      // fewer iterations keep them real-time without reducing their topology.
      const int solverIterations =
          deformable.dimension == 3 && deformable.vertices.size() >= 256 ? 8
                                                                         : 20;
      body->m_cfg.piterations = solverIterations;
      body->m_cfg.viterations = solverIterations;
      if (shapeMatchedVolume) {
        body->m_cfg.kMT = std::clamp(
            stretch * (interpolatedVolume ? btScalar(0.75) : btScalar(0.1)),
            interpolatedVolume ? btScalar(0.04) : btScalar(0.01),
            btScalar(0.2));
        body->m_cfg.kVC = btScalar(20);
        body->setPose(true, true);
      }
      body->m_cfg.collisions = btSoftBody::fCollision::SDF_RS;
      const bool selfCollision =
          deformable.internalCollision ||
          deformable.selfCollision != PhPhysicsDeformableSelfCollision::None;
      body->setSelfCollision(selfCollision);
      if (selfCollision)
        body->m_cfg.collisions |= btSoftBody::fCollision::VF_SS;
      const btScalar collisionRadius = std::max(
          btScalar(0), btScalar(deformable.radius + deformable.contactMargin -
                                deformable.contactGap));
      body->getCollisionShape()->setMargin(collisionRadius);

      auto *softBody = body.get();
      const short collisionGroup = filterBits(deformable.layer);
      const short collisionMask = filterBits(deformable.mask);
      // Bullet's sparse SDF only evaluates convex shapes; planes otherwise
      // report zero distance everywhere. Prefer the explicit contact paths
      // when every collider is one they cover, avoiding both that plane error
      // and native/custom double response.
      const bool nativeCollision =
          deformable.dof == PhPhysicsDeformableDof::Vertex &&
          !customCollisionOnly;
      world->addSoftBody(softBody, nativeCollision ? collisionGroup : 0,
                         nativeCollision ? collisionMask : 0);

      DeformableRecord record;
      record.deformableId = deformable.deformableId;
      record.nodeId = deformable.nodeId;
      record.dimension = deformable.dimension;
      record.strainEquality =
          deformable.equality == PhPhysicsDeformableEquality::Strain;
      record.stiffPinnedSurface =
          deformable.dimension == 2 &&
          deformable.equality != PhPhysicsDeformableEquality::None &&
          !deformable.fixedVertices.empty();
      record.radial = deformable.dof == PhPhysicsDeformableDof::Radial;
      record.body = std::move(body);
      if (deformable.dimension == 1)
        for (int linkIndex = 0; linkIndex < record.body->m_links.size();
             ++linkIndex)
          record.restLength += record.body->m_links[linkIndex].m_rl;
      if (deformable.dimension == 1 && deformable.vertices.size() >= 3) {
        std::vector<std::vector<int>> neighbors(deformable.vertices.size());
        for (size_t edge = 0; edge + 1 < deformable.elements.size();
             edge += 2) {
          const uint32_t a = deformable.elements[edge];
          const uint32_t b = deformable.elements[edge + 1];
          if (a >= neighbors.size() || b >= neighbors.size()) {
            neighbors.clear();
            break;
          }
          neighbors[a].push_back(static_cast<int>(b));
          neighbors[b].push_back(static_cast<int>(a));
        }
        if (!neighbors.empty() &&
            std::ranges::none_of(neighbors, [](const auto &value) {
              return value.size() != 2;
            })) {
          record.closedLoop.reserve(neighbors.size());
          int previous = -1;
          int current = 0;
          do {
            record.closedLoop.push_back(current);
            const auto &adjacent = neighbors[static_cast<size_t>(current)];
            const int next =
                adjacent[0] != previous ? adjacent[0] : adjacent[1];
            previous = current;
            current = next;
          } while (current != record.closedLoop.front() &&
                   record.closedLoop.size() <= neighbors.size());
          if (record.closedLoop.size() != neighbors.size() ||
              current != record.closedLoop.front())
            record.closedLoop.clear();
        }
      }
      record.internalDampingRate =
          std::max(btScalar(0), btScalar(deformable.edgeDamping +
                                         deformable.elasticDamping));
      record.vertexDampingRate =
          std::max(btScalar(0), btScalar(deformable.vertexDamping *
                                         float(deformable.vertices.size()) /
                                         positive(deformable.mass, 0.000001f)));
      if (desc.fluidViscosity > 0.0f && deformable.radius > 0.0f)
        record.fluidDampingRate =
            btScalar(3) * std::numbers::pi_v<btScalar> *
            btScalar(desc.fluidViscosity) * btScalar(deformable.radius) *
            btScalar(record.body->m_nodes.size()) /
            btScalar(positive(deformable.mass, 0.000001f));
      record.collisionRadius = collisionRadius;
      if (shapeMatchedVolume)
        record.shapeMatching =
            deformable.dof == PhPhysicsDeformableDof::Radial ? btScalar(0.9)
            : record.strainEquality
                ? btScalar(0.08)
                : std::clamp(stretch * (interpolatedVolume ? btScalar(1)
                                                           : btScalar(0.35)),
                             interpolatedVolume ? btScalar(0.08)
                                                : btScalar(0.1),
                             btScalar(0.6));
      if (shapeMatchedVolume)
        record.shapeRecovery =
            deformable.dof == PhPhysicsDeformableDof::Radial ? btScalar(0.1)
            : record.strainEquality
                ? btScalar(0.1)
                : std::clamp(
                      (interpolatedVolume ? btScalar(8) : btScalar(0.5)) *
                          stretch,
                      btScalar(0.25), btScalar(0.75));
      record.contactFriction = std::clamp(btScalar(deformable.friction.x()),
                                          btScalar(0), btScalar(1));
      record.collisionGroup = collisionGroup;
      record.collisionMask = collisionMask;
      record.volumeConstraints = std::move(volumeConstraints);
      for (const auto &pin : deformable.pins) {
        if (deformable.dof == PhPhysicsDeformableDof::Radial)
          continue;
        auto target = bodiesById.find(pin.bodyId);
        if (pin.vertex >= static_cast<uint32_t>(record.body->m_nodes.size()) ||
            target == bodiesById.end())
          continue;
        record.pins.push_back({static_cast<int>(pin.vertex), &target->second,
                               toBullet(pin.localAnchor)});
      }
      record.previousPositions.reserve(
          static_cast<size_t>(record.body->m_nodes.size()));
      for (int i = 0; i < record.body->m_nodes.size(); ++i)
        record.previousPositions.push_back(record.body->m_nodes[i].m_x);
      record.pulls = deformable.pulls;
      record.authored = deformable.vertices;
      deformablesById[deformable.deformableId] = std::move(record);
    }
  }

  void applyDeformableDamping(btScalar timestep) {
    for (auto &[_, record] : deformablesById) {
      if (!record.body->isActive())
        continue;
      if (record.vertexDampingRate > btScalar(0)) {
        const btScalar kept = btExp(-record.vertexDampingRate * timestep);
        for (int i = 0; i < record.body->m_nodes.size(); ++i)
          if (auto &node = record.body->m_nodes[i]; node.m_im > btScalar(0))
            node.m_v *= kept;
      }
      if (record.internalDampingRate <= btScalar(0))
        continue;
      const btScalar damping =
          btScalar(1) - btExp(-record.internalDampingRate * timestep);
      for (int i = 0; i < record.body->m_links.size(); ++i) {
        auto &link = record.body->m_links[i];
        auto &a = *link.m_n[0];
        auto &b = *link.m_n[1];
        const btVector3 delta = b.m_x - a.m_x;
        const btScalar length2 = delta.length2();
        const btScalar inverseMass = a.m_im + b.m_im;
        if (length2 <= SIMD_EPSILON || inverseMass <= btScalar(0))
          continue;
        const btVector3 direction = delta / btSqrt(length2);
        const btScalar relativeSpeed = (b.m_v - a.m_v).dot(direction);
        const btVector3 impulse =
            direction * (damping * relativeSpeed / inverseMass);
        a.m_v += impulse * a.m_im;
        b.m_v -= impulse * b.m_im;
      }
    }
  }

  void applyDeformableFluidDrag(btScalar timestep) {
    const btVector3 fluidVelocity = toBullet(desc.fluidVelocity);
    for (auto &[_, record] : deformablesById) {
      if (record.fluidDampingRate <= btScalar(0))
        continue;
      const btScalar retained = btExp(-record.fluidDampingRate * timestep);
      for (int i = 0; i < record.body->m_nodes.size(); ++i) {
        auto &node = record.body->m_nodes[i];
        if (node.m_im > btScalar(0))
          node.m_v = fluidVelocity + (node.m_v - fluidVelocity) * retained;
      }
    }
  }

  // Not by Bullet's own, which gives no more speed than a vertex has: a cloth
  // at rest stays there, however strong the wind.
  void applyDeformableWind(btScalar timestep) {
    if (desc.fluidDensity <= 0.0f || desc.fluidVelocity.squaredNorm() <= 0.0f)
      return;
    const btVector3 wind = toBullet(desc.fluidVelocity);
    for (auto &[_, record] : deformablesById) {
      auto &faces = record.body->m_faces;
      for (int i = 0; i < faces.size(); ++i) {
        const auto &corners = faces[i].m_n;
        const btVector3 relative =
            wind -
            (corners[0]->m_v + corners[1]->m_v + corners[2]->m_v) / btScalar(3);
        const btScalar speed = relative.length();
        if (speed <= btScalar(1e-5))
          continue;
        const btVector3 area =
            btScalar(0.5) * (corners[1]->m_x - corners[0]->m_x)
                                .cross(corners[2]->m_x - corners[0]->m_x);
        const btVector3 force = btScalar(0.5) * btScalar(desc.fluidDensity) *
                                btFabs(area.dot(relative)) * relative;
        for (auto *corner : corners) {
          btVector3 change = force * (corner->m_im * timestep / btScalar(3));
          const btScalar most = btScalar(0.25) * speed;
          if (change.length2() > most * most)
            change = change.normalized() * most;
          corner->m_v += change;
        }
      }
      if (faces.size() > 0)
        record.body->activate(true);
    }
  }

  void applyDeformablePins() {
    for (auto &[_, record] : deformablesById) {
      bool changed = false;
      for (const auto &pin : record.pins) {
        if (!pin.body || pin.vertex < 0 ||
            pin.vertex >= record.body->m_nodes.size())
          continue;
        const btTransform targetTransform =
            pin.body->body->getWorldTransform() *
            pin.body->bodyToPhysics.inverse();
        const btVector3 target = targetTransform * pin.localAnchor;
        auto &node = record.body->m_nodes[pin.vertex];
        node.m_x = target;
        node.m_q = target;
        node.m_v = pin.body->body->getVelocityInLocalPoint(
            target - pin.body->body->getCenterOfMassPosition());
        changed = true;
      }
      if (!changed)
        continue;
      record.body->activate(true);
      record.body->updateNormals();
      record.body->updateBounds();
      world->updateSingleAabb(record.body.get());
    }
  }

  void applyInterpolatedShapeMatching(btScalar timestep) {
    for (auto &[_, record] : deformablesById) {
      if (record.shapeMatching <= btScalar(0))
        continue;
      auto &body = *record.body;
      const auto &pose = body.m_pose;
      if (pose.m_pos.size() != body.m_nodes.size())
        continue;
      for (int i = 0; i < body.m_nodes.size(); ++i) {
        auto &node = body.m_nodes[i];
        if (node.m_im <= btScalar(0))
          continue;
        const btVector3 target = pose.m_rot * pose.m_pos[i] + pose.m_com;
        const btVector3 correction = record.shapeMatching * (target - node.m_x);
        node.m_x += correction;
        if (record.shapeRecovery > btScalar(0) && timestep > SIMD_EPSILON)
          node.m_v += (record.shapeRecovery / timestep) * correction;
      }
      body.updateNormals();
      body.updateBounds();
      world->updateSingleAabb(&body);
    }
  }

  void enforceLocalDeformableVolumes(btScalar timestep) {
    if (timestep <= SIMD_EPSILON)
      return;
    for (auto &[_, record] : deformablesById) {
      if (record.volumeConstraints.empty() || !record.body->isActive())
        continue;
      auto &body = *record.body;
      std::vector<btVector3> originalPositions;
      originalPositions.reserve(static_cast<size_t>(body.m_nodes.size()));
      for (int i = 0; i < body.m_nodes.size(); ++i)
        originalPositions.push_back(body.m_nodes[i].m_x);

      for (int iteration = 0; iteration < 2; ++iteration) {
        for (const auto &constraint : record.volumeConstraints) {
          auto &x0 = body.m_nodes[constraint.vertices[0]];
          auto &x1 = body.m_nodes[constraint.vertices[1]];
          auto &x2 = body.m_nodes[constraint.vertices[2]];
          auto &x3 = body.m_nodes[constraint.vertices[3]];
          const btVector3 x01 = x1.m_x - x0.m_x;
          const btVector3 x02 = x2.m_x - x0.m_x;
          const btVector3 x03 = x3.m_x - x0.m_x;
          const btScalar sixVolume = x01.cross(x02).dot(x03);
          const btScalar error = sixVolume - constraint.minimumSixVolume;
          if (error >= btScalar(0))
            continue;

          const std::array<btVector3, 4> gradient = {
              (x3.m_x - x1.m_x).cross(x2.m_x - x1.m_x), x02.cross(x03),
              x03.cross(x01), x01.cross(x02)};
          const std::array<btScalar, 4> inverseMass = {x0.m_im, x1.m_im,
                                                       x2.m_im, x3.m_im};
          btScalar denominator = 0;
          for (int i = 0; i < 4; ++i)
            denominator += inverseMass[i] * gradient[i].length2();
          if (denominator <= SIMD_EPSILON)
            continue;
          const btScalar multiplier = error / denominator;
          x0.m_x -= multiplier * inverseMass[0] * gradient[0];
          x1.m_x -= multiplier * inverseMass[1] * gradient[1];
          x2.m_x -= multiplier * inverseMass[2] * gradient[2];
          x3.m_x -= multiplier * inverseMass[3] * gradient[3];
        }
      }

      const btScalar inverseTimestep = btScalar(1) / timestep;
      for (int i = 0; i < body.m_nodes.size(); ++i)
        body.m_nodes[i].m_v +=
            (body.m_nodes[i].m_x - originalPositions[i]) * inverseTimestep;
      body.updateNormals();
      body.updateBounds();
      world->updateSingleAabb(&body);
    }
  }

  void resolvePlaneDeformableContacts(btScalar timestep) {
    for (auto &[_, rigid] : bodiesById) {
      if (rigid.planeColliders.empty())
        continue;
      for (auto &[__, deformable] : deformablesById) {
        if (!filtersCollide(rigid.collisionGroup, rigid.collisionMask,
                            deformable.collisionGroup,
                            deformable.collisionMask))
          continue;

        auto &softBody = *deformable.body;
        bool positionChanged = false;
        btVector3 supportNormal(0, 1, 0);
        int supportContacts = 0;
        for (const auto &plane : rigid.planeColliders) {
          const btTransform planeWorld =
              bodyOriginTransform(rigid) * plane.localTransform;
          const btVector3 normal =
              (planeWorld.getBasis() * btVector3(0, 1, 0)).normalized();
          const btScalar minimumDistance =
              deformable.collisionRadius + plane.margin;
          int planeContacts = 0;
          for (int i = 0; i < softBody.m_nodes.size(); ++i) {
            auto &node = softBody.m_nodes[i];
            const btScalar distance =
                (node.m_x - planeWorld.getOrigin()).dot(normal);
            if (distance >= minimumDistance)
              continue;
            node.m_x += normal * (minimumDistance - distance);
            const btScalar normalVelocity = node.m_v.dot(normal);
            if (normalVelocity < btScalar(0))
              node.m_v -= normal * normalVelocity;
            ++planeContacts;
            positionChanged = true;
            softBody.activate(true);
          }
          if (planeContacts > supportContacts) {
            supportNormal = normal;
            supportContacts = planeContacts;
          }
        }
        if (positionChanged) {
          btVector3 centerVelocity(0, 0, 0);
          btScalar totalMass = 0;
          for (int i = 0; i < softBody.m_nodes.size(); ++i) {
            const auto &node = softBody.m_nodes[i];
            if (node.m_im <= btScalar(0))
              continue;
            const btScalar mass = btScalar(1) / node.m_im;
            centerVelocity += node.m_v * mass;
            totalMass += mass;
          }
          if (totalMass > SIMD_EPSILON) {
            centerVelocity /= totalMass;
            const btVector3 tangentVelocity =
                centerVelocity -
                supportNormal * centerVelocity.dot(supportNormal);
            const btScalar tangentSpeed = tangentVelocity.length();
            if (deformable.dimension == 3 && tangentSpeed > SIMD_EPSILON) {
              const btScalar normalAcceleration = std::max(
                  btScalar(0), -toBullet(desc.gravity).dot(supportNormal));
              const btScalar frictionSpeed =
                  deformable.contactFriction * normalAcceleration * timestep;
              centerVelocity -=
                  tangentVelocity *
                  std::min(btScalar(1), frictionSpeed / tangentSpeed);
            }
            const btScalar retainedRelativeVelocity =
                btExp(-btScalar(20) * deformable.contactFriction * timestep);
            for (int i = 0; i < softBody.m_nodes.size(); ++i) {
              auto &node = softBody.m_nodes[i];
              node.m_v = centerVelocity +
                         (node.m_v - centerVelocity) * retainedRelativeVelocity;
            }
          }
          softBody.updateNormals();
          softBody.updateBounds();
          world->updateSingleAabb(&softBody);
        }
      }
    }
  }

  // The triangle of a mesh a node touches, if it touches one: the nearest
  // within reach, or one it passed through since the step began.
  struct NodeMeshContact final : btTriangleCallback {
    NodeMeshContact(const btVector3 &position, const btVector3 &previous,
                    btScalar reach)
        : position(position), previous(previous), reach(reach) {}

    void processTriangle(btVector3 *triangle, int, int) override {
      const std::array<btVector3, 3> vertices{triangle[0], triangle[1],
                                              triangle[2]};
      btVector3 weights;
      if (!closestTriangleBarycentric(position, vertices, weights))
        return;
      const btVector3 closest = vertices[0] * weights.x() +
                                vertices[1] * weights.y() +
                                vertices[2] * weights.z();
      const btVector3 faceNormal = (vertices[1] - vertices[0])
                                       .cross(vertices[2] - vertices[0])
                                       .normalized();
      const btVector3 offset = position - closest;
      const btScalar distance = offset.length();
      const bool behind = offset.dot(faceNormal) < btScalar(0);
      const bool crossed =
          behind && (previous - vertices[0]).dot(faceNormal) >= btScalar(0) &&
          weights.x() > 0 && weights.y() > 0 && weights.z() > 0;
      if ((distance >= reach && !crossed) || (found && distance >= nearest))
        return;
      found = true;
      nearest = distance;
      point = closest;
      // From behind, the way out is through the face.
      normal =
          behind || distance <= SIMD_EPSILON ? faceNormal : offset / distance;
    }

    btVector3 position;
    btVector3 previous;
    btScalar reach;
    bool found = false;
    btScalar nearest = 0;
    btVector3 point{0, 0, 0};
    btVector3 normal{0, 1, 0};
  };

  // A deformable against static triangle meshes: each node is kept its radius
  // off the surface, loses the velocity carrying it in, and is slowed along
  // the surface by friction against how hard it was pressed.
  void resolveMeshDeformableContacts(btScalar timestep) {
    for (auto &[_, rigid] : bodiesById) {
      if (rigid.meshColliders.empty())
        continue;
      for (auto &[__, deformable] : deformablesById) {
        if (!filtersCollide(rigid.collisionGroup, rigid.collisionMask,
                            deformable.collisionGroup,
                            deformable.collisionMask))
          continue;
        auto &softBody = *deformable.body;
        const bool hasPrevious = deformable.previousPositions.size() ==
                                 static_cast<size_t>(softBody.m_nodes.size());
        bool positionChanged = false;
        for (const auto &mesh : rigid.meshColliders) {
          const btTransform meshWorld =
              rigid.body->getWorldTransform() * mesh.localTransform;
          const btTransform worldToMesh = meshWorld.inverse();
          const btScalar reach =
              deformable.collisionRadius + mesh.shape->getMargin();
          const btVector3 pad(reach, reach, reach);
          for (int i = 0; i < softBody.m_nodes.size(); ++i) {
            auto &node = softBody.m_nodes[i];
            if (node.m_im <= btScalar(0))
              continue;
            const btVector3 position = worldToMesh * node.m_x;
            const btVector3 previous =
                hasPrevious
                    ? worldToMesh *
                          deformable.previousPositions[static_cast<size_t>(i)]
                    : position;
            btVector3 minimum = position;
            btVector3 maximum = position;
            minimum.setMin(previous);
            maximum.setMax(previous);
            NodeMeshContact contact(position, previous, reach);
            mesh.shape->processAllTriangles(&contact, minimum - pad,
                                            maximum + pad);
            if (!contact.found)
              continue;
            const btVector3 normal = meshWorld.getBasis() * contact.normal;
            const btVector3 target =
                meshWorld * (contact.point + contact.normal * reach);
            const btScalar depth = (target - node.m_x).dot(normal);
            if (depth <= btScalar(0))
              continue;
            node.m_x += normal * depth;
            btScalar pressed = depth / timestep;
            const btScalar normalVelocity = node.m_v.dot(normal);
            if (normalVelocity < btScalar(0)) {
              node.m_v -= normal * normalVelocity;
              pressed -= normalVelocity;
            }
            const btVector3 tangentVelocity =
                node.m_v - normal * node.m_v.dot(normal);
            const btScalar tangentSpeed = tangentVelocity.length();
            if (tangentSpeed > SIMD_EPSILON)
              node.m_v -= tangentVelocity *
                          std::min(btScalar(1), deformable.contactFriction *
                                                    pressed / tangentSpeed);
            positionChanged = true;
          }
        }
        if (positionChanged) {
          softBody.activate(true);
          softBody.updateNormals();
          softBody.updateBounds();
          world->updateSingleAabb(&softBody);
        }
      }
    }
  }

  static btTransform bodyOriginTransform(const BodyRecord &record) {
    return record.body->getWorldTransform() * record.bodyToPhysics.inverse();
  }

  bool filtersCollide(short groupA, short maskA, short groupB,
                      short maskB) const {
    const bool aAcceptsB = (groupA & maskB) != 0;
    const bool bAcceptsA = (groupB & maskA) != 0;
    return desc.collisionFilterMode == PhPhysicsCollisionFilterMode::Either
               ? aAcceptsB || bAcceptsA
               : aAcceptsB && bAcceptsA;
  }

  void captureDeformableContactState() {
    for (auto &[_, record] : bodiesById) {
      const btTransform transform = bodyOriginTransform(record);
      for (auto &sphere : record.sphereColliders)
        sphere.previousWorldCenter = transform * sphere.localCenter;
      for (auto &capsule : record.capsuleColliders)
        capsule.previousWorldTransform = transform * capsule.localTransform;
      for (auto &box : record.boxColliders)
        box.previousWorldTransform = transform * box.localTransform;
    }
    for (auto &[_, record] : deformablesById) {
      record.previousPositions.resize(
          static_cast<size_t>(record.body->m_nodes.size()));
      for (int i = 0; i < record.body->m_nodes.size(); ++i)
        record.previousPositions[static_cast<size_t>(i)] =
            record.body->m_nodes[i].m_x;
    }
  }

  static bool overlapsSweptTriangle(
      const btVector3 &previousCenter, const btVector3 &center,
      const std::array<btVector3, 3> &previousVertices,
      const std::array<btVector3, 3> &vertices, btScalar radius) {
    for (int axis = 0; axis < 3; ++axis) {
      const btScalar sphereMinimum =
          std::min(previousCenter[axis], center[axis]) - radius;
      const btScalar sphereMaximum =
          std::max(previousCenter[axis], center[axis]) + radius;
      btScalar triangleMinimum =
          std::min(previousVertices[0][axis], vertices[0][axis]);
      btScalar triangleMaximum =
          std::max(previousVertices[0][axis], vertices[0][axis]);
      for (int vertex = 1; vertex < 3; ++vertex) {
        triangleMinimum =
            std::min({triangleMinimum, previousVertices[vertex][axis],
                      vertices[vertex][axis]});
        triangleMaximum =
            std::max({triangleMaximum, previousVertices[vertex][axis],
                      vertices[vertex][axis]});
      }
      if (sphereMaximum < triangleMinimum || sphereMinimum > triangleMaximum)
        return false;
    }
    return true;
  }

  static bool
  closestTriangleBarycentric(const btVector3 &point,
                             const std::array<btVector3, 3> &vertices,
                             btVector3 &weights) {
    const btVector3 ab = vertices[1] - vertices[0];
    const btVector3 ac = vertices[2] - vertices[0];
    if (ab.cross(ac).length2() <= SIMD_EPSILON)
      return false;

    const btVector3 ap = point - vertices[0];
    const btScalar d1 = ab.dot(ap);
    const btScalar d2 = ac.dot(ap);
    if (d1 <= btScalar(0) && d2 <= btScalar(0)) {
      weights = {1, 0, 0};
      return true;
    }

    const btVector3 bp = point - vertices[1];
    const btScalar d3 = ab.dot(bp);
    const btScalar d4 = ac.dot(bp);
    if (d3 >= btScalar(0) && d4 <= d3) {
      weights = {0, 1, 0};
      return true;
    }

    const btScalar vc = d1 * d4 - d3 * d2;
    if (vc <= btScalar(0) && d1 >= btScalar(0) && d3 <= btScalar(0)) {
      const btScalar weight = d1 / (d1 - d3);
      weights = {btScalar(1) - weight, weight, 0};
      return true;
    }

    const btVector3 cp = point - vertices[2];
    const btScalar d5 = ab.dot(cp);
    const btScalar d6 = ac.dot(cp);
    if (d6 >= btScalar(0) && d5 <= d6) {
      weights = {0, 0, 1};
      return true;
    }

    const btScalar vb = d5 * d2 - d1 * d6;
    if (vb <= btScalar(0) && d2 >= btScalar(0) && d6 <= btScalar(0)) {
      const btScalar weight = d2 / (d2 - d6);
      weights = {btScalar(1) - weight, 0, weight};
      return true;
    }

    const btScalar va = d3 * d6 - d5 * d4;
    if (va <= btScalar(0) && d4 - d3 >= btScalar(0) && d5 - d6 >= btScalar(0)) {
      const btScalar weight = (d4 - d3) / ((d4 - d3) + (d5 - d6));
      weights = {0, btScalar(1) - weight, weight};
      return true;
    }

    const btScalar denominator = btScalar(1) / (va + vb + vc);
    const btScalar weight1 = vb * denominator;
    const btScalar weight2 = vc * denominator;
    weights = {btScalar(1) - weight1 - weight2, weight1, weight2};
    return true;
  }

  static std::pair<btScalar, btScalar>
  closestSegmentParameters(const btVector3 &a0, const btVector3 &a1,
                           const btVector3 &b0, const btVector3 &b1) {
    const btVector3 a = a1 - a0;
    const btVector3 b = b1 - b0;
    const btVector3 offset = a0 - b0;
    const btScalar aa = a.dot(a);
    const btScalar bb = b.dot(b);
    const btScalar ab = a.dot(b);
    const btScalar ao = a.dot(offset);
    const btScalar bo = b.dot(offset);
    btScalar first = 0;
    btScalar second = 0;
    if (aa <= SIMD_EPSILON) {
      second = bb > SIMD_EPSILON ? std::clamp(bo / bb, btScalar(0), btScalar(1))
                                 : btScalar(0);
    } else if (bb <= SIMD_EPSILON) {
      first = std::clamp(-ao / aa, btScalar(0), btScalar(1));
    } else {
      const btScalar denominator = aa * bb - ab * ab;
      if (btFabs(denominator) > SIMD_EPSILON)
        first = std::clamp((ab * bo - ao * bb) / denominator, btScalar(0),
                           btScalar(1));
      second = (ab * first + bo) / bb;
      if (second < btScalar(0)) {
        second = 0;
        first = std::clamp(-ao / aa, btScalar(0), btScalar(1));
      } else if (second > btScalar(1)) {
        second = 1;
        first = std::clamp((ab - ao) / aa, btScalar(0), btScalar(1));
      }
    }
    return {first, second};
  }

  static bool closestSegmentTriangle(
      const btVector3 &segmentStart, const btVector3 &segmentEnd,
      const std::array<btVector3, 3> &vertices, btScalar &segmentFraction,
      btVector3 &weights, btVector3 &segmentPoint, btVector3 &trianglePoint) {
    btScalar bestDistance2 = BT_LARGE_FLOAT;
    const auto consider = [&](btScalar fraction,
                              const btVector3 &candidateWeights) {
      const btVector3 candidateSegment =
          segmentStart + fraction * (segmentEnd - segmentStart);
      const btVector3 candidateTriangle = vertices[0] * candidateWeights.x() +
                                          vertices[1] * candidateWeights.y() +
                                          vertices[2] * candidateWeights.z();
      const btScalar distance2 =
          (candidateSegment - candidateTriangle).length2();
      if (distance2 >= bestDistance2)
        return;
      bestDistance2 = distance2;
      segmentFraction = fraction;
      weights = candidateWeights;
      segmentPoint = candidateSegment;
      trianglePoint = candidateTriangle;
    };

    for (int endpoint = 0; endpoint < 2; ++endpoint) {
      const btVector3 point = endpoint == 0 ? segmentStart : segmentEnd;
      btVector3 candidateWeights;
      if (closestTriangleBarycentric(point, vertices, candidateWeights))
        consider(static_cast<btScalar>(endpoint), candidateWeights);
    }

    for (int edge = 0; edge < 3; ++edge) {
      const int next = (edge + 1) % 3;
      const auto [capsuleFraction, edgeFraction] = closestSegmentParameters(
          segmentStart, segmentEnd, vertices[edge], vertices[next]);
      btVector3 candidateWeights(0, 0, 0);
      candidateWeights[edge] = btScalar(1) - edgeFraction;
      candidateWeights[next] = edgeFraction;
      consider(capsuleFraction, candidateWeights);
    }

    const btVector3 triangleNormal =
        (vertices[1] - vertices[0]).cross(vertices[2] - vertices[0]);
    const btVector3 segment = segmentEnd - segmentStart;
    const btScalar denominator = triangleNormal.dot(segment);
    if (triangleNormal.length2() > SIMD_EPSILON &&
        btFabs(denominator) > SIMD_EPSILON) {
      const btScalar fraction =
          triangleNormal.dot(vertices[0] - segmentStart) / denominator;
      if (fraction >= btScalar(0) && fraction <= btScalar(1)) {
        const btVector3 point = segmentStart + fraction * segment;
        btVector3 candidateWeights;
        if (closestTriangleBarycentric(point, vertices, candidateWeights)) {
          const btVector3 closest = vertices[0] * candidateWeights.x() +
                                    vertices[1] * candidateWeights.y() +
                                    vertices[2] * candidateWeights.z();
          if ((point - closest).length2() <= btScalar(1e-10))
            consider(fraction, candidateWeights);
        }
      }
    }
    return bestDistance2 < BT_LARGE_FLOAT;
  }

  void resolveSphereDeformableContacts() {
    constexpr int positionIterations = 1;
    constexpr btScalar correctionFraction = btScalar(0.8);
    for (int iteration = 0; iteration < positionIterations; ++iteration) {
      for (auto &[_, rigid] : bodiesById) {
        if (rigid.sphereColliders.empty())
          continue;
        bool rigidPositionChanged = false;
        for (auto &[__, deformable] : deformablesById) {
          if (!filtersCollide(rigid.collisionGroup, rigid.collisionMask,
                              deformable.collisionGroup,
                              deformable.collisionMask) ||
              deformable.previousPositions.size() !=
                  static_cast<size_t>(deformable.body->m_nodes.size()))
            continue;

          auto &softBody = *deformable.body;
          bool softPositionChanged = false;
          for (auto &sphere : rigid.sphereColliders) {
            btVector3 center = bodyOriginTransform(rigid) * sphere.localCenter;
            const btScalar contactRadius =
                sphere.radius + deformable.collisionRadius;
            for (int faceIndex = 0; faceIndex < softBody.m_faces.size();
                 ++faceIndex) {
              auto &face = softBody.m_faces[faceIndex];
              std::array<btVector3, 3> vertices{};
              std::array<btVector3, 3> previousVertices{};
              bool valid = true;
              for (int vertex = 0; vertex < 3; ++vertex) {
                const ptrdiff_t nodeIndex =
                    face.m_n[vertex] - &softBody.m_nodes[0];
                if (nodeIndex < 0 || nodeIndex >= softBody.m_nodes.size()) {
                  valid = false;
                  break;
                }
                vertices[vertex] = face.m_n[vertex]->m_x;
                previousVertices[vertex] =
                    deformable
                        .previousPositions[static_cast<size_t>(nodeIndex)];
              }
              if (!valid || !overlapsSweptTriangle(sphere.previousWorldCenter,
                                                   center, previousVertices,
                                                   vertices, contactRadius))
                continue;

              btVector3 weights;
              btVector3 previousWeights;
              if (!closestTriangleBarycentric(center, vertices, weights) ||
                  !closestTriangleBarycentric(sphere.previousWorldCenter,
                                              previousVertices,
                                              previousWeights))
                continue;
              const btVector3 closest = vertices[0] * weights.x() +
                                        vertices[1] * weights.y() +
                                        vertices[2] * weights.z();
              const btVector3 previousClosest =
                  previousVertices[0] * previousWeights.x() +
                  previousVertices[1] * previousWeights.y() +
                  previousVertices[2] * previousWeights.z();
              const btVector3 delta = center - closest;
              const btVector3 previousDelta =
                  sphere.previousWorldCenter - previousClosest;
              if (delta.length2() <= SIMD_EPSILON)
                continue;
              btVector3 normal = delta.normalized();
              if (previousDelta.length2() > SIMD_EPSILON &&
                  normal.dot(previousDelta) < btScalar(0))
                normal = -normal;

              const btScalar separation = delta.dot(normal);
              if (separation >= contactRadius || separation <= -contactRadius)
                continue;

              weights.setX(std::max(btScalar(0), weights.x()));
              weights.setY(std::max(btScalar(0), weights.y()));
              weights.setZ(std::max(btScalar(0), weights.z()));
              weights /= weights.x() + weights.y() + weights.z();
              const btScalar rawFaceInverseMass =
                  weights.x() * weights.x() * face.m_n[0]->m_im +
                  weights.y() * weights.y() * face.m_n[1]->m_im +
                  weights.z() * weights.z() * face.m_n[2]->m_im;
              const btScalar rigidInverseMass = rigid.body->getInvMass();
              const btScalar faceInverseMass =
                  deformable.stiffPinnedSurface && rigidInverseMass > 0
                      ? std::min(rawFaceInverseMass,
                                 btScalar(2) * rigidInverseMass)
                      : rawFaceInverseMass;
              const btScalar softResponseScale =
                  rawFaceInverseMass > SIMD_EPSILON
                      ? faceInverseMass / rawFaceInverseMass
                      : btScalar(0);
              const btScalar totalInverseMass =
                  rigidInverseMass + faceInverseMass;
              if (totalInverseMass <= SIMD_EPSILON)
                continue;

              const btScalar correction =
                  correctionFraction * (contactRadius - separation);
              if (rigidInverseMass > btScalar(0)) {
                btTransform transform = rigid.body->getWorldTransform();
                transform.getOrigin() +=
                    normal * (correction * rigidInverseMass / totalInverseMass);
                rigid.body->setWorldTransform(transform);
                rigid.body->setInterpolationWorldTransform(transform);
                if (rigid.body->getMotionState())
                  rigid.body->getMotionState()->setWorldTransform(transform);
                rigidPositionChanged = true;
              }
              if (faceInverseMass > btScalar(0)) {
                for (int vertex = 0; vertex < 3; ++vertex) {
                  face.m_n[vertex]->m_x -=
                      normal *
                      (correction * weights[vertex] * face.m_n[vertex]->m_im *
                       softResponseScale / totalInverseMass);
                }
                softPositionChanged = true;
              }

              center = bodyOriginTransform(rigid) * sphere.localCenter;
              const btVector3 facePoint = face.m_n[0]->m_x * weights.x() +
                                          face.m_n[1]->m_x * weights.y() +
                                          face.m_n[2]->m_x * weights.z();
              const btVector3 faceVelocity = face.m_n[0]->m_v * weights.x() +
                                             face.m_n[1]->m_v * weights.y() +
                                             face.m_n[2]->m_v * weights.z();
              const btVector3 rigidVelocity =
                  rigid.body->getVelocityInLocalPoint(
                      facePoint - rigid.body->getWorldTransform().getOrigin());
              const btScalar relativeNormalVelocity =
                  (rigidVelocity - faceVelocity).dot(normal);
              if (relativeNormalVelocity < btScalar(0)) {
                const btScalar rigidImpulseDenominator =
                    rigid.body->computeImpulseDenominator(facePoint, normal);
                const btScalar impulseDenominator =
                    rigidImpulseDenominator + faceInverseMass;
                if (impulseDenominator > SIMD_EPSILON) {
                  const btScalar impulseMagnitude =
                      -relativeNormalVelocity / impulseDenominator;
                  const btVector3 impulse = normal * impulseMagnitude;
                  rigid.body->applyImpulse(
                      impulse,
                      facePoint - rigid.body->getWorldTransform().getOrigin());
                  for (int vertex = 0; vertex < 3; ++vertex)
                    face.m_n[vertex]->m_v -=
                        impulse * (weights[vertex] * face.m_n[vertex]->m_im *
                                   softResponseScale);
                }
              }
              rigid.body->activate(true);
              softBody.activate(true);
            }
          }
          if (softPositionChanged) {
            softBody.updateNormals();
            softBody.updateBounds();
            world->updateSingleAabb(&softBody);
          }
        }
        if (rigidPositionChanged)
          world->updateSingleAabb(rigid.body.get());
      }
    }
  }

  void resolveCapsuleFaceDeformableContacts(bool resolveVelocity = true) {
    constexpr btScalar correctionFraction = btScalar(0.8);
    for (auto &[_, rigid] : bodiesById) {
      if (rigid.capsuleColliders.empty())
        continue;
      bool rigidPositionChanged = false;
      for (auto &[__, deformable] : deformablesById) {
        if (!deformable.stiffPinnedSurface ||
            !filtersCollide(rigid.collisionGroup, rigid.collisionMask,
                            deformable.collisionGroup,
                            deformable.collisionMask) ||
            deformable.previousPositions.size() !=
                static_cast<size_t>(deformable.body->m_nodes.size()))
          continue;

        auto &softBody = *deformable.body;
        bool softPositionChanged = false;
        for (const auto &capsule : rigid.capsuleColliders) {
          btTransform capsuleWorld =
              bodyOriginTransform(rigid) * capsule.localTransform;
          btVector3 axis =
              (capsuleWorld.getBasis() * btVector3(0, 1, 0)).normalized();
          btVector3 segmentStart =
              capsuleWorld.getOrigin() - axis * capsule.halfSegment;
          btVector3 segmentEnd =
              capsuleWorld.getOrigin() + axis * capsule.halfSegment;
          const btVector3 previousAxis =
              (capsule.previousWorldTransform.getBasis() * btVector3(0, 1, 0))
                  .normalized();
          const btVector3 previousSegmentStart =
              capsule.previousWorldTransform.getOrigin() -
              previousAxis * capsule.halfSegment;
          const btVector3 previousSegmentEnd =
              capsule.previousWorldTransform.getOrigin() +
              previousAxis * capsule.halfSegment;
          const btScalar contactRadius =
              capsule.radius + deformable.collisionRadius;

          for (int faceIndex = 0; faceIndex < softBody.m_faces.size();
               ++faceIndex) {
            auto &face = softBody.m_faces[faceIndex];
            const std::array<btVector3, 3> vertices{
                face.m_n[0]->m_x, face.m_n[1]->m_x, face.m_n[2]->m_x};
            std::array<btVector3, 3> previousVertices;
            bool validPrevious = true;
            for (int vertex = 0; vertex < 3; ++vertex) {
              const ptrdiff_t nodeIndex =
                  face.m_n[vertex] - &softBody.m_nodes[0];
              if (nodeIndex < 0 || nodeIndex >= softBody.m_nodes.size()) {
                validPrevious = false;
                break;
              }
              previousVertices[vertex] =
                  deformable.previousPositions[static_cast<size_t>(nodeIndex)];
            }
            if (!validPrevious)
              continue;
            bool overlaps = true;
            for (int coordinate = 0; coordinate < 3; ++coordinate) {
              const btScalar capsuleMinimum =
                  std::min(segmentStart[coordinate], segmentEnd[coordinate]) -
                  contactRadius;
              const btScalar capsuleMaximum =
                  std::max(segmentStart[coordinate], segmentEnd[coordinate]) +
                  contactRadius;
              const btScalar faceMinimum =
                  std::min({vertices[0][coordinate], vertices[1][coordinate],
                            vertices[2][coordinate]});
              const btScalar faceMaximum =
                  std::max({vertices[0][coordinate], vertices[1][coordinate],
                            vertices[2][coordinate]});
              if (capsuleMaximum < faceMinimum ||
                  capsuleMinimum > faceMaximum) {
                overlaps = false;
                break;
              }
            }
            if (!overlaps)
              continue;
            btScalar segmentFraction = 0;
            btVector3 weights;
            btVector3 segmentPoint;
            btVector3 facePoint;
            if (!closestSegmentTriangle(segmentStart, segmentEnd, vertices,
                                        segmentFraction, weights, segmentPoint,
                                        facePoint))
              continue;
            btVector3 delta = segmentPoint - facePoint;
            const btScalar distance2 = delta.length2();
            if (distance2 >= contactRadius * contactRadius)
              continue;

            btVector3 normal = (vertices[1] - vertices[0])
                                   .cross(vertices[2] - vertices[0])
                                   .normalized();
            btScalar previousFraction = 0;
            btVector3 previousWeights;
            btVector3 previousSegmentPoint;
            btVector3 previousFacePoint;
            const bool hasPreviousClosest = closestSegmentTriangle(
                previousSegmentStart, previousSegmentEnd, previousVertices,
                previousFraction, previousWeights, previousSegmentPoint,
                previousFacePoint);
            const btVector3 initialFaceVelocity =
                face.m_n[0]->m_v * weights.x() +
                face.m_n[1]->m_v * weights.y() + face.m_n[2]->m_v * weights.z();
            const btVector3 initialRigidVelocity =
                rigid.body->getVelocityInLocalPoint(
                    facePoint - rigid.body->getWorldTransform().getOrigin());
            const btVector3 initialRelativeVelocity =
                initialRigidVelocity - initialFaceVelocity;
            const btScalar normalSpeed = initialRelativeVelocity.dot(normal);
            const btScalar previousSide =
                hasPreviousClosest
                    ? (previousSegmentPoint - previousFacePoint).dot(normal)
                    : btScalar(0);
            if (previousSide < -SIMD_EPSILON ||
                (btFabs(previousSide) <= SIMD_EPSILON &&
                 normalSpeed > btScalar(0)))
              normal = -normal;

            const btScalar rawFaceInverseMass =
                weights.x() * weights.x() * face.m_n[0]->m_im +
                weights.y() * weights.y() * face.m_n[1]->m_im +
                weights.z() * weights.z() * face.m_n[2]->m_im;
            const btScalar rigidInverseMass = rigid.body->getInvMass();
            const btScalar faceInverseMass =
                deformable.stiffPinnedSurface && rigidInverseMass > 0
                    ? std::min(rawFaceInverseMass,
                               btScalar(2) * rigidInverseMass)
                    : rawFaceInverseMass;
            const btScalar softResponseScale =
                rawFaceInverseMass > SIMD_EPSILON
                    ? faceInverseMass / rawFaceInverseMass
                    : btScalar(0);
            const btScalar totalInverseMass =
                rigidInverseMass + faceInverseMass;
            if (totalInverseMass <= SIMD_EPSILON)
              continue;

            const btScalar correction = std::min(
                contactRadius,
                correctionFraction * (contactRadius - delta.dot(normal)));
            const btVector3 rigidCorrection =
                normal * (correction * rigidInverseMass / totalInverseMass);
            if (rigidInverseMass > btScalar(0)) {
              btTransform transform = rigid.body->getWorldTransform();
              transform.getOrigin() += rigidCorrection;
              rigid.body->setWorldTransform(transform);
              rigid.body->setInterpolationWorldTransform(transform);
              if (rigid.body->getMotionState())
                rigid.body->getMotionState()->setWorldTransform(transform);
              rigidPositionChanged = true;
              segmentStart += rigidCorrection;
              segmentEnd += rigidCorrection;
              segmentPoint += rigidCorrection;
            }
            if (faceInverseMass > btScalar(0)) {
              for (int vertex = 0; vertex < 3; ++vertex)
                face.m_n[vertex]->m_x -=
                    normal *
                    (correction * weights[vertex] * face.m_n[vertex]->m_im *
                     softResponseScale / totalInverseMass);
              softPositionChanged = true;
            }

            if (resolveVelocity) {
              facePoint = face.m_n[0]->m_x * weights.x() +
                          face.m_n[1]->m_x * weights.y() +
                          face.m_n[2]->m_x * weights.z();
              const btVector3 faceVelocity = face.m_n[0]->m_v * weights.x() +
                                             face.m_n[1]->m_v * weights.y() +
                                             face.m_n[2]->m_v * weights.z();
              const btVector3 rigidVelocity =
                  rigid.body->getVelocityInLocalPoint(
                      facePoint - rigid.body->getWorldTransform().getOrigin());
              const btScalar relativeNormalVelocity =
                  (rigidVelocity - faceVelocity).dot(normal);
              if (relativeNormalVelocity < btScalar(0)) {
                const btScalar rigidDenominator =
                    rigid.body->computeImpulseDenominator(facePoint, normal);
                const btScalar denominator = rigidDenominator + faceInverseMass;
                if (denominator > SIMD_EPSILON) {
                  const btVector3 impulse =
                      normal * (-relativeNormalVelocity / denominator);
                  rigid.body->applyImpulse(
                      impulse,
                      facePoint - rigid.body->getWorldTransform().getOrigin());
                  for (int vertex = 0; vertex < 3; ++vertex)
                    face.m_n[vertex]->m_v -=
                        impulse * (weights[vertex] * face.m_n[vertex]->m_im *
                                   softResponseScale);
                }
              }
            }
            rigid.body->activate(true);
            softBody.activate(true);
          }
        }
        if (softPositionChanged) {
          softBody.updateNormals();
          softBody.updateBounds();
          world->updateSingleAabb(&softBody);
        }
      }
      if (rigidPositionChanged)
        world->updateSingleAabb(rigid.body.get());
    }
  }

  void resolveCapsuleDeformableContacts(btScalar timestep,
                                        bool resolveVelocity = true) {
    for (auto &[_, rigid] : bodiesById) {
      if (rigid.capsuleColliders.empty())
        continue;
      for (auto &[__, deformable] : deformablesById) {
        if (!filtersCollide(rigid.collisionGroup, rigid.collisionMask,
                            deformable.collisionGroup,
                            deformable.collisionMask))
          continue;

        auto &softBody = *deformable.body;
        bool positionChanged = false;
        for (const auto &capsule : rigid.capsuleColliders) {
          const btTransform capsuleWorld =
              bodyOriginTransform(rigid) * capsule.localTransform;
          const btVector3 axis =
              (capsuleWorld.getBasis() * btVector3(0, 1, 0)).normalized();
          const btVector3 segmentStart =
              capsuleWorld.getOrigin() - axis * capsule.halfSegment;
          const btVector3 segmentEnd =
              capsuleWorld.getOrigin() + axis * capsule.halfSegment;
          const btVector3 segment = segmentEnd - segmentStart;
          const btScalar segmentLength2 = segment.length2();
          const btScalar contactRadius =
              capsule.radius + deformable.collisionRadius;
          // A few contact nodes may support the whole soft body.
          int contactCount = 0;
          for (int i = 0; i < softBody.m_nodes.size(); ++i) {
            const auto &node = softBody.m_nodes[i];
            btScalar fraction = 0;
            if (segmentLength2 > SIMD_EPSILON)
              fraction = std::clamp((node.m_x - segmentStart).dot(segment) /
                                        segmentLength2,
                                    btScalar(0), btScalar(1));
            const btVector3 closest = segmentStart + fraction * segment;
            if ((node.m_x - closest).length2() < contactRadius * contactRadius)
              ++contactCount;
          }
          const btScalar supportedMass =
              contactCount > 0
                  ? softBody.getTotalMass() / btScalar(contactCount)
                  : btScalar(0);

          for (int i = 0; i < softBody.m_nodes.size(); ++i) {
            auto &node = softBody.m_nodes[i];
            btScalar fraction = 0;
            if (segmentLength2 > SIMD_EPSILON)
              fraction = std::clamp((node.m_x - segmentStart).dot(segment) /
                                        segmentLength2,
                                    btScalar(0), btScalar(1));
            const btVector3 closest = segmentStart + fraction * segment;
            btVector3 delta = node.m_x - closest;
            const btScalar distance2 = delta.length2();
            if (distance2 >= contactRadius * contactRadius)
              continue;

            btScalar distance = btSqrt(distance2);
            const btScalar penetration = contactRadius - distance;
            btVector3 normal;
            if (distance > SIMD_EPSILON) {
              normal = delta / distance;
            } else {
              normal =
                  (capsuleWorld.getBasis() * btVector3(1, 0, 0)).normalized();
              distance = 0;
            }
            node.m_x += normal * penetration;
            positionChanged = true;
            if (!resolveVelocity) {
              rigid.body->activate(true);
              softBody.activate(true);
              continue;
            }
            const btScalar friction = std::clamp(deformable.contactFriction *
                                                     rigid.body->getFriction(),
                                                 btScalar(0), btScalar(1));
            // Prevent constraint corrections from creeping a stiff surface
            // down a rounded obstacle.
            if (friction > btScalar(0) &&
                deformable.previousPositions.size() ==
                    static_cast<size_t>(softBody.m_nodes.size())) {
              const btVector3 previousAxis =
                  (capsule.previousWorldTransform.getBasis() *
                   btVector3(0, 1, 0))
                      .normalized();
              const btVector3 previousSegmentStart =
                  capsule.previousWorldTransform.getOrigin() -
                  previousAxis * capsule.halfSegment;
              const btVector3 previousSegmentEnd =
                  capsule.previousWorldTransform.getOrigin() +
                  previousAxis * capsule.halfSegment;
              const btVector3 previousSegment =
                  previousSegmentEnd - previousSegmentStart;
              const btScalar previousSegmentLength2 = previousSegment.length2();
              const btVector3 previousPosition =
                  deformable.previousPositions[static_cast<size_t>(i)];
              btScalar previousFraction = 0;
              if (previousSegmentLength2 > SIMD_EPSILON)
                previousFraction =
                    std::clamp((previousPosition - previousSegmentStart)
                                       .dot(previousSegment) /
                                   previousSegmentLength2,
                               btScalar(0), btScalar(1));
              const btVector3 previousClosest =
                  previousSegmentStart + previousFraction * previousSegment;
              const btVector3 relativeDisplacement =
                  (node.m_x - closest) - (previousPosition - previousClosest);
              const btVector3 tangentDisplacement =
                  relativeDisplacement -
                  normal * relativeDisplacement.dot(normal);
              const btScalar tangentDistance = tangentDisplacement.length();
              if (tangentDistance > SIMD_EPSILON) {
                const btScalar correction =
                    std::min(tangentDistance, friction * penetration);
                node.m_x -=
                    tangentDisplacement * (correction / tangentDistance);
              }
            }
            const btVector3 rigidVelocity = rigid.body->getVelocityInLocalPoint(
                node.m_x - rigid.body->getWorldTransform().getOrigin());
            const btVector3 relativeVelocity = node.m_v - rigidVelocity;
            const btScalar relativeNormalVelocity =
                relativeVelocity.dot(normal);
            btScalar normalImpulse = 0;
            const btScalar normalDenominator =
                node.m_im +
                rigid.body->computeImpulseDenominator(node.m_x, normal);
            if (relativeNormalVelocity < btScalar(0)) {
              if (normalDenominator > SIMD_EPSILON) {
                normalImpulse = -relativeNormalVelocity / normalDenominator;
                const btVector3 impulse = normal * normalImpulse;
                node.m_v += impulse * node.m_im;
                rigid.body->applyImpulse(
                    -impulse,
                    node.m_x - rigid.body->getWorldTransform().getOrigin());
              }
            }
            const btVector3 tangent =
                relativeVelocity - normal * relativeNormalVelocity;
            const btScalar tangentSpeed = tangent.length();
            if (tangentSpeed > SIMD_EPSILON) {
              const btVector3 tangentDirection = tangent / tangentSpeed;
              const btScalar tangentDenominator =
                  node.m_im + rigid.body->computeImpulseDenominator(
                                  node.m_x, tangentDirection);
              if (tangentDenominator > SIMD_EPSILON) {
                btScalar supportImpulse = 0;
                if (supportedMass > btScalar(0)) {
                  const btScalar normalAcceleration = std::max(
                      btScalar(0), -toBullet(desc.gravity).dot(normal));
                  supportImpulse =
                      normalAcceleration * timestep * supportedMass;
                }
                const btScalar frictionImpulse =
                    std::min(tangentSpeed / tangentDenominator,
                             friction * (normalImpulse + supportImpulse));
                const btVector3 impulse = -tangentDirection * frictionImpulse;
                node.m_v += impulse * node.m_im;
                rigid.body->applyImpulse(
                    -impulse,
                    node.m_x - rigid.body->getWorldTransform().getOrigin());
              }
            }
            rigid.body->activate(true);
            softBody.activate(true);
          }
        }
        if (positionChanged) {
          softBody.updateNormals();
          softBody.updateBounds();
          world->updateSingleAabb(&softBody);
        }
      }
    }
  }

  void stabilizeClosedCableLoops() {
    if (toBullet(desc.gravity).length2() > SIMD_EPSILON)
      return;
    for (auto &[_, deformable] : deformablesById) {
      if (deformable.dimension != 1 || !deformable.pins.empty())
        continue;
      auto &softBody = *deformable.body;
      if (softBody.m_nodes.size() < 3 ||
          softBody.m_links.size() != softBody.m_nodes.size())
        continue;

      btVector3 targetCenter(0, 0, 0);
      btVector3 targetVelocity(0, 0, 0);
      btVector3 planeNormal(0, 0, 0);
      struct Pulley {
        BodyRecord *body = nullptr;
        const CapsuleColliderRecord *collider = nullptr;
        btVector3 center{0, 0, 0};
      };
      std::vector<Pulley> pulleys;
      for (auto &[__, rigid] : bodiesById) {
        if (!filtersCollide(rigid.collisionGroup, rigid.collisionMask,
                            deformable.collisionGroup,
                            deformable.collisionMask))
          continue;
        for (const auto &capsule : rigid.capsuleColliders) {
          const btTransform world =
              bodyOriginTransform(rigid) * capsule.localTransform;
          pulleys.push_back({&rigid, &capsule, world.getOrigin()});
          targetCenter += world.getOrigin();
          targetVelocity += rigid.body->getLinearVelocity();
          btVector3 axis = world.getBasis() * btVector3(0, 1, 0);
          for (const auto &[___, joint] : jointConstraintsById)
            if (joint.child == &rigid &&
                joint.type == PhPhysicsJointType::Hinge) {
              axis = joint.axis;
              break;
            }
          if (planeNormal.length2() > SIMD_EPSILON &&
              planeNormal.dot(axis) < btScalar(0))
            axis = -axis;
          planeNormal += axis;
        }
      }
      if (pulleys.size() != 2 || deformable.restLength <= SIMD_EPSILON)
        continue;
      btVector3 separation = pulleys[1].center - pulleys[0].center;
      btScalar distance = separation.length();
      if (distance <= SIMD_EPSILON)
        continue;
      const btVector3 separationAxis = separation / distance;
      const btScalar effectiveRadius0 =
          pulleys[0].collider->radius + deformable.collisionRadius;
      const btScalar effectiveRadius1 =
          pulleys[1].collider->radius + deformable.collisionRadius;
      const btScalar maximumDistance = std::max(
          btScalar(0),
          btScalar(0.5) * (deformable.restLength -
                           SIMD_PI * (effectiveRadius0 + effectiveRadius1)));
      if (distance > maximumDistance) {
        const btVector3 correction =
            btScalar(0.5) * (distance - maximumDistance) * separationAxis;
        const std::array<btVector3, 2> translations{correction, -correction};
        for (size_t i = 0; i < pulleys.size(); ++i) {
          auto &body = *pulleys[i].body->body;
          btTransform transform = body.getWorldTransform();
          transform.setOrigin(transform.getOrigin() + translations[i]);
          body.setWorldTransform(transform);
          if (body.getMotionState())
            body.getMotionState()->setWorldTransform(transform);
          world->updateSingleAabb(&body);
          pulleys[i].center += translations[i];
        }
        distance = maximumDistance;
      }
      if (distance >= maximumDistance - btScalar(0.05)) {
        auto &firstBody = *pulleys[0].body->body;
        auto &secondBody = *pulleys[1].body->body;
        const btScalar firstSpeed =
            firstBody.getLinearVelocity().dot(separationAxis);
        const btScalar secondSpeed =
            secondBody.getLinearVelocity().dot(separationAxis);
        firstBody.setLinearVelocity(firstBody.getLinearVelocity() -
                                    separationAxis * firstSpeed);
        secondBody.setLinearVelocity(secondBody.getLinearVelocity() -
                                     separationAxis * secondSpeed);
      }
      targetCenter = btScalar(0.5) * (pulleys[0].center + pulleys[1].center);
      targetVelocity =
          btScalar(0.5) * (pulleys[0].body->body->getLinearVelocity() +
                           pulleys[1].body->body->getLinearVelocity());
      planeNormal.normalize();

      btVector3 cableCenter(0, 0, 0);
      btVector3 cableVelocity(0, 0, 0);
      int movableCount = 0;
      for (int nodeIndex = 0; nodeIndex < softBody.m_nodes.size();
           ++nodeIndex) {
        const auto &node = softBody.m_nodes[nodeIndex];
        cableCenter += node.m_x;
        if (node.m_im > btScalar(0)) {
          cableVelocity += node.m_v;
          ++movableCount;
        }
      }
      cableCenter /= btScalar(softBody.m_nodes.size());
      if (movableCount == 0)
        continue;
      cableVelocity /= btScalar(movableCount);
      const btVector3 positionCorrection = targetCenter - cableCenter;
      const btVector3 velocityCorrection = targetVelocity - cableVelocity;
      for (int nodeIndex = 0; nodeIndex < softBody.m_nodes.size();
           ++nodeIndex) {
        auto &node = softBody.m_nodes[nodeIndex];
        if (node.m_im <= btScalar(0))
          continue;
        node.m_x += positionCorrection;
        node.m_q += positionCorrection;
        node.m_v += velocityCorrection;
        const btScalar planeDistance =
            (node.m_x - targetCenter).dot(planeNormal);
        node.m_x -= planeNormal * planeDistance;
        node.m_q -= planeNormal * planeDistance;
        node.m_v -= planeNormal * (node.m_v - targetVelocity).dot(planeNormal);
      }

      struct Hinge {
        const JointConstraintRecord *joint = nullptr;
        const JointActuatorRecord *drive = nullptr;
      };
      std::array<Hinge, 2> hinges;
      for (size_t i = 0; i < pulleys.size(); ++i) {
        for (const auto &[__, joint] : jointConstraintsById)
          if (joint.type == PhPhysicsJointType::Hinge &&
              joint.child == pulleys[i].body) {
            hinges[i].joint = &joint;
            break;
          }
        if (!hinges[i].joint)
          continue;
        const auto drive =
            std::ranges::find_if(jointActuators, [&](const auto &value) {
              return value.type == PhPhysicsActuatorType::Velocity &&
                     value.joint == hinges[i].joint;
            });
        if (drive != jointActuators.end())
          hinges[i].drive = &*drive;
      }
      const int driven = hinges[0].drive ? 0 : (hinges[1].drive ? 1 : -1);
      if (driven >= 0 && hinges[0].joint && hinges[1].joint) {
        const int follower = 1 - driven;
        const btVector3 drivenParentVelocity =
            hinges[driven].joint->parent->body->getAngularVelocity();
        const btScalar drivenSpeed = hinges[driven].drive->target;
        hinges[driven].joint->child->body->setAngularVelocity(
            drivenParentVelocity + hinges[driven].joint->axis * drivenSpeed);

        auto *nodes = &softBody.m_nodes[0];
        const auto &loop = deformable.closedLoop;
        if (loop.size() == static_cast<size_t>(softBody.m_nodes.size())) {
          const auto speedPerRadian = [&](int pulleyIndex) {
            size_t closest = 0;
            btScalar closestDistanceSq = BT_LARGE_FLOAT;
            for (size_t i = 0; i < loop.size(); ++i) {
              btVector3 radial =
                  nodes[loop[i]].m_x - pulleys[pulleyIndex].center;
              radial -= hinges[pulleyIndex].joint->axis *
                        radial.dot(hinges[pulleyIndex].joint->axis);
              if (radial.length2() < closestDistanceSq) {
                closest = i;
                closestDistanceSq = radial.length2();
              }
            }
            const int vertex = loop[closest];
            const int before = loop[(closest + loop.size() - 1) % loop.size()];
            const int after = loop[(closest + 1) % loop.size()];
            const btVector3 tangent =
                (nodes[after].m_x - nodes[before].m_x).normalized();
            btVector3 radial = nodes[vertex].m_x - pulleys[pulleyIndex].center;
            radial -= hinges[pulleyIndex].joint->axis *
                      radial.dot(hinges[pulleyIndex].joint->axis);
            return hinges[pulleyIndex].joint->axis.cross(radial).dot(tangent);
          };

          const btScalar drivenSpeedPerRadian = speedPerRadian(driven);
          if (btFabs(drivenSpeedPerRadian) > SIMD_EPSILON) {
            const btScalar drivenDirection =
                drivenSpeedPerRadian < btScalar(0) ? btScalar(-1) : btScalar(1);
            const btScalar drivenRadius =
                pulleys[driven].collider->radius + deformable.collisionRadius;
            const btScalar beltSpeed =
                drivenSpeed * drivenDirection * drivenRadius;
            for (size_t i = 0; i < loop.size(); ++i) {
              auto &node = nodes[loop[i]];
              const int before = loop[(i + loop.size() - 1) % loop.size()];
              const int after = loop[(i + 1) % loop.size()];
              const btVector3 tangent =
                  (nodes[after].m_x - nodes[before].m_x).normalized();
              node.m_v += tangent * (beltSpeed - node.m_v.dot(tangent));
            }

            const btScalar followerSpeedPerRadian = speedPerRadian(follower);
            if (btFabs(followerSpeedPerRadian) > SIMD_EPSILON) {
              const btScalar followerDirection =
                  followerSpeedPerRadian < btScalar(0) ? btScalar(-1)
                                                       : btScalar(1);
              const btScalar followerRadius =
                  pulleys[follower].collider->radius +
                  deformable.collisionRadius;
              const btVector3 followerParentVelocity =
                  hinges[follower].joint->parent->body->getAngularVelocity();
              hinges[follower].joint->child->body->setAngularVelocity(
                  followerParentVelocity +
                  hinges[follower].joint->axis *
                      (beltSpeed / (followerDirection * followerRadius)));
            }
          }
        }
      }
      softBody.updateNormals();
      softBody.updateBounds();
      world->updateSingleAabb(&softBody);
      softBody.activate(true);
    }
  }

  // Bullet's native soft-rigid path can miss a thin moving box against a dense
  // surface mesh. Correct penetrated source vertices without changing topology.
  void resolveBoxDeformableContacts(bool radialOnly = false,
                                    bool resolveVelocity = true) {
    const btScalar correctionFraction =
        radialOnly ? btScalar(1) : btScalar(0.8);
    for (auto &[_, rigid] : bodiesById) {
      if (rigid.boxColliders.empty())
        continue;
      for (auto &[__, deformable] : deformablesById) {
        if (radialOnly && !deformable.radial)
          continue;
        if (!filtersCollide(rigid.collisionGroup, rigid.collisionMask,
                            deformable.collisionGroup,
                            deformable.collisionMask) ||
            deformable.previousPositions.size() !=
                static_cast<size_t>(deformable.body->m_nodes.size()))
          continue;

        auto &softBody = *deformable.body;
        bool softPositionChanged = false;
        for (auto &box : rigid.boxColliders) {
          const btTransform boxWorld =
              bodyOriginTransform(rigid) * box.localTransform;
          if (deformableContactActuatedBodies.contains(&rigid)) {
            const btVector3 localSweep =
                boxWorld.getBasis().transpose() *
                (boxWorld.getOrigin() - box.previousWorldTransform.getOrigin());
            int sweepAxis = 0;
            if (btFabs(localSweep.y()) > btFabs(localSweep[sweepAxis]))
              sweepAxis = 1;
            if (btFabs(localSweep.z()) > btFabs(localSweep[sweepAxis]))
              sweepAxis = 2;
            if (btFabs(localSweep[sweepAxis]) > SIMD_EPSILON) {
              box.sweepAxis = sweepAxis;
              box.sweepSign = localSweep[sweepAxis] < btScalar(0) ? btScalar(-1)
                                                                  : btScalar(1);
            }
          }
          const btTransform inverseBox = boxWorld.inverse();
          const btTransform inversePreviousBox =
              box.previousWorldTransform.inverse();
          const btVector3 expanded =
              box.halfExtents +
              btVector3(deformable.collisionRadius + box.margin,
                        deformable.collisionRadius + box.margin,
                        deformable.collisionRadius + box.margin);
          btVector3 softMinimum, softMaximum;
          softBody.getAabb(softMinimum, softMaximum);
          const btVector3 worldHalfExtents =
              boxWorld.getBasis().absolute() * expanded;
          const btVector3 boxMinimum = boxWorld.getOrigin() - worldHalfExtents;
          const btVector3 boxMaximum = boxWorld.getOrigin() + worldHalfExtents;
          if (boxMaximum.x() < softMinimum.x() ||
              boxMinimum.x() > softMaximum.x() ||
              boxMaximum.y() < softMinimum.y() ||
              boxMinimum.y() > softMaximum.y() ||
              boxMaximum.z() < softMinimum.z() ||
              boxMinimum.z() > softMaximum.z())
            continue;
          for (int nodeIndex = 0; nodeIndex < softBody.m_nodes.size();
               ++nodeIndex) {
            auto &node = softBody.m_nodes[nodeIndex];
            const btVector3 local = inverseBox * node.m_x;
            if (btFabs(local.x()) >= expanded.x() ||
                btFabs(local.y()) >= expanded.y() ||
                btFabs(local.z()) >= expanded.z())
              continue;

            const btVector3 previousLocal =
                inversePreviousBox *
                deformable.previousPositions[static_cast<size_t>(nodeIndex)];
            const btVector3 relativeMotion = local - previousLocal;
            int axis = -1;
            btScalar sign = 0;
            btScalar entryTime = btScalar(-1);
            for (int candidate = 0; candidate < 3; ++candidate) {
              btScalar candidateTime = btScalar(-1);
              btScalar candidateSign = 0;
              if (previousLocal[candidate] < -expanded[candidate] &&
                  relativeMotion[candidate] > SIMD_EPSILON) {
                candidateTime =
                    (-expanded[candidate] - previousLocal[candidate]) /
                    relativeMotion[candidate];
                candidateSign = btScalar(-1);
              } else if (previousLocal[candidate] > expanded[candidate] &&
                         relativeMotion[candidate] < -SIMD_EPSILON) {
                candidateTime =
                    (expanded[candidate] - previousLocal[candidate]) /
                    relativeMotion[candidate];
                candidateSign = btScalar(1);
              }
              if (candidateTime >= btScalar(0) &&
                  candidateTime <= btScalar(1) && candidateTime > entryTime) {
                axis = candidate;
                sign = candidateSign;
                entryTime = candidateTime;
              }
            }
            const bool actuated =
                deformableContactActuatedBodies.contains(&rigid);
            const bool rawMotor =
                actuated && !deformableContactDrivenBodies.contains(&rigid);
            if (box.sweepAxis >= 0 && rawMotor) {
              axis = box.sweepAxis;
              sign = box.sweepSign;
            } else if (axis < 0) {
              if (box.sweepAxis >= 0 && actuated) {
                axis = box.sweepAxis;
                sign = box.sweepSign;
              } else {
                axis = 0;
                btScalar penetration = expanded.x() - btFabs(local.x());
                for (int candidate = 1; candidate < 3; ++candidate) {
                  const btScalar candidatePenetration =
                      expanded[candidate] - btFabs(local[candidate]);
                  if (candidatePenetration < penetration) {
                    axis = candidate;
                    penetration = candidatePenetration;
                  }
                }
                sign = local[axis] < btScalar(0) ? btScalar(-1) : btScalar(1);
              }
            }
            btVector3 localNormal(0, 0, 0);
            localNormal[axis] = sign;
            const btVector3 normal =
                (boxWorld.getBasis() * localNormal).normalized();
            const btScalar penetration = expanded[axis] - sign * local[axis];
            if (node.m_im <= btScalar(0) || penetration <= btScalar(0))
              continue;

            node.m_x += normal * (correctionFraction * penetration);
            softPositionChanged = true;

            const btVector3 rigidVelocity = rigid.body->getVelocityInLocalPoint(
                node.m_x - rigid.body->getWorldTransform().getOrigin());
            const btScalar relativeNormalVelocity =
                (node.m_v - rigidVelocity).dot(normal);
            if (resolveVelocity && relativeNormalVelocity < btScalar(0)) {
              const bool driven =
                  deformableContactDrivenBodies.contains(&rigid);
              const btScalar rigidImpulseDenominator =
                  driven
                      ? btScalar(0)
                      : rigid.body->computeImpulseDenominator(node.m_x, normal);
              const btScalar impulseDenominator =
                  rigidImpulseDenominator + node.m_im;
              if (impulseDenominator > SIMD_EPSILON) {
                const btVector3 impulse =
                    normal * (-relativeNormalVelocity / impulseDenominator);
                node.m_v += impulse * node.m_im;
                if (!driven)
                  rigid.body->applyImpulse(
                      -impulse,
                      node.m_x - rigid.body->getWorldTransform().getOrigin());
              }
            }
            rigid.body->activate(true);
            softBody.activate(true);
          }
        }
        if (softPositionChanged) {
          softBody.updateNormals();
          softBody.updateBounds();
          world->updateSingleAabb(&softBody);
        }
      }
    }
  }

  // Opposing strain-constrained faces form a clamp. Preserve their static
  // friction when Bullet's soft-rigid solver sees only separate vertex hits.
  void stabilizeBoxesInDeformableGrips(btScalar timestep) {
    if (timestep <= SIMD_EPSILON)
      return;
    const bool hasStrainGrip =
        std::ranges::any_of(deformablesById, [](const auto &entry) {
          const auto &deformable = entry.second;
          return deformable.dimension == 3 && deformable.strainEquality &&
                 deformable.contactFriction > btScalar(0);
        });
    if (!hasStrainGrip)
      return;
    const btVector3 gravity = toBullet(desc.gravity);
    const btVector3 gravityDirection = gravity.length2() > SIMD_EPSILON
                                           ? gravity.normalized()
                                           : btVector3(0, -1, 0);
    for (auto &[_, rigid] : bodiesById) {
      if (rigid.motion != PhPhysicsBodyMotion::Dynamic ||
          rigid.boxColliders.empty())
        continue;

      btVector3 gripNormal(0, 0, 0);
      size_t gripContacts = 0;
      btScalar maximumFriction = 0;
      std::vector<std::pair<DeformableRecord *, int>> gripNodes;
      for (const auto &box : rigid.boxColliders) {
        std::array<std::array<size_t, 2>, 3> sideContacts{};
        std::array<
            std::array<std::vector<std::pair<DeformableRecord *, int>>, 2>, 3>
            sideNodes;
        const btTransform boxWorld =
            bodyOriginTransform(rigid) * box.localTransform;
        const btTransform inverseBox = boxWorld.inverse();
        for (auto &[__, deformable] : deformablesById) {
          if (deformable.dimension != 3 || !deformable.strainEquality ||
              deformable.contactFriction <= btScalar(0) ||
              !filtersCollide(rigid.collisionGroup, rigid.collisionMask,
                              deformable.collisionGroup,
                              deformable.collisionMask))
            continue;
          const btScalar contactMargin =
              deformable.collisionRadius + box.margin + btScalar(0.03);
          const btVector3 expanded =
              box.halfExtents +
              btVector3(contactMargin, contactMargin, contactMargin);
          for (int nodeIndex = 0; nodeIndex < deformable.body->m_nodes.size();
               ++nodeIndex) {
            const auto &node = deformable.body->m_nodes[nodeIndex];
            const btVector3 local = inverseBox * node.m_x;
            for (int axis = 0; axis < 3; ++axis) {
              if (btFabs(btFabs(local[axis]) - box.halfExtents[axis]) >
                  contactMargin)
                continue;
              bool insideFace = true;
              for (int other = 0; other < 3; ++other)
                if (other != axis && btFabs(local[other]) > expanded[other]) {
                  insideFace = false;
                  break;
                }
              if (!insideFace)
                continue;
              const size_t side = local[axis] < btScalar(0) ? 0 : 1;
              ++sideContacts[axis][side];
              if (node.m_im > btScalar(0))
                sideNodes[axis][side].emplace_back(&deformable, nodeIndex);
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
          btVector3 localNormal(0, 0, 0);
          localNormal[axis] = 1;
          gripNormal = boxWorld.getBasis() * localNormal;
          gripContacts = opposingContacts;
          gripNodes = sideNodes[axis][0];
          gripNodes.insert(gripNodes.end(), sideNodes[axis][1].begin(),
                           sideNodes[axis][1].end());
        }
      }
      if (gripContacts == 0 || gripNormal.length2() <= SIMD_EPSILON) {
        rigid.deformableGripActive = false;
        continue;
      }
      gripNormal.normalize();
      if (btFabs(gripNormal.dot(gravityDirection)) > btScalar(0.9)) {
        rigid.deformableGripActive = false;
        continue;
      }

      const btVector3 position = rigid.body->getWorldTransform().getOrigin();
      if (!rigid.deformableGripActive ||
          btFabs(rigid.deformableGripNormal.dot(gripNormal)) < btScalar(0.9)) {
        rigid.deformableGripActive = true;
        rigid.deformableGripNormal = gripNormal;
        rigid.deformableGripPosition = position;
        rigid.previousDeformableGripPosition = position;
      } else {
        const btVector3 offset = position - rigid.deformableGripPosition;
        btVector3 tangentOffset = offset - gripNormal * offset.dot(gripNormal);
        // Let the contact nodes bend with the payload, then prevent the
        // no-slip constraint from creeping indefinitely under gravity.
        constexpr btScalar maximumSupportTravel = btScalar(0.025);
        if (tangentOffset.length2() >
            maximumSupportTravel * maximumSupportTravel)
          tangentOffset = tangentOffset.normalized() * maximumSupportTravel;
        const btVector3 supportedPosition =
            rigid.deformableGripPosition + gripNormal * offset.dot(gripNormal) +
            tangentOffset;
        if ((supportedPosition - position).length2() > SIMD_EPSILON) {
          btTransform transform = rigid.body->getWorldTransform();
          transform.setOrigin(supportedPosition);
          rigid.body->setWorldTransform(transform);
          rigid.body->setInterpolationWorldTransform(transform);
          if (rigid.motionState)
            rigid.motionState->setWorldTransform(transform);
        }
        const btVector3 gripMotion =
            supportedPosition - rigid.previousDeformableGripPosition;
        const btVector3 tangentMotion =
            gripMotion - gripNormal * gripMotion.dot(gripNormal);
        if (tangentMotion.length2() > SIMD_EPSILON) {
          std::unordered_set<DeformableRecord *> changed;
          for (const auto &[deformable, nodeIndex] : gripNodes) {
            deformable->body->m_nodes[nodeIndex].m_x += tangentMotion;
            changed.insert(deformable);
          }
          for (auto *deformable : changed) {
            deformable->body->activate(true);
            deformable->body->updateNormals();
            deformable->body->updateBounds();
            world->updateSingleAabb(deformable->body.get());
          }
        }
        rigid.previousDeformableGripPosition = supportedPosition;
      }

      const btScalar retained =
          btExp(btScalar(-40) * maximumFriction * timestep);
      const btVector3 linearVelocity = rigid.body->getLinearVelocity();
      const btVector3 normalVelocity =
          gripNormal * linearVelocity.dot(gripNormal);
      rigid.body->setLinearVelocity(
          normalVelocity + retained * (linearVelocity - normalVelocity));
      rigid.body->setAngularVelocity(retained *
                                     rigid.body->getAngularVelocity());
      rigid.body->activate(true);
    }
  }

  static bool hasOwnInertia(const PhPhysicsBodyDesc &body) {
    return body.motion == PhPhysicsBodyMotion::Dynamic &&
           body.inertiaDiagonal.x() > 0.0f && body.inertiaDiagonal.y() > 0.0f &&
           body.inertiaDiagonal.z() > 0.0f;
  }

  // In the frame of the body's own inertia.
  btCollisionShape *centred(btCollisionShape *shape,
                            const btTransform &bodyToPhysics) {
    auto *compound = makeShape<btCompoundShape>();
    compound->addChildShape(bodyToPhysics.inverse(), shape);
    return compound;
  }

  // What is known of a body by its shape.
  void noteShape(BodyRecord &record, const btCollisionShape &shape,
                 const PhPhysicsBodyDesc &body,
                 const std::vector<PhPhysicsColliderDesc> &colliders) const {
    record.sphereColliders.clear();
    record.capsuleColliders.clear();
    record.boxColliders.clear();
    record.planeColliders.clear();
    record.meshColliders.clear();
    for (const auto &collider : colliders) {
      const auto found = shapesById.find(collider.shapeId);
      if (collider.trigger || found == shapesById.end())
        continue;
      const PhCollisionShapeDesc &desc = found->second;
      const btTransform place = toBullet(collider.localTransform);
      const btScalar margin =
          std::max(btScalar(0), btScalar(collider.contactMargin));
      const btScalar radius = positive(desc.radius);
      const btScalar half = btScalar(desc.height) * btScalar(0.5);
      switch (desc.type) {
      case PhCollisionShapeType::Sphere:
        record.sphereColliders.push_back({place.getOrigin(), radius, {}});
        break;
      case PhCollisionShapeType::Capsule:
        record.capsuleColliders.push_back(
            {place, btTransform::getIdentity(), radius,
             std::max(btScalar(0), half - radius)});
        break;
      case PhCollisionShapeType::Cylinder:
        record.capsuleColliders.push_back({place, btTransform::getIdentity(),
                                           radius,
                                           std::max(btScalar(0), half)});
        break;
      case PhCollisionShapeType::Box:
        record.boxColliders.push_back({place, btTransform::getIdentity(),
                                       toBullet(desc.halfExtents), margin, -1,
                                       btScalar(0)});
        break;
      case PhCollisionShapeType::Plane:
        record.planeColliders.push_back({place, margin});
        break;
      default:
        break;
      }
    }
    if (isMeshOnly(&shape)) {
      const auto add = [&](const btTransform &place,
                           const btCollisionShape *mesh) {
        record.meshColliders.push_back(
            {place, static_cast<const btBvhTriangleMeshShape *>(mesh)});
      };
      if (shape.isCompound()) {
        const auto &compound = static_cast<const btCompoundShape &>(shape);
        for (int child = 0; child < compound.getNumChildShapes(); ++child)
          add(compound.getChildTransform(child), compound.getChildShape(child));
      } else {
        add(btTransform::getIdentity(), &shape);
      }
    }
    if (body.motion != PhPhysicsBodyMotion::Dynamic)
      return;
    btVector3 minimum, maximum;
    shape.getAabb(btTransform::getIdentity(), minimum, maximum);
    const btVector3 half = (maximum - minimum) * btScalar(0.5);
    record.fluidSemiaxes = toPh(half);
    record.displacedVolume =
        btScalar(4.0 / 3.0) * SIMD_PI * half.x() * half.y() * half.z();
    const btScalar swept =
        body.continuousCollision && shape.isConvex()
            ? std::max(btScalar(0), std::min({half.x(), half.y(), half.z()}))
            : btScalar(0);
    record.body->setCcdMotionThreshold(swept);
    record.body->setCcdSweptSphereRadius(swept * btScalar(0.8));
  }

  // What a body collides with, whatever it is called. A ground goes by its
  // name too: see changeGrounds().
  uint64_t
  shapeKeyOf(const std::vector<PhPhysicsColliderDesc> &colliders) const {
    PhHash::Stream stream;
    for (const auto &collider : colliders) {
      streamPlace(stream, collider);
      const auto shape = shapesById.find(collider.shapeId);
      if (shape == shapesById.end())
        continue;
      streamShape(stream, shape->second);
      if (shape->second.type == PhCollisionShapeType::HeightField)
        stream << collider.shapeId;
    }
    return stream.value();
  }

  // The bodies whose shapes are others than they were have them from now on;
  // all else stays as it is, and what is near wakes up. False when the world is
  // to be built anew for one. Joints and the like may stay: they go by where a
  // body's mass is, which its shape does not say.
  bool changeShapes(const PhPhysicsSceneSnapshot &snapshot) {
    buildMaps(snapshot);
    if (!deformablesById.empty() &&
        isCustomCollisionOnly(snapshot) != customCollisionOnly)
      return false;
    for (const auto &body : snapshot.bodies) {
      const auto record = bodiesById.find(body.bodyId);
      const auto colliders = collidersByBodyId.find(body.bodyId);
      if (record == bodiesById.end() || colliders == collidersByBodyId.end())
        continue;
      const uint64_t key = shapeKeyOf(colliders->second);
      if (key == record->second.shapeKey)
        continue;
      if (!changeShape(record->second, body, colliders->second))
        return false;
      record->second.shapeKey = key;
    }
    if (!deformablesById.empty() &&
        distanceGridWidth() <
            world->getWorldInfo().m_sparsesdf.voxelsz * btScalar(0.5))
      layDistanceGrid();
    return true;
  }

  bool changeShape(BodyRecord &record, const PhPhysicsBodyDesc &body,
                   const std::vector<PhPhysicsColliderDesc> &colliders) {
    // A ground of another size is another world, begun from the scene.
    if (std::ranges::any_of(colliders, [&](const auto &collider) {
          const auto shape = shapesById.find(collider.shapeId);
          return shape != shapesById.end() &&
                 shape->second.type == PhCollisionShapeType::HeightField;
        }))
      return false;
    std::string colliderId;
    bool trigger = false;
    short group = 0;
    short mask = 0;
    auto *shape = createBodyShape(colliders, body.motion, colliderId, trigger,
                                  group, mask);
    btRigidBody &object = *record.body;
    const bool wasTrigger = (object.getCollisionFlags() &
                             btCollisionObject::CF_NO_CONTACT_RESPONSE) != 0;
    if (!shape || colliderId != record.colliderId || trigger != wasTrigger ||
        group != record.collisionGroup || mask != record.collisionMask)
      return false;
    if (hasOwnInertia(body))
      shape = centred(shape, record.bodyToPhysics);
    // Which pairs there are at all goes by that.
    if (isMeshOnly(shape) != isMeshOnly(object.getCollisionShape()))
      return false;

    btVector3 least, most;
    object.getAabb(least, most);
    object.setCollisionShape(shape);
    if (body.motion == PhPhysicsBodyMotion::Dynamic && !hasOwnInertia(body)) {
      const btScalar mass = positive(body.mass);
      btVector3 inertia(0, 0, 0);
      shape->calculateLocalInertia(mass, inertia);
      object.setMassProps(mass, inertia);
      object.updateInertiaTensor();
    }
    noteShape(record, *shape, body, colliders);

    // Bullet knows by a shape's address where a soft body met it.
    if (!deformablesById.empty())
      for (const auto &old : record.held.shapes)
        world->getWorldInfo().m_sparsesdf.RemoveReferences(old.get());
    // And by how two shapes met before, how they do now.
    world->getBroadphase()->getOverlappingPairCache()->cleanProxyFromPairs(
        object.getBroadphaseProxy(), world->getDispatcher());
    record.held = std::exchange(making, {});
    world->updateSingleAabb(&object);

    btVector3 from, to;
    object.getAabb(from, to);
    least.setMin(from);
    most.setMax(to);
    const btVector3 more(btScalar(0.1), btScalar(0.1), btScalar(0.1));
    struct Waker : btBroadphaseAabbCallback {
      bool process(const btBroadphaseProxy *proxy) override {
        static_cast<btCollisionObject *>(proxy->m_clientObject)->activate();
        return true;
      }
    } waker;
    world->getBroadphase()->aabbTest(least - more, most + more, waker);
    return true;
  }

  void addBody(const PhPhysicsBodyDesc &bodyDesc) {
    auto collidersIt = collidersByBodyId.find(bodyDesc.bodyId);

    std::string colliderId;
    bool trigger = false;
    short group = 0;
    short mask = 0;
    auto *shape = collidersIt != collidersByBodyId.end()
                      ? createBodyShape(collidersIt->second, bodyDesc.motion,
                                        colliderId, trigger, group, mask)
                      : nullptr;
    // MuJoCo's implicit world body and pure joint/tendon mounts have no
    // collider. They still need a Bullet body or every constraint connected
    // to them is silently dropped and the mechanism free-falls.
    const bool hasColliderShape = shape != nullptr;
    if (!shape) {
      shape = makeShape<btEmptyShape>();
      group = 1;
      mask = 0;
    }

    const bool dynamic = bodyDesc.motion == PhPhysicsBodyMotion::Dynamic;
    const btScalar mass = dynamic ? positive(bodyDesc.mass) : btScalar(0);
    btTransform bodyToPhysics = btTransform::getIdentity();
    btVector3 inertia(0, 0, 0);
    if (hasOwnInertia(bodyDesc)) {
      bodyToPhysics = btTransform(toBullet(bodyDesc.inertiaRotation),
                                  toBullet(bodyDesc.centerOfMass));
      shape = centred(shape, bodyToPhysics);
      inertia = toBullet(bodyDesc.inertiaDiagonal);
    } else if (dynamic) {
      shape->calculateLocalInertia(mass, inertia);
    }

    BodyRecord record;
    record.bodyId = bodyDesc.bodyId;
    record.nodeId = bodyDesc.nodeId;
    record.colliderId = colliderId;
    record.motion = bodyDesc.motion;
    record.fluidDesc = bodyDesc;
    record.collisionGroup = group;
    record.collisionMask = mask;
    record.bodyToPhysics = bodyToPhysics;
    record.motionState = std::make_unique<btDefaultMotionState>(
        toBullet(bodyDesc.worldTransform) * bodyToPhysics);
    btRigidBody::btRigidBodyConstructionInfo info(
        mass, record.motionState.get(), shape, inertia);
    info.m_linearDamping = toBulletDamping(bodyDesc.linearDamping);
    info.m_angularDamping = toBulletDamping(bodyDesc.angularDamping);
    if (collidersIt != collidersByBodyId.end() &&
        !collidersIt->second.empty()) {
      auto materialIt =
          materialsById.find(collidersIt->second.front().materialId);
      if (materialIt != materialsById.end()) {
        info.m_friction = materialIt->second.contactDimensions >= 3
                              ? materialIt->second.friction
                              : 0.0f;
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
      record.body->setCollisionFlags(record.body->getCollisionFlags() |
                                     btCollisionObject::CF_NO_CONTACT_RESPONSE);
    if (collidersIt != collidersByBodyId.end() &&
        std::ranges::any_of(collidersIt->second, [](const auto &collider) {
          return collider.surfaceLinearVelocity.squaredNorm() > 0.0f ||
                 collider.surfaceAngularVelocity.squaredNorm() > 0.0f;
        }))
      record.body->setCollisionFlags(
          record.body->getCollisionFlags() |
          btCollisionObject::CF_CUSTOM_MATERIAL_CALLBACK);
    if (dynamic) {
      record.body->setSleepingThresholds(btScalar(0.03), btScalar(0.15));
      if (!bodyDesc.sleepEnabled)
        record.body->setActivationState(DISABLE_DEACTIVATION);
    }
    record.held = std::exchange(making, {});
    if (collidersIt != collidersByBodyId.end())
      record.shapeKey = shapeKeyOf(collidersIt->second);
    if (hasColliderShape)
      noteShape(record, *shape, bodyDesc, collidersIt->second);

    auto *object = record.body.get();
    world->addRigidBody(object, group, mask);
    if (dynamic)
      object->setGravity(toBullet(desc.gravity * bodyDesc.gravityScale));
    bodiesByObject[object] = bodyDesc.bodyId;
    bodiesById[bodyDesc.bodyId] = std::move(record);
  }

  // Out of the world, and what it touched wakes up.
  void removeBody(const std::string &bodyId) {
    const auto found = bodiesById.find(bodyId);
    if (found == bodiesById.end())
      return;
    btRigidBody *body = found->second.body.get();
    btVector3 low, high;
    body->getAabb(low, high);
    world->removeRigidBody(body);
    bodiesByObject.erase(body);
    bodiesById.erase(found);
    const btVector3 room(btScalar(0.05), btScalar(0.05), btScalar(0.05));
    low -= room;
    high += room;
    for (auto &[_, record] : bodiesById) {
      if (record.motion != PhPhysicsBodyMotion::Dynamic)
        continue;
      btVector3 itsLow, itsHigh;
      record.body->getAabb(itsLow, itsHigh);
      if (TestAabbAgainstAabb2(low, high, itsLow, itsHigh))
        record.body->activate(true);
    }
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
    shapesKey = shapesOf(snapshot);
    bodyChanges.take(snapshot);
    return true;
  }

  // Of what broke, nothing is left but the two bodies, which meet from now on.
  // False when the world is to be built anew: something else goes by that
  // joint, or it holds again.
  bool breakJoints(const PhPhysicsSceneSnapshot &snapshot) {
    for (const auto &joint : snapshot.joints) {
      if (joint.broken == brokenJoints.contains(joint.jointId))
        continue;
      if (!joint.broken || !snapshot.jointCouplings.empty() ||
          !snapshot.tendons.empty())
        return false;
      brokenJoints.insert(joint.jointId);
      jointConstraintsById.erase(joint.jointId);
      const auto found = std::ranges::find_if(loads, [&](const auto &load) {
        return std::ranges::count(load->jointIds, joint.jointId) > 0;
      });
      if (found == loads.end())
        continue;
      btTypedConstraint *constraint = (*found)->constraint;
      btRigidBody &one = constraint->getRigidBodyA();
      btRigidBody &two = constraint->getRigidBodyB();
      std::erase_if(jointDamping, [&](const auto &damping) {
        return damping.parent->body.get() == &one &&
               damping.child->body.get() == &two;
      });
      // Which also lets the two meet.
      world->removeConstraint(constraint);
      loads.erase(found);
      std::erase_if(constraints,
                    [&](const auto &held) { return held.get() == constraint; });
      ignoreExcluded(snapshot);
      for (btRigidBody *body : {&one, &two})
        if (!body->isStaticOrKinematicObject())
          body->activate(true);
    }
    return true;
  }

  void ignoreExcluded(const PhPhysicsSceneSnapshot &snapshot) {
    for (const auto &body : snapshot.bodies)
      for (const std::string &other : body.collisionExclusions) {
        const auto one = bodiesById.find(body.bodyId);
        const auto two = bodiesById.find(other);
        if (one != bodiesById.end() && two != bodiesById.end() &&
            one->second.body->checkCollideWithOverride(two->second.body.get()))
          one->second.body->setIgnoreCollisionCheck(two->second.body.get(),
                                                    true);
      }
  }

  void measureLoads() {
    for (auto &load : loads) {
      if (!load->canBreak)
        continue;
      const btRigidBody &body = load->constraint->getRigidBodyB();
      const btVector3 force = load->feedback.m_appliedForceBodyB;
      const btVector3 arm = body.getWorldTransform() * load->anchor -
                            body.getCenterOfMassPosition();
      const btVector3 torque =
          load->feedback.m_appliedTorqueBodyB - arm.cross(force);
      load->force = std::max(load->force, static_cast<float>(force.length()));
      load->torque =
          std::max(load->torque, static_cast<float>(torque.length()));
    }
  }

  void takeHits() {
    if (!tellsHits)
      return;
    const int many = dispatcher->getNumManifolds();
    for (int i = 0; i < many; ++i) {
      const auto *manifold = dispatcher->getManifoldByIndexInternal(i);
      const auto a = bodiesByObject.find(manifold->getBody0());
      const auto b = bodiesByObject.find(manifold->getBody1());
      if (a == bodiesByObject.end() || b == bodiesByObject.end())
        continue;
      const bool isOne = bodiesById[a->second].fluidDesc.tellHits;
      const bool isTwo = bodiesById[b->second].fluidDesc.tellHits;
      if (!isOne && !isTwo)
        continue;
      for (int p = 0; p < manifold->getNumContacts(); ++p) {
        const auto &point = manifold->getContactPoint(p);
        const btScalar impulse = point.getAppliedImpulse();
        if (!(impulse > btScalar(0)))
          continue;
        const PhVector3f at = toPh(point.getPositionWorldOnB());
        const PhVector3f on =
            toPh(point.m_normalWorldOnB) * static_cast<float>(impulse);
        if (isOne)
          hits.add(a->second, b->second, at, on);
        if (isTwo)
          hits.add(b->second, a->second, at, on * -1.0f);
      }
    }
  }

  void kick(const PhPhysicsSceneSnapshot &snapshot) {
    tellsHits =
        std::ranges::any_of(snapshot.bodies, &PhPhysicsBodyDesc::tellHits);
    for (const PhPhysicsKick &kick : snapshot.kicks)
      if (const auto found = bodiesById.find(kick.bodyId);
          found != bodiesById.end() &&
          found->second.motion == PhPhysicsBodyMotion::Dynamic) {
        found->second.body->setLinearVelocity(toBullet(kick.linearVelocity));
        found->second.body->setAngularVelocity(toBullet(kick.angularVelocity));
        found->second.body->activate(true);
      }
  }

  void rebuildFromSnapshot(const PhPhysicsSceneSnapshot &snapshot) {
    const auto soft = softStates();
    clear();
    buildMaps(snapshot);
    topology = topologyOf(snapshot);
    shapesKey = shapesOf(snapshot);
    structure = snapshot.structure;
    bodyChanges.take(snapshot);
    world->setGravity(toBullet(desc.gravity));
    world->getWorldInfo().m_gravity = toBullet(desc.gravity);

    for (const auto &body : snapshot.bodies)
      addBody(body);
    ignoreExcluded(snapshot);
    createDeformables(snapshot);
    layDistanceGrid();
    restoreSoft(soft);
    createConstraints(snapshot);
    createTendons(snapshot);
    createJointCouplings(snapshot);
    configureJointActuators(snapshot);
    configureSpatialTendonActuators(snapshot);
    configureSliderCrankActuators(snapshot);
    captureAdhesion(snapshot);
  }

  void applyPulls(btScalar timestep) {
    for (auto &[_, record] : bodiesById) {
      if (record.motion != PhPhysicsBodyMotion::Dynamic ||
          !record.fluidDesc.pull.isAny())
        continue;
      auto &body = *record.body;
      const PhVector3f pulled = phPhysicsPulled(
          record.fluidDesc.pull, toPh(body.getLinearVelocity()), timestep);
      const PhVector3f turned =
          phPhysicsPulled(record.fluidDesc.pull.turning(),
                          toPh(body.getAngularVelocity()), timestep);
      if ((pulled == PhVector3f::Zero() && turned == PhVector3f::Zero()) ||
          !(body.getInvMass() > btScalar(0)))
        continue;
      body.activate(true);
      body.applyCentralForce(toBullet(pulled) / body.getInvMass());
      // However heavy it is far from its middle. An axis that is locked stays.
      body.setAngularVelocity(body.getAngularVelocity() +
                              toBullet(turned) * body.getAngularFactor() *
                                  timestep);
    }
  }

  void applyDeformablePulls(btScalar timestep) {
    for (auto &[_, record] : deformablesById) {
      auto &nodes = record.body->m_nodes;
      if (record.pulls.size() != static_cast<size_t>(nodes.size()))
        continue;
      bool isPulled = false;
      for (int i = 0; i < nodes.size(); ++i) {
        const PhPhysicsPull &pull = record.pulls[static_cast<size_t>(i)];
        if (!pull.isAny() || nodes[i].m_im <= btScalar(0))
          continue;
        const PhVector3f pulled =
            phPhysicsPulled(pull, toPh(nodes[i].m_v), timestep);
        nodes[i].m_v += toBullet(pulled) * timestep;
        isPulled = isPulled || pulled != PhVector3f::Zero();
      }
      if (isPulled)
        record.body->activate(true);
    }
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
        btScalar divisor;
      };
      std::vector<Endpoint> endpoints;
      endpoints.reserve(tendon.attachments.size() * 2);
      btScalar currentDivisor = btScalar(1);
      for (const auto &attachment : tendon.attachments) {
        if (attachment.pulleyDivisor > 0.0f)
          currentDivisor = btScalar(attachment.pulleyDivisor);
        auto body = bodiesById.find(attachment.bodyId);
        if (body == bodiesById.end()) {
          endpoints.clear();
          break;
        }
        auto *record = &body->second;
        const btVector3 localAnchor = toBullet(attachment.localAnchor);
        if (attachment.type == PhPhysicsTendonAttachmentType::Point ||
            attachment.wrappingActive)
          endpoints.push_back({record, localAnchor,
                               tendonWorldPoint(*record, localAnchor),
                               currentDivisor});
        if (attachment.wrappingActive) {
          const btVector3 exit = toBullet(attachment.localExitAnchor);
          endpoints.push_back(
              {record, exit, tendonWorldPoint(*record, exit), currentDivisor});
        }
      }
      if (endpoints.size() < 2)
        continue;

      // A pulley branch contributes its geometric length divided by its
      // divisor to the authored tendon length. Allocate the common length
      // budget in that weighted space, then convert each leg back to its
      // geometric limit.
      std::vector<btScalar> lengths(endpoints.size() - 1);
      btScalar totalLength = 0;
      for (size_t i = 0; i + 1 < endpoints.size(); ++i) {
        lengths[i] =
            (endpoints[i + 1].worldPoint - endpoints[i].worldPoint).length() /
            endpoints[i].divisor;
        totalLength += lengths[i];
      }
      if (totalLength <= SIMD_EPSILON)
        continue;

      for (size_t i = 0; i + 1 < endpoints.size(); ++i) {
        if (endpoints[i].body == endpoints[i + 1].body)
          continue;
        const btScalar share = lengths[i] / totalLength;
        tendonLegs.push_back(
            {endpoints[i].body, endpoints[i + 1].body, endpoints[i].localAnchor,
             endpoints[i + 1].localAnchor,
             btScalar(tendon.minLength) * share * endpoints[i].divisor,
             btScalar(tendon.maxLength) * share * endpoints[i].divisor});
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
      const btVector3 relativePointA = pointA - a.getCenterOfMassPosition();
      const btVector3 relativePointB = pointB - b.getCenterOfMassPosition();
      const btScalar relativeSpeed =
          (b.getVelocityInLocalPoint(relativePointB) -
           a.getVelocityInLocalPoint(relativePointA))
              .dot(direction);
      const btScalar denominator =
          a.computeImpulseDenominator(pointA, direction) +
          b.computeImpulseDenominator(pointB, direction);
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
            (b.getVelocityInLocalPoint(relativePointB) -
             a.getVelocityInLocalPoint(relativePointA))
                .dot(direction);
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

  void createJointCouplings(const PhPhysicsSceneSnapshot &snapshot) {
    jointCouplings.clear();
    for (const auto &coupling : snapshot.jointCouplings) {
      if (coupling.jointId2.empty())
        continue;
      auto dependent = jointConstraintsById.find(coupling.jointId1);
      auto driver = jointConstraintsById.find(coupling.jointId2);
      if (dependent == jointConstraintsById.end() ||
          driver == jointConstraintsById.end() ||
          dependent->second.type != driver->second.type ||
          (dependent->second.type != PhPhysicsJointType::Hinge &&
           dependent->second.type != PhPhysicsJointType::Slider))
        continue;
      const btScalar ratio = coupling.polycoef[1];
      if (ratio == btScalar(0))
        continue;
      jointCouplings.push_back({&dependent->second, &driver->second,
                                btScalar(coupling.polycoef[0]), ratio});
    }
  }

  void applyJointCouplings(btScalar timestep) {
    constexpr btScalar correctionFraction = btScalar(0.2);

    for (const auto &coupling : jointCouplings) {
      if (!coupling.dependent || !coupling.driver)
        continue;
      const btScalar dependentPosition = jointPosition(*coupling.dependent);
      const btScalar dependentVelocity = jointVelocity(*coupling.dependent);
      const btScalar driverPosition = jointPosition(*coupling.driver);
      const btScalar driverVelocity = jointVelocity(*coupling.driver);
      const btScalar targetPosition =
          coupling.offset + coupling.ratio * driverPosition;
      const btScalar positionError = dependentPosition - targetPosition;
      const btScalar targetVelocity =
          coupling.ratio * driverVelocity -
          correctionFraction * positionError / timestep;
      auto &dependentBody = *coupling.dependent->child->body;
      if (coupling.dependent->type == PhPhysicsJointType::Slider) {
        btVector3 velocity = dependentBody.getLinearVelocity();
        velocity +=
            coupling.dependent->axis * (targetVelocity - dependentVelocity);
        dependentBody.setLinearVelocity(velocity);
      } else {
        btVector3 velocity = dependentBody.getAngularVelocity();
        velocity +=
            coupling.dependent->axis * (targetVelocity - dependentVelocity);
        dependentBody.setAngularVelocity(velocity);
      }
      dependentBody.activate(true);
    }
  }

  btScalar jointPosition(const JointConstraintRecord &joint) const {
    if (joint.sixDofAxis >= 0) {
      auto *six =
          static_cast<btGeneric6DofSpring2Constraint *>(joint.constraint);
      six->calculateTransforms();
      const btScalar coordinate =
          joint.type == PhPhysicsJointType::Slider
              ? six->getRelativePivotPosition(joint.sixDofAxis)
              : six->getAngle(joint.sixDofAxis - 3);
      return joint.initialPosition + joint.sixDofSign * coordinate;
    }
    if (joint.type == PhPhysicsJointType::Slider)
      return joint.initialPosition +
             static_cast<btSliderConstraint *>(joint.constraint)
                 ->getLinearPos();
    return joint.initialPosition +
           static_cast<btHingeConstraint *>(joint.constraint)->getHingeAngle();
  }

  btScalar jointVelocity(const JointConstraintRecord &joint) const {
    if (joint.type == PhPhysicsJointType::Slider)
      return (joint.child->body->getLinearVelocity() -
              joint.parent->body->getLinearVelocity())
          .dot(joint.axis);
    return (joint.child->body->getAngularVelocity() -
            joint.parent->body->getAngularVelocity())
        .dot(joint.axis);
  }

  void configureJointActuators(const PhPhysicsSceneSnapshot &snapshot) {
    jointActuators.clear();
    bodyWrenches.clear();
    deformableContactActuatedBodies.clear();
    deformableContactDrivenBodies.clear();
    for (const auto &actuator : snapshot.actuators) {
      const float control = phPhysicsActuatorControl(
          actuator.type, actuator.control, actuator.ctrlMin, actuator.ctrlMax,
          actuator.gain, actuator.bias);
      const btScalar target = btScalar(actuator.gear * control);

      if (actuator.target == PhPhysicsActuatorTarget::Wrench) {
        auto body = bodiesById.find(actuator.targetId);
        if (body == bodiesById.end() || control == 0.0f)
          continue;
        // One unit of control exerts the gears, stated in the wrench frame.
        const btQuaternion frame = toBullet(actuator.wrenchFrame.rotation());
        bodyWrenches.push_back(
            {&body->second, toBullet(actuator.wrenchFrame.position()),
             quatRotate(frame, toBullet(actuator.forceGear)) * control,
             quatRotate(frame, toBullet(actuator.torqueGear)) * control});
        continue;
      }

      if (actuator.target == PhPhysicsActuatorTarget::Tendon) {
        auto tendon =
            std::find_if(snapshot.tendons.begin(), snapshot.tendons.end(),
                         [&](const auto &value) {
                           return value.tendonId == actuator.targetId;
                         });
        if (tendon == snapshot.tendons.end() || tendon->jointTerms.empty())
          continue;
        btScalar current = 0;
        btScalar squaredCoefficients = 0;
        std::vector<std::pair<JointConstraintRecord *, btScalar>> joints;
        for (const auto &term : tendon->jointTerms) {
          auto joint = jointConstraintsById.find(term.jointId);
          if (joint == jointConstraintsById.end())
            continue;
          const btScalar coefficient = btScalar(term.coefficient);
          current += coefficient * jointPosition(joint->second);
          squaredCoefficients += coefficient * coefficient;
          joints.emplace_back(&joint->second, coefficient);
        }
        if (joints.empty() || squaredCoefficients <= SIMD_EPSILON)
          continue;
        for (const auto &[joint, coefficient] : joints) {
          btScalar jointTarget =
              actuator.type == PhPhysicsActuatorType::Motor
                  ? coefficient * target
                  : coefficient * target / squaredCoefficients;
          if (actuator.type == PhPhysicsActuatorType::Position)
            jointTarget = jointPosition(*joint) + coefficient *
                                                      (target - current) /
                                                      squaredCoefficients;
          jointActuators.push_back({joint, actuator.type, jointTarget,
                                    btScalar(actuator.gain),
                                    btScalar(actuator.damping)});
          if (joint->child) {
            deformableContactActuatedBodies.insert(joint->child);
            if (actuator.type != PhPhysicsActuatorType::Motor)
              deformableContactDrivenBodies.insert(joint->child);
          }
        }
        continue;
      }
      if (actuator.target != PhPhysicsActuatorTarget::Joint)
        continue;
      auto joint = jointConstraintsById.find(actuator.targetId);
      if (joint == jointConstraintsById.end())
        continue;
      jointActuators.push_back({&joint->second, actuator.type, target,
                                btScalar(actuator.gain),
                                btScalar(actuator.damping)});
      if (joint->second.child) {
        deformableContactActuatedBodies.insert(joint->second.child);
        if (actuator.type != PhPhysicsActuatorType::Motor)
          deformableContactDrivenBodies.insert(joint->second.child);
      }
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
      record.gear = btScalar(actuator.gear);
      record.controlMin = btScalar(actuator.ctrlMin);
      record.controlMax = btScalar(actuator.ctrlMax);
      record.control = btScalar(actuator.control);
      record.gain = btScalar(actuator.gain);
      record.damping = btScalar(actuator.damping);
      record.bias = btScalar(actuator.bias);
      record.muscle = actuator.muscle;
      btScalar divisor = btScalar(1);
      for (const auto &attachment : tendon->attachments) {
        if (attachment.pulleyDivisor > 0.0f)
          divisor = btScalar(attachment.pulleyDivisor);
        auto body = bodiesById.find(attachment.bodyId);
        if (body == bodiesById.end()) {
          record.points.clear();
          break;
        }
        if (attachment.type == PhPhysicsTendonAttachmentType::Point ||
            attachment.wrappingActive)
          record.points.push_back(
              {&body->second, toBullet(attachment.localAnchor), divisor});
        if (attachment.wrappingActive)
          record.points.push_back(
              {&body->second, toBullet(attachment.localExitAnchor), divisor});
      }
      if (record.points.size() >= 2) {
        spatialTendonStates.try_emplace(record.actuatorId);
        spatialTendonActuators.push_back(std::move(record));
      }
    }
  }

  void applySpatialTendonActuators(btScalar timestep) {
    for (const auto &actuator : spatialTendonActuators) {
      std::vector<btVector3> points;
      points.reserve(actuator.points.size());
      for (const auto &point : actuator.points)
        points.push_back(tendonWorldPoint(*point.body, point.localAnchor));

      btScalar length = 0;
      for (size_t i = 0; i + 1 < points.size(); ++i)
        length +=
            (points[i + 1] - points[i]).length() / actuator.points[i].divisor;
      auto &state = spatialTendonStates[actuator.actuatorId];
      const btScalar velocity =
          state.initialized ? (length - state.previousLength) / timestep : 0;
      state.previousLength = length;
      state.initialized = true;

      const btScalar control = btScalar(phPhysicsActuatorControl(
          actuator.type, float(actuator.control), float(actuator.controlMin),
          float(actuator.controlMax), float(actuator.gain),
          float(actuator.bias)));
      btScalar pathForce = 0;
      if (actuator.type == PhPhysicsActuatorType::Muscle) {
        state.activation = btScalar(phPhysicsMuscleActivation(
            actuator.muscle, float(control), float(state.activation),
            float(timestep)));
        const btScalar gearMagnitude = std::abs(actuator.gear);
        const btScalar tension = btScalar(phPhysicsMuscleTension(
            actuator.muscle, float(length * gearMagnitude),
            float(velocity * gearMagnitude), float(state.activation)));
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
        btVector3 direction = points[i + 1] - points[i];
        const btScalar segmentLength = direction.length();
        if (segmentLength <= SIMD_EPSILON)
          continue;
        direction /= segmentLength;
        const btVector3 force =
            -pathForce * direction / actuator.points[i].divisor;
        auto apply = [](BodyRecord &record, const btVector3 &point,
                        const btVector3 &value) {
          if (record.body->getInvMass() <= btScalar(0))
            return;
          record.body->applyForce(
              value, point - record.body->getWorldTransform().getOrigin());
          record.body->activate(true);
        };
        apply(*actuator.points[i].body, points[i], force);
        apply(*actuator.points[i + 1].body, points[i + 1], -force);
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
          {&crank->second, &slider->second,
           toBullet(transmission.crankLocalAnchor),
           toBullet(transmission.sliderLocalAnchor),
           toBullet(transmission.sliderLocalAxis), actuator.type,
           btScalar(transmission.crankLength), btScalar(actuator.gear),
           btScalar(actuator.ctrlMin), btScalar(actuator.ctrlMax),
           btScalar(actuator.control), btScalar(actuator.gain),
           btScalar(actuator.damping), btScalar(actuator.bias)});
    }
  }

  void applySliderCrankActuators() {
    for (const auto &actuator : sliderCrankActuators) {
      const btTransform crankTransform =
          actuator.crankBody->body->getWorldTransform() *
          actuator.crankBody->bodyToPhysics.inverse();
      const btTransform sliderTransform =
          actuator.sliderBody->body->getWorldTransform() *
          actuator.sliderBody->bodyToPhysics.inverse();
      const btVector3 crankPoint = crankTransform * actuator.crankLocalAnchor;
      const btVector3 sliderPoint =
          sliderTransform * actuator.sliderLocalAnchor;
      const btVector3 sliderAxis =
          sliderTransform.getBasis() * actuator.sliderLocalAxis;
      const auto state = phPhysicsSliderCrankState(
          toPh(crankPoint), toPh(sliderPoint), toPh(sliderAxis),
          float(actuator.crankLength), float(actuator.gear));

      const auto pointVelocity = [](const BodyRecord &record,
                                    const btVector3 &point) {
        return record.body->getVelocityInLocalPoint(
            point - record.body->getWorldTransform().getOrigin());
      };
      const btVector3 vectorVelocity =
          pointVelocity(*actuator.crankBody, crankPoint) -
          pointVelocity(*actuator.sliderBody, sliderPoint);
      const btVector3 axisVelocity =
          actuator.sliderBody->body->getAngularVelocity().cross(sliderAxis);
      const btScalar lengthVelocity =
          toBullet(state.lengthByVector).dot(vectorVelocity) +
          toBullet(state.lengthByAxis).dot(axisVelocity);

      const btScalar control = btScalar(phPhysicsActuatorControl(
          actuator.type, float(actuator.control), float(actuator.controlMin),
          float(actuator.controlMax), float(actuator.gain),
          float(actuator.bias)));
      btScalar effort = control;
      if (actuator.type == PhPhysicsActuatorType::Position)
        effort = actuator.gain * (control - btScalar(state.length)) -
                 actuator.damping * lengthVelocity;
      else if (actuator.type == PhPhysicsActuatorType::Velocity)
        effort = actuator.gain * (control - lengthVelocity);

      const btVector3 crankForce = toBullet(state.lengthByVector) * effort;
      const btVector3 axisTorque =
          sliderAxis.cross(toBullet(state.lengthByAxis)) * effort;
      const auto applyForce = [](BodyRecord &record, const btVector3 &point,
                                 const btVector3 &force) {
        if (record.body->getInvMass() <= btScalar(0))
          return;
        record.body->applyForce(
            force, point - record.body->getWorldTransform().getOrigin());
        record.body->activate(true);
      };
      applyForce(*actuator.crankBody, crankPoint, crankForce);
      applyForce(*actuator.sliderBody, sliderPoint, -crankForce);
      if (actuator.sliderBody->body->getInvMass() > btScalar(0)) {
        actuator.sliderBody->body->applyTorque(axisTorque);
        actuator.sliderBody->body->activate(true);
      }
    }
  }

  void applyJointActuators(btScalar timestep) {
    // Forces are cleared after every substep, so each is pushed anew, turned
    // as its body is now.
    for (const auto &wrench : bodyWrenches) {
      auto &body = *wrench.body->body;
      const btTransform frame =
          body.getWorldTransform() * wrench.body->bodyToPhysics.inverse();
      const btVector3 force = quatRotate(frame.getRotation(), wrench.force);
      body.applyForce(force,
                      frame * wrench.point - body.getCenterOfMassPosition());
      body.applyTorque(quatRotate(frame.getRotation(), wrench.torque));
      body.activate(true);
    }
    for (const auto &actuator : jointActuators) {
      if (!actuator.joint || !actuator.joint->constraint ||
          !actuator.joint->child)
        continue;
      auto &body = *actuator.joint->child->body;
      if (actuator.type == PhPhysicsActuatorType::Motor) {
        if (actuator.joint->type == PhPhysicsJointType::Slider)
          body.applyCentralForce(actuator.joint->axis * actuator.target);
        else
          body.applyTorque(actuator.joint->axis * actuator.target);
        body.activate(true);
        continue;
      }

      const btScalar gain =
          actuator.gain > btScalar(0) ? actuator.gain : btScalar(10);
      if (actuator.joint->sixDofAxis >= 0) {
        auto *six = static_cast<btGeneric6DofSpring2Constraint *>(
            actuator.joint->constraint);
        const int axis = actuator.joint->sixDofAxis;
        six->enableMotor(axis, false);
        const btScalar error =
            actuator.type == PhPhysicsActuatorType::Position
                ? actuator.target - jointPosition(*actuator.joint)
                : actuator.target - jointVelocity(*actuator.joint);
        btScalar effort =
            gain * error -
            (actuator.type == PhPhysicsActuatorType::Position
                 ? actuator.damping * jointVelocity(*actuator.joint)
                 : btScalar(0));
        if (actuator.type == PhPhysicsActuatorType::Position)
          effort =
              std::clamp(effort, -btScalar(0.2) * gain, btScalar(0.2) * gain);
        const btVector3 force = actuator.joint->axis * effort;
        if (actuator.type == PhPhysicsActuatorType::Position) {
          body.applyCentralForce(force);
          if (actuator.joint->parent)
            actuator.joint->parent->body->applyCentralForce(-force);
        } else {
          body.applyTorque(force);
          if (actuator.joint->parent)
            actuator.joint->parent->body->applyTorque(-force);
        }
        body.activate(true);
        if (actuator.joint->parent)
          actuator.joint->parent->body->activate(true);
        continue;
      }
      if (actuator.joint->type == PhPhysicsJointType::Hinge) {
        auto *hinge =
            static_cast<btHingeConstraint *>(actuator.joint->constraint);
        if (actuator.type == PhPhysicsActuatorType::Position) {
          // Bullet's hinge angle and solver motor velocity use opposite
          // reference signs when reference frame A is selected. Let Bullet
          // convert the target angle to its solver velocity so the servo
          // always reduces the angular error.
          hinge->enableMotor(true);
          hinge->setMaxMotorImpulse(gain * timestep);
          hinge->setMotorTarget(
              actuator.target - actuator.joint->initialPosition, timestep);
        } else {
          hinge->enableAngularMotor(true, actuator.target, gain * timestep);
        }
      } else if (actuator.joint->type == PhPhysicsJointType::Slider) {
        auto *slider =
            static_cast<btSliderConstraint *>(actuator.joint->constraint);
        if (actuator.type == PhPhysicsActuatorType::Position) {
          const btScalar error = actuator.target -
                                 actuator.joint->initialPosition -
                                 slider->getLinearPos();
          const btScalar forceMagnitude =
              gain * error - actuator.damping * jointVelocity(*actuator.joint);
          const btVector3 force = actuator.joint->axis * forceMagnitude;
          slider->setPoweredLinMotor(false);
          body.applyCentralForce(force);
          if (actuator.joint->parent) {
            actuator.joint->parent->body->applyCentralForce(-force);
            actuator.joint->parent->body->activate(true);
          }
        } else {
          slider->setPoweredLinMotor(true);
          slider->setTargetLinMotorVelocity(actuator.target);
          slider->setMaxLinMotorForce(gain);
        }
      }
      body.activate(true);
    }
  }

  void captureAdhesion(const PhPhysicsSceneSnapshot &snapshot) {
    adhesionForceByBody.clear();
    for (const auto &actuator : snapshot.actuators) {
      if (actuator.target != PhPhysicsActuatorTarget::Body ||
          actuator.gain == 0.0f)
        continue;
      float control = actuator.control;
      if (actuator.ctrlMin != actuator.ctrlMax)
        control = std::clamp(control, actuator.ctrlMin, actuator.ctrlMax);
      const btScalar force = btScalar(actuator.gain * control);
      if (force != btScalar(0) && bodiesById.count(actuator.targetId))
        adhesionForceByBody[actuator.targetId] = force;
    }
  }

  void applyAdhesion(btScalar timestep) {
    struct Contact {
      BodyRecord *other = nullptr;
      btVector3 direction{0, 0, 0};
      btVector3 point{0, 0, 0};
    };
    std::unordered_map<std::string, std::vector<Contact>> contactsByBody;
    if (adhesionForceByBody.empty())
      return;

    const int manifoldCount = dispatcher->getNumManifolds();
    for (int i = 0; i < manifoldCount; ++i) {
      auto *manifold = dispatcher->getManifoldByIndexInternal(i);
      auto aId = bodiesByObject.find(manifold->getBody0());
      auto bId = bodiesByObject.find(manifold->getBody1());
      if (aId == bodiesByObject.end() || bId == bodiesByObject.end())
        continue;
      auto a = bodiesById.find(aId->second);
      auto b = bodiesById.find(bId->second);
      if (a == bodiesById.end() || b == bodiesById.end())
        continue;
      for (int pointIndex = 0; pointIndex < manifold->getNumContacts();
           ++pointIndex) {
        const auto &point = manifold->getContactPoint(pointIndex);
        if (point.getDistance() > manifold->getContactBreakingThreshold())
          continue;
        // Bullet's normal points from body B toward body A. Adhesion pulls a
        // target in the opposite direction, toward the contacted body.
        if (adhesionForceByBody.count(aId->second))
          contactsByBody[aId->second].push_back({&b->second,
                                                 -point.m_normalWorldOnB,
                                                 point.getPositionWorldOnA()});
        if (adhesionForceByBody.count(bId->second))
          contactsByBody[bId->second].push_back({&a->second,
                                                 point.m_normalWorldOnB,
                                                 point.getPositionWorldOnB()});
      }
    }

    for (auto &[bodyId, contacts] : contactsByBody) {
      if (contacts.empty())
        continue;
      auto force = adhesionForceByBody.find(bodyId);
      auto target = bodiesById.find(bodyId);
      if (force == adhesionForceByBody.end() || target == bodiesById.end())
        continue;
      const btScalar impulseMagnitude =
          force->second * timestep / btScalar(contacts.size());
      auto &targetBody = *target->second.body;
      for (const auto &contact : contacts) {
        if (contact.direction.length2() <= SIMD_EPSILON)
          continue;
        const btVector3 impulse =
            contact.direction.normalized() * impulseMagnitude;
        targetBody.applyImpulse(
            impulse, contact.point - targetBody.getCenterOfMassPosition());
        if (contact.other &&
            contact.other->motion == PhPhysicsBodyMotion::Dynamic) {
          auto &otherBody = *contact.other->body;
          otherBody.applyImpulse(
              -impulse, contact.point - otherBody.getCenterOfMassPosition());
          otherBody.activate(true);
        }
      }
      targetBody.activate(true);
    }
  }

  void createConstraints(const PhPhysicsSceneSnapshot &snapshot) {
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
      auto &child = *childIt->second.body;
      // Jointed bodies pass through each other, except where the parent does
      // not move: a pendulum still hits the ground its pivot stands on.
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
      const bool limited = joint.lowerLimit != joint.upperLimit;
      // Where the child would be if it stood at 0, its anchor where it is.
      btTransform childAtZero = childBodyWorld;
      if (joint.zero) {
        childAtZero.setRotation(
            (parentPhysicsWorld * parentIt->second.bodyToPhysics.inverse())
                .getRotation() *
            toBullet(*joint.zero));
        childAtZero.setOrigin(worldAnchor -
                              childAtZero.getBasis() * toBullet(joint.anchor));
      }

      std::unique_ptr<btTypedConstraint> constraint;
      if (compound) {
        const auto axisFor = [&](const PhPhysicsJointDesc &value) {
          const btVector3 local = toBullet(value.axis);
          return (childBodyWorld.getBasis() * (local.length2() > SIMD_EPSILON
                                                   ? local.normalized()
                                                   : btVector3(1, 0, 0)))
              .normalized();
        };
        const auto first = std::find_if(
            siblings.begin(), siblings.end(), [](const auto *item) {
              return item->type == PhPhysicsJointType::Slider;
            });
        const btVector3 frameX =
            axisFor(**(first != siblings.end() ? first : siblings.begin()));
        btVector3 frameY = frameX.cross(btVector3(0, 1, 0));
        if (frameY.length2() <= SIMD_EPSILON)
          frameY = frameX.cross(btVector3(1, 0, 0));
        frameY.normalize();
        for (const auto *candidate : siblings) {
          btVector3 projected =
              axisFor(*candidate) - frameX * frameX.dot(axisFor(*candidate));
          if (projected.length2() > btScalar(1.0e-6)) {
            frameY = projected.normalized();
            break;
          }
        }
        const btVector3 frameZ = frameX.cross(frameY).normalized();
        btMatrix3x3 basis;
        basis.setValue(frameX.x(), frameY.x(), frameZ.x(), frameX.y(),
                       frameY.y(), frameZ.y(), frameX.z(), frameY.z(),
                       frameZ.z());
        const btTransform worldFrame(basis, worldAnchor);
        const btTransform parentFrame =
            parentPhysicsWorld.inverse() * worldFrame;
        const btTransform childFrame = childPhysicsWorld.inverse() * worldFrame;
        auto six = std::make_unique<btGeneric6DofSpring2Constraint>(
            parent, child, parentFrame, childFrame);
        for (int axisIndex = 0; axisIndex < 6; ++axisIndex)
          six->setLimit(axisIndex, 0, 0);

        const std::array<btVector3, 3> frameAxes{frameX, frameY, frameZ};
        struct AxisBinding {
          const PhPhysicsJointDesc *joint = nullptr;
          int axis = -1;
          btScalar sign = 1;
        };
        std::vector<AxisBinding> bindings;
        for (const auto *candidate : siblings) {
          const btVector3 candidateAxis = axisFor(*candidate);
          int localAxis = 0;
          btScalar alignment = candidateAxis.dot(frameAxes[0]);
          for (int i = 1; i < 3; ++i) {
            const btScalar value = candidateAxis.dot(frameAxes[i]);
            if (btFabs(value) > btFabs(alignment)) {
              localAxis = i;
              alignment = value;
            }
          }
          const int constraintAxis =
              localAxis +
              (candidate->type == PhPhysicsJointType::Hinge ? 3 : 0);
          if (candidate->lowerLimit != candidate->upperLimit) {
            const btScalar firstLimit = alignment * candidate->lowerLimit;
            const btScalar secondLimit = alignment * candidate->upperLimit;
            six->setLimit(constraintAxis, std::min(firstLimit, secondLimit),
                          std::max(firstLimit, secondLimit));
          } else {
            six->setLimit(constraintAxis, 1, -1);
          }
          bindings.push_back({candidate, constraintAxis,
                              alignment < 0 ? btScalar(-1) : btScalar(1)});
        }

        auto *sixPointer = six.get();
        world->addConstraint(sixPointer, !parent.isStaticObject());
        constraints.push_back(std::move(six));
        JointLoad &load = *loads.emplace_back(std::make_unique<JointLoad>());
        load.constraint = sixPointer;
        load.anchor = childAnchor;
        for (const auto &binding : bindings) {
          load.jointIds.push_back(binding.joint->jointId);
          if (canBreak(*binding.joint))
            load.ask(true);
          const btVector3 candidateAxis = axisFor(*binding.joint);
          jointConstraintsById[binding.joint->jointId] = {
              sixPointer,
              binding.joint->type,
              candidateAxis,
              childPhysicsWorld.getBasis().transpose() * candidateAxis,
              &parentIt->second,
              &childIt->second,
              binding.joint->initialPosition,
              binding.axis,
              binding.sign};
          if (binding.joint->damping > 0.0f ||
              binding.joint->frictionLoss > 0.0f)
            jointDamping.push_back(
                {binding.joint->type, &parentIt->second, &childIt->second,
                 childPhysicsWorld.getBasis().transpose() * candidateAxis,
                 btScalar(binding.joint->damping),
                 btScalar(binding.joint->frictionLoss)});
        }
        continue;
      }
      switch (joint.type) {
      case PhPhysicsJointType::Hinge: {
        const btTransform worldFrame = hingeFrame(worldAnchor, worldAxis);
        btTransform parentFrame = parentPhysicsWorld.inverse() * worldFrame;
        const btTransform childFrame = childPhysicsWorld.inverse() * worldFrame;
        if (joint.zero)
          parentFrame = parentPhysicsWorld.inverse() * childAtZero *
                        childBodyWorld.inverse() * worldFrame;
        auto hinge = std::make_unique<btHingeConstraint>(
            parent, child, parentFrame, childFrame, true);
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
        if (joint.swingLimit > 0.0f || joint.twistLimit > 0.0f) {
          const btTransform frame =
              jointFrame(toBullet(joint.anchor), bodyAxis);
          auto socket = std::make_unique<btConeTwistConstraint>(
              parent, child, parentPhysicsWorld.inverse() * childAtZero * frame,
              childPhysicsWorld.inverse() * childBodyWorld * frame);
          const auto limit = [](float angle) {
            return angle > 0.0f ? btScalar(angle) : btScalar(BT_LARGE_FLOAT);
          };
          socket->setLimit(limit(joint.swingLimit), limit(joint.swingLimit),
                           limit(joint.twistLimit));
          constraint = std::move(socket);
          break;
        }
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
        auto *constraintPointer = constraint.get();
        world->addConstraint(constraint.get(), !parent.isStaticObject());
        constraints.push_back(std::move(constraint));
        JointLoad &load = *loads.emplace_back(std::make_unique<JointLoad>());
        load.constraint = constraintPointer;
        load.anchor = childAnchor;
        load.jointIds.push_back(joint.jointId);
        load.ask(canBreak(joint));
        if ((joint.type == PhPhysicsJointType::Hinge ||
             joint.type == PhPhysicsJointType::Slider ||
             joint.type == PhPhysicsJointType::Ball) &&
            (joint.damping > 0.0f || joint.frictionLoss > 0.0f)) {
          jointDamping.push_back(
              {joint.type, &parentIt->second, &childIt->second,
               childPhysicsWorld.getBasis().transpose() * worldAxis,
               btScalar(joint.damping), btScalar(joint.frictionLoss)});
        }
        if (joint.type == PhPhysicsJointType::Hinge ||
            joint.type == PhPhysicsJointType::Slider)
          jointConstraintsById[joint.jointId] = {
              constraintPointer,
              joint.type,
              worldAxis,
              childPhysicsWorld.getBasis().transpose() * worldAxis,
              &parentIt->second,
              &childIt->second,
              joint.initialPosition};
      }
    }
  }

  void applyJointDamping(btScalar timestep) {
    for (const auto &joint : jointDamping) {
      auto &parent = *joint.parent->body;
      auto &child = *joint.child->body;
      if (joint.type == PhPhysicsJointType::Slider) {
        const btVector3 axis =
            child.getWorldTransform().getBasis() * joint.childLocalAxis;
        const btScalar relativeSpeed =
            (child.getLinearVelocity() - parent.getLinearVelocity()).dot(axis);
        if (btFabs(relativeSpeed) <= SIMD_EPSILON)
          continue;
        const btScalar inverseMass = parent.getInvMass() + child.getInvMass();
        if (inverseMass <= SIMD_EPSILON)
          continue;
        const btScalar requestedImpulse =
            (joint.damping * btFabs(relativeSpeed) + joint.frictionLoss) *
            timestep;
        const btScalar impulseMagnitude =
            std::min(requestedImpulse, btFabs(relativeSpeed) / inverseMass);
        const btVector3 impulse =
            axis * (relativeSpeed < btScalar(0) ? -impulseMagnitude
                                                : impulseMagnitude);
        child.applyCentralImpulse(-impulse);
        parent.applyCentralImpulse(impulse);
        child.activate(true);
        parent.activate(true);
        continue;
      }
      btVector3 relativeVelocity =
          child.getAngularVelocity() - parent.getAngularVelocity();
      if (joint.type == PhPhysicsJointType::Hinge) {
        const btVector3 axis =
            child.getWorldTransform().getBasis() * joint.childLocalAxis;
        relativeVelocity = axis * relativeVelocity.dot(axis);
      }
      const btScalar speed = relativeVelocity.length();
      if (speed <= SIMD_EPSILON)
        continue;

      const btVector3 direction = relativeVelocity / speed;
      const btScalar inverseEffectiveInertia =
          parent.computeAngularImpulseDenominator(direction) +
          child.computeAngularImpulseDenominator(direction);
      if (inverseEffectiveInertia <= SIMD_EPSILON)
        continue;
      const btScalar requestedImpulse =
          (joint.damping * speed + joint.frictionLoss) * timestep;
      const btScalar impulseMagnitude =
          std::min(requestedImpulse, speed / inverseEffectiveInertia);
      const btVector3 impulse = direction * impulseMagnitude;
      child.applyTorqueImpulse(-impulse);
      parent.applyTorqueImpulse(impulse);
      child.activate(true);
      parent.activate(true);
    }
  }

  void stabilizeCompoundJointVelocities() {
    constexpr btScalar maximumHingeSpeed = btScalar(16);
    constexpr btScalar maximumSliderSpeed = btScalar(0.5);
    const bool hasClosedCable =
        std::ranges::any_of(deformablesById, [](const auto &entry) {
          const auto &deformable = entry.second;
          return deformable.dimension == 1 && deformable.pins.empty() &&
                 deformable.body->m_nodes.size() >= 3 &&
                 deformable.body->m_links.size() ==
                     deformable.body->m_nodes.size();
        });
    if (!hasClosedCable)
      return;
    for (const auto &[_, joint] : jointConstraintsById) {
      if (joint.sixDofAxis < 0 || !joint.parent || !joint.child ||
          joint.child->capsuleColliders.empty())
        continue;
      if (joint.type == PhPhysicsJointType::Slider) {
        const btVector3 parentVelocity =
            joint.parent->body->getLinearVelocity();
        const btScalar relativeSpeed =
            std::clamp((joint.child->body->getLinearVelocity() - parentVelocity)
                           .dot(joint.axis),
                       -maximumSliderSpeed, maximumSliderSpeed);
        joint.child->body->setLinearVelocity(parentVelocity +
                                             joint.axis * relativeSpeed);
        continue;
      }
      if (joint.type != PhPhysicsJointType::Hinge)
        continue;
      const btVector3 parentVelocity = joint.parent->body->getAngularVelocity();
      const btScalar relativeSpeed =
          std::clamp((joint.child->body->getAngularVelocity() - parentVelocity)
                         .dot(joint.axis),
                     -maximumHingeSpeed, maximumHingeSpeed);
      joint.child->body->setAngularVelocity(parentVelocity +
                                            joint.axis * relativeSpeed);

      auto &body = *joint.child->body;
      const btVector3 currentAxis =
          body.getWorldTransform().getBasis() * joint.childLocalAxis;
      if (currentAxis.length2() <= SIMD_EPSILON ||
          joint.axis.length2() <= SIMD_EPSILON)
        continue;
      const btQuaternion correction =
          shortestArcQuat(currentAxis.normalized(), joint.axis.normalized());
      if (btFabs(correction.w()) >= btScalar(1) - btScalar(1.0e-7))
        continue;
      btTransform transform = body.getWorldTransform();
      transform.setRotation(
          (correction * transform.getRotation()).normalized());
      body.setWorldTransform(transform);
      if (body.getMotionState())
        body.getMotionState()->setWorldTransform(transform);
      world->updateSingleAabb(&body);
    }
  }

  void collectContacts() {
    tactileContacts.clear();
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
        event.penetration =
            std::max(0.0f, -static_cast<float>(point.getDistance()));
        tactileContacts.push_back(event);
        contactEvents.push_back(std::move(event));
        break;
      }
    }
  }

  PhPhysicsWorldDesc desc;
  CollisionFilter collisionFilter;
  std::unique_ptr<btSoftBodyRigidBodyCollisionConfiguration>
      collisionConfiguration;
  std::unique_ptr<btCollisionDispatcher> dispatcher;
  std::unique_ptr<btBroadphaseInterface> broadphase;
  std::unique_ptr<btSequentialImpulseConstraintSolver> solver;
  std::unique_ptr<btDefaultSoftBodySolver> softSolver;
  std::unique_ptr<btSoftRigidDynamicsWorld> world;
  std::unordered_map<std::string, BodyRecord> bodiesById;
  std::unordered_map<std::string, DeformableRecord> deformablesById;
  std::unordered_map<const btCollisionObject *, std::string> bodiesByObject;
  std::vector<std::unique_ptr<btTypedConstraint>> constraints;
  std::vector<TendonLeg> tendonLegs;
  std::vector<SpatialTendonActuator> spatialTendonActuators;
  std::vector<SliderCrankActuator> sliderCrankActuators;
  std::unordered_map<std::string, SpatialTendonState> spatialTendonStates;
  std::unordered_map<std::string, JointConstraintRecord> jointConstraintsById;
  std::vector<std::unique_ptr<JointLoad>> loads;
  std::unordered_set<std::string> brokenJoints;
  PhPhysicsBodyChanges bodyChanges;
  PhPhysicsHits hits;
  bool tellsHits = false;
  std::vector<JointDampingRecord> jointDamping;
  std::vector<JointActuatorRecord> jointActuators;
  // A Wrench actuator's push, in its body's frame (rebuilt each sync, applied
  // each substep).
  struct BodyWrench {
    BodyRecord *body = nullptr;
    btVector3 point;
    btVector3 force;
    btVector3 torque;
  };
  std::vector<BodyWrench> bodyWrenches;
  std::vector<JointCouplingRecord> jointCouplings;
  std::unordered_map<std::string, btScalar> adhesionForceByBody;
  HeldShapes making;
  struct Ground {
    std::string shapeId;
    std::shared_ptr<const PhHeightField> heights; // what `values` are from
    std::vector<float> values;
  };
  std::vector<std::unique_ptr<Ground>> grounds;
  std::unordered_map<std::string, PhCollisionShapeDesc> shapesById;
  // Of the meshes that are told of.
  std::unordered_map<std::shared_ptr<const PhMesh3d>, HullPoints> hulls;
  std::unordered_map<std::string, PhPhysicsMaterialDesc> materialsById;
  std::unordered_map<std::string, std::vector<PhPhysicsColliderDesc>>
      collidersByBodyId;
  std::unordered_set<const BodyRecord *> deformableContactActuatedBodies;
  std::unordered_set<const BodyRecord *> deformableContactDrivenBodies;
  std::vector<PhPhysicsContactEvent> contactEvents;
  std::vector<PhPhysicsContactEvent> tactileContacts;
  std::vector<PhPhysicsTactileSensorDesc> tactileSensors;
  uint64_t topology = 0;
  uint64_t shapesKey = 0;
  uint64_t structure = 0; // of the snapshot it has
  bool customCollisionOnly = false;
  bool denseVolumetricDeformable = false;
};

PhBulletWorld::PhBulletWorld(const PhPhysicsWorldDesc &desc)
    : _impl(std::make_unique<Impl>(desc)) {
  retainSurfaceCallback();
}

PhBulletWorld::~PhBulletWorld() {
  _impl.reset();
  releaseSurfaceCallback();
}

void PhBulletWorld::rebuild(const PhPhysicsSceneSnapshot &snapshot) {
  _impl->rebuildFromSnapshot(snapshot);
}

void PhBulletWorld::syncFromScene(const PhPhysicsSceneSnapshot &snapshot) {
  // Nothing but how the bodies move, and what moves them, is another.
  const bool isSame =
      snapshot.structure && snapshot.structure == _impl->structure;
  if (!isSame) {
    const uint64_t shapes = shapesOf(snapshot);
    if ((_impl->topology != topologyOf(snapshot) &&
         !_impl->changeBodies(snapshot)) ||
        (_impl->shapesKey != shapes && !_impl->changeShapes(snapshot)) ||
        !_impl->breakJoints(snapshot)) {
      _impl->rebuildFromSnapshot(snapshot);
      _impl->kick(snapshot);
      return;
    }
    if (std::exchange(_impl->shapesKey, shapes) != shapes)
      _impl->bodyChanges.take(snapshot);
  }
  _impl->structure = snapshot.structure;
  _impl->desc = snapshot.world;
  if (!isSame) {
    _impl->changeGrounds(snapshot);
    for (auto &load : _impl->loads)
      load->ask(std::ranges::any_of(snapshot.joints, [&](const auto &joint) {
        return Impl::canBreak(joint) &&
               std::ranges::count(load->jointIds, joint.jointId) > 0;
      }));
  }
  _impl->collisionFilter.setMode(snapshot.world.collisionFilterMode);
  _impl->world->setGravity(toBullet(snapshot.world.gravity));
  _impl->world->getWorldInfo().m_gravity = toBullet(snapshot.world.gravity);
  _impl->createJointCouplings(snapshot);
  _impl->configureJointActuators(snapshot);
  _impl->configureSpatialTendonActuators(snapshot);
  _impl->configureSliderCrankActuators(snapshot);
  _impl->captureAdhesion(snapshot);
  for (const auto &deformable : snapshot.deformables)
    if (const auto found = _impl->deformablesById.find(deformable.deformableId);
        found != _impl->deformablesById.end())
      found->second.pulls = deformable.pulls;
  for (const auto &bodyDesc : snapshot.bodies) {
    auto recordIt = _impl->bodiesById.find(bodyDesc.bodyId);
    if (recordIt == _impl->bodiesById.end())
      continue;
    auto &body = *recordIt->second.body;
    if (isSame && bodyDesc.motion == PhPhysicsBodyMotion::Dynamic) {
      recordIt->second.fluidDesc.pull = bodyDesc.pull;
      continue;
    }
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
  _impl->kick(snapshot);
}

void PhBulletWorld::step(double fixedDt) {
  if (fixedDt <= 0.0)
    return;
  const int steps = phPhysicsSubstepCount(
      _impl->desc, fixedDt, _impl->denseVolumetricDeformable ? 0.004 : 0.002);
  const btScalar timestep = static_cast<btScalar>(fixedDt / steps);
  // What no soft body has been near for a while.
  if (!_impl->deformablesById.empty())
    _impl->world->getWorldInfo().m_sparsesdf.GarbageCollect();
  for (int step = 0; step < steps; ++step) {
    _impl->applyFluidForces();
    _impl->applyPulls(timestep);
    _impl->applyDeformablePulls(timestep);
    _impl->applyDeformablePins();
    _impl->applyDeformableFluidDrag(timestep);
    _impl->applyDeformableWind(timestep);
    _impl->applyDeformableDamping(timestep);
    _impl->applyJointActuators(timestep);
    _impl->applySpatialTendonActuators(timestep);
    _impl->applySliderCrankActuators();
    _impl->solveTendons(timestep);
    _impl->captureDeformableContactState();
    _impl->world->stepSimulation(timestep, 0, timestep);
    _impl->measureLoads();
    _impl->takeHits();
    _impl->stabilizeCompoundJointVelocities();
    _impl->resolveSphereDeformableContacts();
    _impl->resolveCapsuleFaceDeformableContacts();
    _impl->resolveCapsuleDeformableContacts(timestep);
    _impl->stabilizeClosedCableLoops();
    _impl->resolveBoxDeformableContacts();
    _impl->stabilizeBoxesInDeformableGrips(timestep);
    _impl->applyInterpolatedShapeMatching(timestep);
    _impl->enforceLocalDeformableVolumes(timestep);
    // Shape and volume recovery can pull a corrected surface back through a
    // capsule. Restore separation without applying the contact impulse twice.
    _impl->resolveCapsuleFaceDeformableContacts(false);
    _impl->resolveCapsuleDeformableContacts(timestep, false);
    // Radial shape recovery runs after contact response and can pull its
    // surface back into a box. A final position-only pass restores separation
    // without applying the collision impulse twice.
    _impl->resolveBoxDeformableContacts(true, false);
    _impl->resolveMeshDeformableContacts(timestep);
    _impl->resolvePlaneDeformableContacts(timestep);
    // Plane projection can move an angled capsule back into the deformable.
    // Restore capsule separation after the plane pass.
    _impl->resolveCapsuleFaceDeformableContacts(false);
    _impl->resolveCapsuleDeformableContacts(timestep, false);
    _impl->applyJointDamping(timestep);
    _impl->applyJointCouplings(timestep);
    _impl->applyAdhesion(timestep);
    _impl->applyDeformablePins();
    _impl->stabilizeCompoundJointVelocities();
    _impl->stabilizeClosedCableLoops();
  }
  _impl->collectContacts();
}

void PhBulletWorld::writeBack(PhPhysicsWriteBack &out) {
  _impl->hits.take(out.hits);
  for (auto &load : _impl->loads) {
    if (load->canBreak)
      for (const std::string &id : load->jointIds)
        out.joints.push_back({id, load->force, load->torque});
    load->force = load->torque = 0.0f;
  }
  out.bodies.reserve(out.bodies.size() + _impl->bodiesById.size());
  for (const auto &[_, record] : _impl->bodiesById) {
    if (record.motion == PhPhysicsBodyMotion::Static)
      continue;
    PhPhysicsBodyWriteBack &body = out.bodies.emplace_back();
    body.bodyId = record.bodyId;
    body.nodeId = record.nodeId;
    body.worldTransform =
        toPh(record.body->getWorldTransform() * record.bodyToPhysics.inverse());
    body.transformIsWorld = true;
    body.hasTransform = true;
    body.linearVelocity = toPh(record.body->getLinearVelocity());
    body.angularVelocity = toPh(record.body->getAngularVelocity());
    body.hasVelocity = true;
  }
  for (const auto &[_, record] : _impl->deformablesById) {
    PhPhysicsDeformableWriteBack deformable;
    deformable.deformableId = record.deformableId;
    deformable.nodeId = record.nodeId;
    deformable.worldVertices.reserve(
        static_cast<size_t>(record.body->m_nodes.size()));
    for (int i = 0; i < record.body->m_nodes.size(); ++i)
      deformable.worldVertices.push_back(toPh(record.body->m_nodes[i].m_x));
    out.deformables.push_back(std::move(deformable));
  }
  for (const auto &sensorDesc : _impl->tactileSensors) {
    auto body = _impl->bodiesById.find(sensorDesc.bodyId);
    if (body == _impl->bodiesById.end())
      continue;
    PhPhysicsTactileSensorWriteBack sensor;
    sensor.sensorId = sensorDesc.sensorId;
    sensor.nodeId = sensorDesc.nodeId;
    const PhTransformf bodyWorld = toPh(body->second.body->getWorldTransform() *
                                        body->second.bodyToPhysics.inverse());
    sensor.values =
        phPhysicsSampleTactile(sensorDesc, bodyWorld, _impl->tactileContacts);
    out.tactileSensors.push_back(std::move(sensor));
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
