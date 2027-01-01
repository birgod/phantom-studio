#include "scene/3d/PhPhysicsReader3d.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhObjectChanges.hpp"
#include "core/PhObjectRegistry.hpp"
#include "math/PhAABB.hpp"
#include "render/PhForceSampler.hpp"
#include "resource/3d/PhCollisionShapeResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPhysicsMaterialResource.hpp"
#include "scene/3d/PhManyBodies3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhParticleSurroundings3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhWaterFloat3d.hpp"
#include "scene/3d/components/physics/PhActuatorComponent3d.hpp"
#include "scene/3d/components/physics/PhColliderComponent3d.hpp"
#include "scene/3d/components/physics/PhDeformableComponent3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"
#include "scene/3d/components/physics/PhJointCouplingComponent3d.hpp"
#include "scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/3d/components/physics/PhSimulatedShape3d.hpp"
#include "scene/3d/components/physics/PhTactileSensorComponent3d.hpp"
#include "scene/3d/components/physics/PhTendonComponent3d.hpp"

#include <algorithm>
#include <atomic>
#include <iterator>
#include <map>
#include <optional>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

// Puts values where they were told before, and notes whether any is another.
struct PhPhysicsReader3d::Told {
  bool isOther = false;
  uint64_t settings = 0;
  bool isNew = true;     // nothing was told yet
  bool withNames = true; // the ids of nodes and components may be others
  bool isAll = true;     // it is not known what changed
  // More of a body than where it is.
  bool hasBodies = false;
  bool hasSettings = false;      // other values in them, or other ones:
  bool hasOtherSettings = false; // that

  template <typename T> void operator()(T &held, const T &value) {
    if (held == value)
      return;
    held = value;
    isOther = true;
  }
  void operator()(std::shared_ptr<PhPhysicsSettingsResource> &held,
                  const PhRef<PhPhysicsSettingsResource> &value) {
    if (held == value.shared())
      return;
    held = value.shared();
    isOther = hasSettings = hasOtherSettings = true;
  }
  // A backend may go by what is in them, not only by which they are.
  void add(const std::shared_ptr<PhPhysicsSettingsResource> &one) {
    if (one)
      settings += one->propertyRevision();
  }
};

namespace {

template <typename... Kinds> bool isAnyOf(const PhComponent &component) {
  return (dynamic_cast<const Kinds *>(&component) || ...);
}

bool isPhysical(const PhComponent &component) {
  return isAnyOf<PhColliderComponent3d, PhRigidBodyComponent3d,
                 PhJointComponent3d, PhActuatorComponent3d, PhTendonComponent3d,
                 PhJointCouplingComponent3d, PhSimulatedShape3d,
                 PhTactileSensorComponent3d, PhManyBodies3d,
                 PhPhysicsWorldComponent3d>(component);
}

bool hasPhysics(const PhSceneNode &node) {
  for (size_t i = 0; i < node.componentCount(); ++i)
    if (isPhysical(*node.nodeComponentAt(i)))
      return true;
  for (size_t i = 0; i < node.childCount(); ++i)
    if (hasPhysics(*node.childNode(i)))
      return true;
  return false;
}

template <typename Component> bool takesPart(const Component &component) {
  return component.isEnabled() &&
         !component.hasFlag(PhComponentFlag::EditorOnly);
}

// None round what has no end.
PhAABB boxOf(const PhCollisionShapeDesc &shape) {
  PhAABB box;
  const auto reach = [&](const PhVector3f &half) {
    box.expand(PhVector3f(half * -1.0f));
    box.expand(half);
  };
  switch (shape.type) {
  case PhCollisionShapeType::Box:
  case PhCollisionShapeType::Ellipsoid:
    reach(shape.halfExtents);
    break;
  case PhCollisionShapeType::Sphere:
    reach({shape.radius, shape.radius, shape.radius});
    break;
  case PhCollisionShapeType::Capsule:
  case PhCollisionShapeType::Cylinder:
    reach({shape.radius, shape.height * 0.5f, shape.radius});
    break;
  case PhCollisionShapeType::ConvexHull:
  case PhCollisionShapeType::TriangleMesh:
    if (shape.mesh)
      box = shape.mesh->localBounds();
    break;
  case PhCollisionShapeType::Plane:
  case PhCollisionShapeType::HeightField:
    break;
  }
  return box;
}

// Where a node is in the frame of the one its body is on. Composed from *local*
// transforms rather than bodyWorld^-1 * world: the latter is mathematically the
// same but carries float noise from the body's world pose, which makes this
// frame jitter every render-interpolated frame and spuriously rebuilds a
// backend's compiled model (resetting the simulation).
//
// The body's frame has no scale: what is in it is as far from it, and as large
// (PhTransformf::scale), as `scale`, its node's, makes it.
PhTransformf inBody(const PhNode3d &node, const PhNode3d &bodyNode,
                    const PhVector3f &scale, const PhTransformf &own) {
  PhMatrix4f relative = own.toMatrix();
  PhQuaternionf turned = own.rotation();
  for (const PhNode3d *n = &node; n && n != &bodyNode; n = n->parent()) {
    relative = n->transform().toMatrix() * relative;
    turned = n->transform().rotation() * turned;
  }
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 4; ++column)
      relative(row, column) *= scale(row);
  return phPhysicsPlace(relative, turned);
}

// Where a node with a body is, and how it is turned. What mirrors it is in its
// scale, along the axes its node says, or it would be another turn here than
// there; along x when it is one above it that does.
PhTransformf frameOf(const PhNode3d &node, const PhMatrix4f &world) {
  PhVector3f sign(1.0f, 1.0f, 1.0f);
  for (int axis = 0; axis < 3; ++axis)
    if (node.transform().scale()(axis) < 0.0f)
      sign(axis) = -1.0f;
  if (world.toEigen().topLeftCorner<3, 3>().determinant() *
          sign.toEigen().prod() <
      0.0f)
    sign(0) *= -1.0f;
  PhTransformf frame(world);
  if (sign == PhVector3f(1.0f, 1.0f, 1.0f))
    return frame;
  const PhVector3f scale = frame.scale().cwiseProduct(sign);
  PhMatrix4f upright = world;
  for (int row = 0; row < 3; ++row)
    for (int axis = 0; axis < 3; ++axis)
      upright(row, axis) *= sign(axis);
  frame = PhTransformf(upright);
  frame.setScale(scale);
  return frame;
}

template <typename Told>
void tellBody(const PhNode3d &node, const PhRigidBodyComponent3d &body,
              PhPhysicsBodyDesc &desc, Told &told) {
  if (told.withNames) {
    told(desc.bodyId, body.id());
    told(desc.nodeId, node.id());
  }
  told(desc.motion, body.effectiveMotionType());
  told(desc.mass, body.mass());
  told(desc.centerOfMass, body.centerOfMass());
  told(desc.inertiaDiagonal, body.inertiaDiagonal());
  told(desc.inertiaRotation, body.inertiaRotation());
  told(desc.gravityScale, body.gravityScale());
  told(desc.linearDamping, body.linearDamping());
  told(desc.angularDamping, body.angularDamping());
  told(desc.lockFlags, body.lockFlags());
  told(desc.continuousCollision, body.continuousCollision());
  told(desc.sleepEnabled, body.sleepEnabled());
  told(desc.startAsleep, body.startAsleep());
  told(desc.collisionExclusions, body.collisionExclusions());
  told(desc.fluidModel, body.fluidModel());
  told(desc.buoyancyScale, body.buoyancyScale());
  told(desc.bluntDrag, body.bluntDrag());
  told(desc.slenderDrag, body.slenderDrag());
  told(desc.angularDrag, body.fluidAngularDrag());
  told(desc.kuttaLift, body.kuttaLift());
  told(desc.magnusLift, body.magnusLift());
  told(desc.fluidSemiAxes, body.fluidSemiAxes());
  told(desc.fluidCenter, body.fluidCenter());
  told(desc.fluidRotation, body.fluidRotation());
  told(desc.settings, body.settings());
  told(desc.fluidDensity, body.fluidDensity());
  told(desc.fluidViscosity, body.fluidViscosity());
}

void tellVelocities(const PhRigidBodyComponent3d &body,
                    PhPhysicsBodyDesc &desc) {
  desc.linearVelocity = body.linearVelocity();
  desc.angularVelocity = body.angularVelocity();
}

// All but where it is and what it is made of.
template <typename Told>
void tellCollider(const PhNode3d &node, const PhColliderComponent3d &collider,
                  PhPhysicsColliderDesc &desc, Told &told) {
  if (told.withNames) {
    told(desc.colliderId, collider.id());
    told(desc.nodeId, node.id());
  }
  told(desc.trigger, collider.isTrigger());
  told(desc.contactMargin, collider.contactMargin());
  told(desc.settings, collider.settings());
  told(desc.surfaceLinearVelocity, collider.surfaceLinearVelocity());
  told(desc.surfaceAngularVelocity, collider.surfaceAngularVelocity());
  told(desc.layer, collider.layer());
  told(desc.mask, collider.mask());
}

template <typename Told>
void tellShape(const PhCollisionShapeResource &shape,
               PhCollisionShapeDesc &desc, Told &told) {
  told(desc.shapeId, shape.id());
  told(desc.type, shape.shapeType());
  told(desc.halfExtents, shape.halfExtents());
  told(desc.radius, shape.radius());
  told(desc.height, shape.height());
  const auto mesh = shape.mesh();
  const auto met = shape.collisionMesh();
  told(desc.meshId, mesh.get() ? mesh->id() : met ? shape.id() : std::string());
  // What it collides with, which for a detailed mesh is a simplified one
  // (PhCollisionShapeResource::simplifyError).
  told(desc.mesh, met);
  told(desc.heights, shape.heightField());
}

// As it is named when it is that many times as large.
std::string sizedId(const std::string &id, const PhVector3f &size) {
  PhCollisionShapeDesc named;
  named.shapeId = id;
  named.type = PhCollisionShapeType::Plane; // of which only the name counts
  PhCollisionShapeSize().apply(named, size);
  return named.shapeId;
}

template <typename Told>
void tellMaterial(const PhPhysicsMaterialResource &material,
                  PhPhysicsMaterialDesc &desc, Told &told) {
  told(desc.materialId, material.id());
  told(desc.contactDimensions, material.contactDimensions());
  told(desc.friction, material.friction());
  told(desc.torsionalFriction, material.torsionalFriction());
  told(desc.rollingFriction, material.rollingFriction());
  told(desc.restitution, material.restitution());
  told(desc.density, material.density());
  told(desc.settings, material.settings());
}

PhPhysicsJointDesc describe(const PhJointComponent3d &joint,
                            const PhRigidBodyComponent3d &body) {
  PhPhysicsJointDesc desc;
  desc.jointId = joint.id();
  desc.bodyId = body.id();
  if (auto connected = joint.connectedBody().get())
    desc.connectedBodyId = connected->id();
  desc.type = joint.jointType();
  desc.anchor = joint.anchor();
  desc.axis = joint.axis();
  desc.lowerLimit = joint.lowerLimit();
  desc.upperLimit = joint.upperLimit();
  desc.swingLimit = joint.swingLimit();
  desc.twistLimit = joint.twistLimit();
  desc.motorEnabled = joint.isMotorEnabled();
  desc.motorTarget = joint.motorTarget();
  desc.motorStrength = joint.motorStrength();
  desc.damping = joint.damping();
  desc.stiffness = joint.stiffness();
  desc.springReference = joint.springReference();
  desc.springYield = joint.springYield();
  desc.armature = joint.armature();
  desc.frictionLoss = joint.frictionLoss();
  desc.initialPosition = joint.initialPosition();
  desc.breakForce = joint.breakForce();
  desc.breakTorque = joint.breakTorque();
  desc.broken = joint.isBroken();
  desc.settings = joint.settings().shared();
  return desc;
}

std::optional<PhPhysicsActuatorDesc>
describe(const PhActuatorComponent3d &actuator, const PhNode3d &node) {
  // Whichever transmission the actuator is wired to; without one it drives
  // nothing and is not a constraint on the simulation.
  PhPhysicsActuatorDesc desc;
  const auto &sliderCrank = actuator.sliderCrank();
  if (!sliderCrank.crankBodyId.empty() && !sliderCrank.sliderBodyId.empty()) {
    desc.target = PhPhysicsActuatorTarget::SliderCrank;
    desc.sliderCrank = sliderCrank;
  } else if (auto *tendon = actuator.targetTendon().get()) {
    desc.target = PhPhysicsActuatorTarget::Tendon;
    desc.targetId = tendon->id();
  } else if (auto *targetBody = actuator.targetBody().get()) {
    desc.target = PhPhysicsActuatorTarget::Body;
    desc.targetId = targetBody->id();
    desc.forceGear = actuator.forceGear();
    desc.torqueGear = actuator.torqueGear();
    if (targetBody->node() && (desc.forceGear.squaredNorm() > 0.0f ||
                               desc.torqueGear.squaredNorm() > 0.0f)) {
      desc.target = PhPhysicsActuatorTarget::Wrench;
      desc.wrenchFrame = PhTransformf(
          targetBody->node()->worldMatrix().inverse() * node.worldMatrix());
    }
  } else if (auto *joint = actuator.targetJoint().get()) {
    desc.target = PhPhysicsActuatorTarget::Joint;
    desc.targetId = joint->id();
  } else if (auto *deformable = actuator.targetDeformable().get()) {
    desc.target = PhPhysicsActuatorTarget::DeformableTwist;
    desc.targetId = deformable->id();
    desc.twistEdge = actuator.twistEdge();
  } else {
    return std::nullopt;
  }
  desc.actuatorId = actuator.id();
  desc.type = actuator.actuatorType();
  desc.gear = actuator.gear();
  desc.gain = actuator.gain();
  desc.damping = actuator.damping();
  desc.bias = actuator.bias();
  desc.muscle = actuator.muscle();
  desc.ctrlMin = actuator.controlMin();
  desc.ctrlMax = actuator.controlMax();
  desc.forceMin = actuator.forceMin();
  desc.forceMax = actuator.forceMax();
  desc.noLoadSpeed = actuator.noLoadSpeed();
  desc.settings = actuator.settings().shared();
  desc.control = actuator.control();
  return desc;
}

std::optional<PhPhysicsTendonDesc> describe(const PhTendonComponent3d &tendon) {
  PhPhysicsTendonDesc desc;
  // A fixed tendon couples joints instead of measuring a path.
  if (!tendon.jointTerms().empty()) {
    desc.jointTerms = tendon.jointTerms();
  } else {
    // A cord needs both ends; a partly-authored one is not a constraint.
    const auto &attachments = tendon.attachments();
    if (attachments.size() < 2 ||
        std::ranges::any_of(attachments, [](const auto &attachment) {
          return attachment.bodyId.empty();
        }))
      return std::nullopt;
    desc.attachments = attachments;
  }
  desc.tendonId = tendon.id();
  desc.minLength = tendon.minLength();
  desc.maxLength = tendon.maxLength();
  desc.stiffness = tendon.stiffness();
  desc.damping = tendon.damping();
  desc.springMinLength = tendon.springMinLength();
  desc.springMaxLength = tendon.springMaxLength();
  desc.springYield = tendon.springYield();
  desc.tensionReference = tendon.tensionReference();
  desc.settings = tendon.settings().shared();
  desc.frictionSettings = tendon.frictionSettings().shared();
  return desc;
}

std::optional<PhPhysicsJointCouplingDesc>
describe(const PhJointCouplingComponent3d &coupling) {
  auto *jointA = coupling.jointA().get();
  if (!jointA)
    return std::nullopt; // a coupling needs at least the first joint
  PhPhysicsJointCouplingDesc desc;
  desc.couplingId = coupling.id();
  desc.jointId1 = jointA->id();
  if (auto *jointB = coupling.jointB().get())
    desc.jointId2 = jointB->id();
  desc.polycoef = coupling.polycoef();
  desc.settings = coupling.settings().shared();
  return desc;
}

uint64_t nextStructure() {
  static std::atomic<uint64_t> last{0};
  return ++last;
}

} // namespace

PhPhysicsReader3d::PhPhysicsReader3d()
    : _snapshot(std::make_shared<PhPhysicsSceneSnapshot>()) {}

PhPhysicsReader3d::~PhPhysicsReader3d() = default;

void PhPhysicsReader3d::forget() { _scene = 0; }

const std::shared_ptr<PhPhysicsSceneSnapshot> &
PhPhysicsReader3d::read(const PhScene3d &scene,
                        const PhPhysicsWorldComponent3d &world,
                        double seconds) {
  _seconds = seconds;
  const auto worlds = scene.physicsWorlds();
  const PhPhysicsWorldComponent3d *first =
      worlds.empty() ? nullptr : worlds.front();
  const bool isSame =
      _world == &world && _default == first && _scene == scene.serial();
  _world = &world;
  _default = first;
  // ⚠️ Taken before anything is read: what changes meanwhile is told of again.
  _changed.clear();
  _isToldOfAll = PhObjectChanges::since(_changesUntil, _changed);
  // Always asked, to be up to date with the changes.
  if (isOther(scene) || !isSame || !tell(scene, false)) {
    _scene = scene.serial();
    find(scene);
    tell(scene, true);
  }
  return _snapshot;
}

// Whether something was done to the tree that physics is to know of.
bool PhPhysicsReader3d::isOther(const PhScene3d &scene) {
  _changes.clear();
  const bool isKnown = scene.treeChanges().since(_tree, _changes);
  if (!scene.stateChanges().since(_state, _changes) || !isKnown)
    return true;
  return std::ranges::any_of(_changes, [&](const PhTreeChange &change) {
    if (_nodes.contains(change.serial))
      return true;
    const PhSceneNode *node = change.isThere ? change.find() : nullptr;
    return node && hasPhysics(*node);
  });
}

void PhPhysicsReader3d::find(const PhScene3d &scene) {
  *_snapshot = {};
  _nodes.clear();
  _hasRoles = false;
  _bodies.clear();
  _colliders.clear();
  // What was made of a mesh for one of another size stays what a backend was
  // given.
  using Made = std::tuple<uint64_t, float, float, float>;
  std::map<Made, PhCollisionShapeSize> before;
  for (ShapeAt &one : _shapes)
    if (!(one.size == PhVector3f(1.0f, 1.0f, 1.0f)))
      before.emplace(Made(one.serial, one.size.x(), one.size.y(), one.size.z()),
                     std::move(one.sized));
  _shapes.clear();
  _materials.clear();
  _under.clear();
  _copies.clear();
  _sensors.clear();
  _joints.clear();
  _actuators.clear();
  _tendons.clear();
  _couplings.clear();
  _soft.clear();
  const PhNode3d *root = scene.rootNode();
  _nodes.insert(root->serial());
  if (root->isActive())
    for (size_t child = 0; child < root->childCount(); ++child)
      if (PhNode3d *node = root->getChild(child))
        findUnder(*node, -1, _default);
  _under.push_back({.node = root->serial(),
                    .lastBody = static_cast<uint32_t>(_bodies.size())});

  for (BodyAt &at : _bodies)
    takeScale(at);
  // A shape or material that several colliders have is told of by the first;
  // of each size a shape has, there is one.
  using Sized = std::tuple<std::string, float, float, float>;
  std::map<Sized, uint32_t> shapes;
  std::unordered_set<std::string> materials;
  for (ColliderAt &at : _colliders) {
    takePlace(at);
    if (const auto shape = at.collider->met(); shape.get()) {
      at.shape = shape->serial();
      const PhVector3f &size = at.local.scale();
      const auto [known, isFirst] =
          shapes.try_emplace(Sized(shape->id(), size.x(), size.y(), size.z()),
                             static_cast<uint32_t>(_shapes.size()));
      if (isFirst) {
        at.tellsShape = static_cast<int>(_shapes.size());
        ShapeAt &told = _shapes.emplace_back();
        told.shape = shape.get();
        told.size = size;
        told.serial = at.shape;
        if (const auto made =
                before.find(Made(told.serial, size.x(), size.y(), size.z()));
            made != before.end())
          told.sized = std::move(made->second);
      }
      ++_shapes[known->second].users;
    }
    if (const auto material = at.collider->material(); material.get()) {
      at.material = material->serial();
      if (materials.insert(material->id()).second) {
        at.tellsMaterial = static_cast<int>(_materials.size());
        _materials.push_back(material.get());
      }
    }
  }
}

// `body` is the nearest rigid body at or above the node, or -1. A
// collider carries this owner and states its transform in the body's frame, so
// a collider on a child (e.g. a geom node under a body) follows edits to its
// own node instead of being pinned to the body.
void PhPhysicsReader3d::findUnder(PhNode3d &node, int body,
                                  const PhPhysicsWorldComponent3d *world) {
  // Every one above is active, as the walk has come here.
  if (!node.isActive() || node.hasFlag(PhNodeFlag::EditorOnly))
    return;

  Under under{.node = node.serial(),
              .body = static_cast<uint32_t>(_bodies.size()),
              .collider = static_cast<uint32_t>(_colliders.size())};
  const int above = body;
  PhRigidBodyComponent3d *own = nullptr;
  PhManyBodies3d *copies = nullptr; // that stand for the node
  const PhPhysicsWorldComponent3d *ownWorld = nullptr;
  bool isAny = false;
  for (size_t i = 0; i < node.componentCount(); ++i) {
    PhComponent *one = node.nodeComponentAt(i);
    if (!isPhysical(*one))
      continue;
    isAny = true;
    if (auto *rigid = dynamic_cast<PhRigidBodyComponent3d *>(one)) {
      if (!own)
        own = rigid;
    } else if (auto *many = dynamic_cast<PhManyBodies3d *>(one)) {
      if (!copies && many->standsForNode() && takesPart(*one))
        copies = many;
    } else if (const auto *other =
                   dynamic_cast<PhPhysicsWorldComponent3d *>(one)) {
      if (!ownWorld && other->isEnabled())
        ownWorld = other;
    }
  }
  if (isAny)
    for (const PhNode3d *n = &node; n && _nodes.insert(n->serial()).second;
         n = n->parent())
      ;
  if (ownWorld)
    world = ownWorld;

  // What another world owns, its own snapshot picks up. Descendants may still
  // belong here, so the walk continues with the same inherited body.
  if (isAny && world == _world) {
    const bool hasBody = own && takesPart(*own);
    // Beside Copy Bodies, what the body and the colliders say goes for each of
    // the copies, and the node itself is no body.
    const size_t copiesAt = _copies.size();
    if (copies) {
      _copies.push_back({copies, hasBody ? own : nullptr, &node, {}});
    } else if (hasBody) {
      body = static_cast<int>(_bodies.size());
      BodyAt &at = _bodies.emplace_back();
      at.body = own;
      at.node = &node;
      at.collider = under.collider;
    }
    for (size_t i = 0; i < node.componentCount(); ++i) {
      PhComponent *one = node.nodeComponentAt(i);
      if (!takesPart(*one))
        continue;
      if (auto *many = dynamic_cast<PhManyBodies3d *>(one)) {
        if (!many->standsForNode())
          _copies.push_back(
              {many, body >= 0 ? _bodies[body].body : nullptr, &node, {}});
      } else if (auto *collider = dynamic_cast<PhColliderComponent3d *>(one)) {
        if (copies)
          _copies[copiesAt].colliders.push_back(collider);
        else
          _colliders.push_back({collider, &node, body});
      } else if (auto *joint = dynamic_cast<PhJointComponent3d *>(one)) {
        if (own)
          _joints.push_back({joint, own});
      } else if (auto *actuator = dynamic_cast<PhActuatorComponent3d *>(one)) {
        _actuators.emplace_back(actuator, &node);
      } else if (auto *tendon = dynamic_cast<PhTendonComponent3d *>(one)) {
        _tendons.push_back(tendon);
      } else if (auto *coupling =
                     dynamic_cast<PhJointCouplingComponent3d *>(one)) {
        _couplings.push_back(coupling);
      } else if (auto *deformable = dynamic_cast<PhSimulatedShape3d *>(one)) {
        _soft.push_back({deformable, &node});
      } else if (auto *sensor =
                     dynamic_cast<PhTactileSensorComponent3d *>(one)) {
        if (body >= 0)
          _sensors.push_back({sensor, &node, body});
      }
    }
  }

  for (size_t child = 0; child < node.childCount(); ++child)
    if (PhNode3d *next = node.getChild(child))
      findUnder(*next, body, world);

  under.lastBody = static_cast<uint32_t>(_bodies.size());
  if (body != above)
    _bodies[body].lastCollider = static_cast<uint32_t>(_colliders.size());
  // In the frame of their body, which goes with it.
  under.lastCollider = body >= 0 && body == above
                           ? static_cast<uint32_t>(_colliders.size())
                           : under.collider;
  if (under.body < under.lastBody || under.collider < under.lastCollider)
    _under.push_back(under);
}

void PhPhysicsReader3d::Due::start(size_t count, bool isAll) {
  for (const uint32_t at : which)
    isIn[at] = 0;
  which.clear();
  isIn.resize(count);
  if (isAll)
    for (uint32_t at = 0; at < count; ++at)
      add(at);
}

void PhPhysicsReader3d::noteRoles() {
  if (std::exchange(_hasRoles, true))
    return;
  _roles.clear();
  _roleOf.keep(0, _under.size() + _bodies.size() + _colliders.size() +
                      _shapes.size() + _materials.size());
  const auto note = [&](uint64_t serial, Role::Kind kind, size_t at) {
    if (_roleOf.add(serial)) {
      _roles.push_back({kind, static_cast<uint32_t>(at)});
    } else if (kind == Role::Kind::Shape) {
      ShapeAt &first = _shapes[_roles[_roleOf.find(serial)].at];
      _shapes[at].another = std::exchange(first.another, static_cast<int>(at));
    }
  };
  for (ShapeAt &shape : _shapes)
    shape.another = -1;
  const auto noteSettings = [&](const auto &settings) {
    if (settings)
      note(settings->serial(), Role::Kind::Settings, 0);
  };
  for (size_t i = 0; i < _under.size(); ++i)
    note(_under[i].node, Role::Kind::Node, i);
  for (size_t i = 0; i < _bodies.size(); ++i) {
    note(_bodies[i].body->serial(), Role::Kind::Body, i);
    noteSettings(_snapshot->bodies[i].settings);
  }
  // ⚠️ The shapes and materials themselves may be gone by now.
  for (size_t i = 0; i < _colliders.size(); ++i) {
    const ColliderAt &at = _colliders[i];
    note(at.collider->serial(), Role::Kind::Collider, i);
    if (at.tellsShape >= 0)
      note(at.shape, Role::Kind::Shape, static_cast<size_t>(at.tellsShape));
    if (at.tellsMaterial >= 0)
      note(at.material, Role::Kind::Material,
           static_cast<size_t>(at.tellsMaterial));
    noteSettings(_snapshot->colliders[i].settings);
  }
  for (size_t i = 0; i < _materials.size(); ++i)
    noteSettings(_snapshot->materials[i].settings);
}

// Which of all that was found is to be told of.
void PhPhysicsReader3d::takeChanges(Told &told) {
  // Where hardly any of what changed is physics', asking all is less.
  told.isAll = told.withNames || !_isToldOfAll ||
               _changed.size() > 4 * (_bodies.size() + _colliders.size());
  _dueBodies.start(_bodies.size(), told.isAll);
  _dueColliders.start(_colliders.size(), told.isAll);
  _dueShapes.start(_shapes.size(), told.isAll);
  _dueMaterials.start(_materials.size(), told.isAll);
  told.hasBodies = told.isNew;
  told.hasSettings = told.isAll;
  if (told.isAll || _changed.empty())
    return;
  noteRoles();
  for (const uint64_t serial : _changed) {
    const uint32_t found = _roleOf.find(serial);
    if (found == PhSerialPlaces::kNone)
      continue;
    const Role role = _roles[found];
    switch (role.kind) {
    case Role::Kind::Node: {
      const Under &under = _under[role.at];
      for (uint32_t at = under.body; at < under.lastBody; ++at)
        _dueBodies.add(at);
      for (uint32_t at = under.collider; at < under.lastCollider; ++at)
        _dueColliders.add(at);
      break;
    }
    case Role::Kind::Body:
      _dueBodies.add(role.at);
      break;
    case Role::Kind::Collider:
      _dueColliders.add(role.at);
      break;
    case Role::Kind::Shape:
      for (int at = static_cast<int>(role.at); at >= 0;
           at = _shapes[at].another)
        _dueShapes.add(static_cast<uint32_t>(at));
      break;
    case Role::Kind::Material:
      _dueMaterials.add(role.at);
      break;
    case Role::Kind::Settings:
      told.hasSettings = true;
      break;
    }
  }
}

// False when others are to be found first.
bool PhPhysicsReader3d::tell(const PhScene3d &scene, bool isNew) {
  Told told;
  told.isNew = isNew;
  const uint64_t renames = PhObjectRegistry::renames();
  told.withNames = std::exchange(_renames, renames) != renames || isNew;
  // Those of the copies come after the others.
  _snapshot->bodies.resize(_bodies.size());
  _snapshot->colliders.resize(_colliders.size());
  _snapshot->shapes.resize(_shapes.size());
  _snapshot->materials.resize(_materials.size());
  takeChanges(told);
  takeScales();
  if (!tellColliders(told))
    return false;
  tellShapes(told);
  tellBodies(told);
  addSettings(told);
  tellCopies();
  tellWorld(scene, told);
  tellOthers(told);
  tellSoft(told);
  // Of the copies and the sensors, it is not known.
  if (!_copies.empty() || !_sensors.empty())
    _snapshot->structure = 0;
  else if (told.isOther || told.settings != _settings || !_snapshot->structure)
    _snapshot->structure = nextStructure();
  _settings = told.settings;
  tellForces(scene);
  return true;
}

// Whether what is in its frame is of another size than it was. One that moves
// is asked again only when a node was scaled: as it turns under an uneven
// scale, a backend would have another world each step.
bool PhPhysicsReader3d::takeScale(BodyAt &at) {
  PhVector3f said(1.0f, 1.0f, 1.0f);
  bool isAny = false;
  for (const PhNode3d *n = at.node; n; n = n->parent()) {
    const PhVector3f &own = n->transform().scale();
    isAny = isAny || !(own == PhVector3f(1.0f, 1.0f, 1.0f));
    said = said.cwiseProduct(own);
  }
  PhVector3f scale(1.0f, 1.0f, 1.0f);
  if (isAny) {
    if (said == at.said && at.scaled > 0 &&
        at.body->effectiveMotionType() != PhPhysicsBodyMotion::Static)
      return false;
    scale = phPhysicsRounded(frameOf(*at.node, at.node->worldMatrix()).scale());
  }
  at.said = said;
  // Not for each rounding of one that is put elsewhere.
  if (at.scaled > 0 &&
      (scale == at.scale ||
       (isAny && scale.toEigen().isApprox(at.scale.toEigen(), 1e-5f))))
    return false;
  at.scale = scale;
  ++at.scaled;
  return true;
}

void PhPhysicsReader3d::takeScales() {
  for (const uint32_t i : _dueBodies.which)
    if (takeScale(_bodies[i]))
      for (uint32_t at = _bodies[i].collider; at < _bodies[i].lastCollider;
           ++at)
        if (_colliders[at].body == static_cast<int>(i))
          _dueColliders.add(at);
}

// Whether it is to be worked out anew. On the body's node this is just its own
// transform; on a descendant it composes the intervening ones, so moving that
// node moves the shape.
bool PhPhysicsReader3d::takePlace(ColliderAt &at) const {
  const BodyAt *body = at.body >= 0 ? &_bodies[at.body] : nullptr;
  uint64_t place = at.collider->propertyRevision() + 1;
  if (body) {
    place += body->scaled;
    for (const PhNode3d *n = at.node; n && n != body->node; n = n->parent())
      place += n->propertyRevision();
  }
  if (place == at.place)
    return false;
  at.place = place;
  const PhTransformf own = at.collider->localTransform();
  at.local = body ? inBody(*at.node, *body->node, body->scale, own)
                  : phPhysicsPlace(own.toMatrix(), own.rotation());
  return true;
}

// The shape of one collider alone is of another size from now on: that is no
// reason to look for all of them. False when others have it too, or that one
// is there already.
bool PhPhysicsReader3d::takeSize(const ColliderAt &at) {
  if (at.tellsShape < 0 || _shapes[at.tellsShape].users != 1)
    return false;
  const PhVector3f &size = at.local.scale();
  for (const ShapeAt &one : _shapes)
    if (one.serial == at.shape && one.size == size)
      return false;
  _shapes[at.tellsShape].size = size;
  _dueShapes.add(static_cast<uint32_t>(at.tellsShape));
  return true;
}

void PhPhysicsReader3d::tellWorld(const PhScene3d &scene, Told &told) {
  PhPhysicsWorldDesc &desc = _snapshot->world;
  told(desc.sceneId, scene.id());
  told(desc.gravity, _world->gravity());
  told(desc.substeps, _world->substeps());
  told(desc.deterministic, _world->deterministic());
  told(desc.collisionFilterMode, _world->collisionFilterMode());
  told(desc.fluidVelocity, _world->fluidVelocity());
  told(desc.settings, _world->settings());
  told.add(desc.settings);
  float density = _world->fluidDensity();
  float viscosity = _world->fluidViscosity();
  // The ambient fluid is a world property. When the world does not name a
  // medium, lift it from the bodies that opted in (they share one, e.g. air) --
  // this is how an imported model brings its own.
  if (told.hasBodies || !_copies.empty()) {
    _density = _viscosity = 0.0f;
    for (const PhPhysicsBodyDesc &body : _snapshot->bodies)
      if (body.fluidModel != PhPhysicsFluidModel::Disabled &&
          body.fluidDensity > 0.0f) {
        _density = body.fluidDensity;
        _viscosity = body.fluidViscosity;
        break;
      }
  }
  if (density <= 0.0f && _density > 0.0f) {
    density = _density;
    viscosity = _viscosity;
  }
  told(desc.fluidDensity, density);
  told(desc.fluidViscosity, viscosity);
}

void PhPhysicsReader3d::tellBodies(Told &told) {
  for (const uint32_t i : _dueBodies.which) {
    BodyAt &at = _bodies[i];
    PhPhysicsBodyDesc &desc = _snapshot->bodies[i];
    if (const uint64_t authored = at.body->authoredRevision();
        told.withNames || authored != at.authored) {
      at.authored = authored;
      at.forces = at.body->forceMask();
      tellBody(*at.node, *at.body, desc, told);
      desc.pull = {};
      told.hasBodies = true;
    }
    tellVelocities(*at.body, desc);
    desc.localTransform = at.node->transform();
    if (const PhMatrix4f world = at.node->worldMatrix();
        told.isNew || !(world == at.world)) {
      at.world = world;
      desc.worldTransform = frameOf(*at.node, world);
      desc.worldTransform.setScale({1.0f, 1.0f, 1.0f});
      if (desc.motion == PhPhysicsBodyMotion::Static)
        told.isOther = true;
    }
  }
  if (told.hasBodies) {
    _moved.clear();
    for (size_t i = 0; i < _bodies.size(); ++i)
      if (const uint32_t mask = _bodies[i].forces)
        _moved.push_back({i, 1, mask, _bodies[i].node, nullptr});
    _movedBodies = _moved.size();
  }
  _moved.resize(_movedBodies); // those of the copies come after them
}

bool PhPhysicsReader3d::tellColliders(Told &told) {
  for (const uint32_t i : _dueColliders.which) {
    ColliderAt &at = _colliders[i];
    PhPhysicsColliderDesc &desc = _snapshot->colliders[i];
    const auto shape = at.collider->met();
    const auto material = at.collider->material();
    if ((shape.get() ? shape->serial() : 0) != at.shape ||
        (material.get() ? material->serial() : 0) != at.material)
      return false;

    tellCollider(*at.node, *at.collider, desc, told);
    if (at.body >= 0 && told.withNames)
      told(desc.bodyId, _bodies[at.body].body->id());
    const PhVector3f before = at.local.scale();
    if (takePlace(at) || told.isNew) {
      if (!(at.local.scale() == before) && shape.get()) {
        if (!takeSize(at))
          return false;
        told(desc.shapeId, sizedId(shape->id(), at.local.scale()));
      }
      PhTransformf local = at.local;
      local.setScale({1.0f, 1.0f, 1.0f});
      told(desc.localTransform, local);
    }

    if (told.withNames && shape.get())
      told(desc.shapeId, sizedId(shape->id(), at.local.scale()));
    if (told.withNames && material.get())
      told(desc.materialId, material->id());
  }
  return true;
}

// ⚠️ After the colliders, which hold them and know whether they still do.
void PhPhysicsReader3d::tellShapes(Told &told) {
  // Those that go by what is drawn look at it.
  for (const ColliderAt &at : _colliders)
    if (at.collider->drawnMesh() != PhDrawnCollision::Off)
      at.collider->met();
  for (uint32_t i = 0; i < _shapes.size(); ++i)
    if (_shapes[i].isSilent)
      _dueShapes.add(i);
  for (const uint32_t i : _dueShapes.which) {
    const PhCollisionShapeResource &shape = *_shapes[i].shape;
    if (_shapes[i].size == PhVector3f(1.0f, 1.0f, 1.0f)) {
      tellShape(shape, _snapshot->shapes[i], told);
    } else {
      PhCollisionShapeDesc desc;
      Told any;
      tellShape(shape, desc, any);
      _shapes[i].sized.apply(desc, _shapes[i].size);
      told(_snapshot->shapes[i], desc);
    }
    const PhCollisionShapeType type = shape.shapeType();
    _shapes[i].isSilent = shape.mesh().get() ||
                          type == PhCollisionShapeType::ConvexHull ||
                          type == PhCollisionShapeType::TriangleMesh ||
                          type == PhCollisionShapeType::HeightField;
  }
  for (const uint32_t i : _dueMaterials.which)
    tellMaterial(*_materials[i], _snapshot->materials[i], told);
}

// Before the copies come after the bodies.
void PhPhysicsReader3d::addSettings(Told &told) {
  if (told.hasSettings) {
    if (told.hasOtherSettings)
      _hasRoles = false;
    const uint64_t others = std::exchange(told.settings, 0);
    for (const PhPhysicsBodyDesc &body : _snapshot->bodies)
      told.add(body.settings);
    for (const PhPhysicsColliderDesc &collider : _snapshot->colliders)
      told.add(collider.settings);
    for (const PhPhysicsMaterialDesc &material : _snapshot->materials)
      told.add(material.settings);
    _bodySettings = std::exchange(told.settings, others);
  }
  told.settings += _bodySettings;
}

void PhPhysicsReader3d::tellOthers(Told &told) {
  std::vector<PhPhysicsJointDesc> joints;
  joints.reserve(_joints.size());
  for (const JointAt &at : _joints) {
    joints.push_back(describe(*at.joint, *at.body));
    told.add(joints.back().settings);
  }
  std::ranges::move(_copyJoints, std::back_inserter(joints));
  told(_snapshot->joints, joints);

  std::vector<PhPhysicsActuatorDesc> actuators;
  actuators.reserve(_actuators.size());
  for (const auto &[actuator, node] : _actuators)
    if (auto desc = describe(*actuator, *node)) {
      told.add(desc->settings);
      actuators.push_back(std::move(*desc));
    }
  // What they are asked to do is no other structure.
  if (_snapshot->actuators.size() == actuators.size())
    for (size_t i = 0; i < actuators.size(); ++i)
      _snapshot->actuators[i].control = actuators[i].control;
  told(_snapshot->actuators, actuators);

  std::vector<PhPhysicsTendonDesc> tendons;
  for (const PhTendonComponent3d *tendon : _tendons)
    if (auto desc = describe(*tendon)) {
      told.add(desc->settings);
      told.add(desc->frictionSettings);
      tendons.push_back(std::move(*desc));
    }
  told(_snapshot->tendons, tendons);

  std::vector<PhPhysicsJointCouplingDesc> couplings;
  for (const PhJointCouplingComponent3d *coupling : _couplings)
    if (auto desc = describe(*coupling)) {
      told.add(desc->settings);
      couplings.push_back(std::move(*desc));
    }
  told(_snapshot->jointCouplings, couplings);

  _snapshot->tactileSensors.clear();
  for (const SensorAt &at : _sensors) {
    if (at.sensor->taxelPositions().empty())
      continue;
    PhPhysicsTactileSensorDesc desc;
    desc.sensorId = at.sensor->id();
    desc.nodeId = at.node->id();
    const BodyAt &body = _bodies[at.body];
    desc.bodyId = body.body->id();
    desc.localTransform = inBody(*at.node, *body.node, body.scale, {});
    desc.localTransform.setScale({1.0f, 1.0f, 1.0f});
    desc.positions = at.sensor->taxelPositions();
    desc.normals = at.sensor->taxelNormals();
    desc.tangent1 = at.sensor->taxelTangent1();
    desc.tangent2 = at.sensor->taxelTangent2();
    desc.triangles = at.sensor->triangles();
    _snapshot->tactileSensors.push_back(std::move(desc));
  }
}

// A cloth has some thousands of points, which stay as they were authored.
void PhPhysicsReader3d::tellSoft(Told &told) {
  std::vector<char> isDue(_soft.size());
  for (size_t i = 0; i < _soft.size(); ++i) {
    SoftAt &one = _soft[i];
    const uint64_t described = one.soft->described();
    isDue[i] = told.withNames || described != one.described;
    one.described = described;
  }
  if (std::ranges::any_of(isDue, [](char each) { return each != 0; })) {
    told.isOther = true;
    describeSoft(isDue);
  }
  // After the others, as what the copies bring is: they go where they are put.
  for (const SoftAt &one : _soft)
    if (one.at >= 0)
      if (auto holder = one.soft->holder())
        _snapshot->bodies.push_back(std::move(*holder));
}

void PhPhysicsReader3d::describeSoft(const std::vector<char> &isDue) {
  std::vector<PhPhysicsDeformableDesc> &all = _snapshot->deformables;
  std::vector<PhPhysicsDeformableDesc> now;
  now.reserve(_soft.size());
  for (size_t i = 0; i < _soft.size(); ++i) {
    SoftAt &one = _soft[i];
    if (!isDue[i]) {
      if (one.at >= 0)
        now.push_back(std::move(all[static_cast<size_t>(one.at)]));
    } else {
      auto desc = one.soft->describe();
      one.at = -1;
      if (!desc)
        continue;
      const size_t corners =
          static_cast<size_t>(std::clamp(desc->dimension, 1, 3)) + 1;
      if (desc->vertices.empty() || desc->elements.size() < corners ||
          desc->elements.size() % corners != 0)
        continue;
      now.push_back(std::move(*desc));
      one.at = 0;
    }
    if (one.at >= 0)
      one.at = static_cast<int>(now.size()) - 1;
  }
  all = std::move(now);
}

void PhPhysicsReader3d::tellCopies() {
  _snapshot->kicks.clear();
  _copyJoints.clear();
  if (_copies.empty())
    return;
  std::unordered_set<std::string> shapes;
  for (const PhCollisionShapeDesc &shape : _snapshot->shapes)
    shapes.insert(shape.shapeId);
  std::unordered_set<std::string> materials;
  for (const PhPhysicsMaterialDesc &material : _snapshot->materials)
    materials.insert(material.materialId);
  for (const CopiesAt &at : _copies) {
    Told any;
    PhPhysicsBodyDesc body;
    if (at.body) {
      tellBody(*at.node, *at.body, body, any);
      body.localTransform = at.node->transform();
      body.worldTransform = frameOf(*at.node, at.node->worldMatrix());
    }
    body.nodeId = at.node->id();
    std::vector<PhManyBodies3d::Part> parts;
    for (const PhColliderComponent3d *collider : at.colliders) {
      PhManyBodies3d::Part part;
      tellCollider(*at.node, *collider, part.collider, any);
      part.collider.localTransform = collider->localTransform();
      if (const auto material = collider->material(); material.get()) {
        part.collider.materialId = material->id();
        if (materials.insert(material->id()).second)
          tellMaterial(*material, _snapshot->materials.emplace_back(), any);
      }
      if (const auto shape = collider->met(); shape.get()) {
        part.collider.shapeId = shape->id();
        tellShape(*shape, part.shape, any);
        parts.push_back(std::move(part));
      }
    }
    auto told = at.copies->describe(body, std::move(parts));
    const bool standsForNode = at.copies->standsForNode();
    if (const uint32_t forces = !standsForNode ? at.copies->ownForces()
                                : at.body      ? at.body->forceMask()
                                               : 0)
      _moved.push_back({_snapshot->bodies.size(), told.bodies.size(), forces,
                        at.node, standsForNode ? at.copies : nullptr});
    std::ranges::move(told.bodies, std::back_inserter(_snapshot->bodies));
    std::ranges::move(told.materials, std::back_inserter(_snapshot->materials));
    std::ranges::move(told.joints, std::back_inserter(_copyJoints));
    std::ranges::move(told.kicks, std::back_inserter(_snapshot->kicks));
    std::ranges::move(told.colliders, std::back_inserter(_snapshot->colliders));
    for (PhCollisionShapeDesc &shape : told.shapes)
      if (shapes.insert(shape.shapeId).second)
        _snapshot->shapes.push_back(std::move(shape));
  }
}

// How far each body reaches, by what it collides with.
void PhPhysicsReader3d::measure() {
  if (_snapshot->structure && _snapshot->structure == _measured &&
      _reaches.size() == _snapshot->bodies.size())
    return;
  _measured = _snapshot->structure;
  std::unordered_map<std::string_view, PhAABB> shapes;
  for (const PhCollisionShapeDesc &shape : _snapshot->shapes)
    shapes.emplace(shape.shapeId, boxOf(shape));
  std::unordered_map<std::string_view, PhAABB> bodies;
  for (const PhPhysicsColliderDesc &collider : _snapshot->colliders) {
    const auto shape = shapes.find(collider.shapeId);
    if (collider.bodyId.empty() || collider.trigger || shape == shapes.end() ||
        !shape->second.isValid())
      continue;
    const PhAABB box =
        shape->second.transformed(collider.localTransform.toMatrix());
    PhAABB &all = bodies[collider.bodyId];
    all.expand(box.min);
    all.expand(box.max);
  }
  _reaches.assign(_snapshot->bodies.size(), PhVector3f(0.0f, 0.0f, 0.0f));
  for (size_t i = 0; i < _reaches.size(); ++i)
    if (const auto box = bodies.find(_snapshot->bodies[i].bodyId);
        box != bodies.end())
      _reaches[i] = PhVector3f((box->second.max - box->second.min) * 0.5f);
}

void PhPhysicsReader3d::tellForces(const PhScene3d &scene) {
  _reached.clear();
  _reachedCopies.clear();
  const PhWaterFloat3d waters(&scene);
  // Else none but those of _moved have any, and these are told of anew below.
  if (std::exchange(_isAfloat, waters.isAny()) || waters.isAny())
    for (PhPhysicsBodyDesc &body : _snapshot->bodies)
      body.pull = {};
  bool movesSoft = false;
  for (const SoftAt &one : _soft)
    if (one.at >= 0) {
      _snapshot->deformables[static_cast<size_t>(one.at)].pulls.clear();
      movesSoft = movesSoft || one.soft->forceMask();
    }
  if (_moved.empty() && !movesSoft && !waters.isAny()) {
    _forces.clear();
    return;
  }
  if (!_moved.empty())
    measure();
  std::unordered_map<uint64_t, PhMatrix4f> places;
  std::map<uint32_t, PhForceSampler> samplers;
  const auto samplerOf = [&](uint32_t mask) -> const PhForceSampler & {
    const auto found = samplers.find(mask);
    if (found != samplers.end())
      return found->second;
    auto forces = phForcesOnBodies(*scene.rootNode(), mask);
    for (PhParticleSystem::Force &force : forces) {
      places[force.id] = force.matrix;
      if (const auto before = _forces.find(force.id);
          before != _forces.end() && _seconds > 0.0)
        force.pace = PhMatrix4f(Eigen::Matrix4f(
            (force.matrix.toEigen() - before->second.toEigen()) /
            static_cast<float>(_seconds)));
    }
    return samplers
        .emplace(mask, PhForceSampler(std::move(forces), scene.contentTime()))
        .first->second;
  };
  const auto pullOf = [](const PhForceSampler::Pull &pull) {
    return PhPhysicsPull{.push = pull.push,
                         .grip = pull.grip,
                         .blow = pull.blow,
                         .turn = pull.turn};
  };
  for (const Moved &some : _moved) {
    const PhForceSampler &sampler = samplerOf(some.mask);
    for (size_t i = some.first; i < some.first + some.count; ++i) {
      PhPhysicsBodyDesc &body = _snapshot->bodies[i];
      if (body.motion != PhPhysicsBodyMotion::Dynamic)
        continue;
      const PhTransformf &place = body.worldTransform;
      const PhForceSampler::Pull pull = sampler.on(
          {.middle = PhVector3f(place.position() +
                                place.rotation() * body.centerOfMass),
           .rotation = place.rotation(),
           .half = _reaches[i],
           .velocity = body.linearVelocity});
      body.pull = pullOf(pull);
      if (pull.ends && some.copies)
        _reachedCopies.emplace_back(dynamic_cast<PhComponent *>(some.copies),
                                    body.bodyId);
      else if (pull.ends)
        _reached.emplace_back(some.node);
    }
  }
  waters.pull(*_snapshot);
  for (const SoftAt &one : _soft) {
    const uint32_t mask = one.at >= 0 ? one.soft->forceMask() : 0;
    if (one.at < 0 || (!mask && !waters.isAny()))
      continue;
    PhPhysicsDeformableDesc &desc =
        _snapshot->deformables[static_cast<size_t>(one.at)];
    const std::vector<PhVector3f> vertices = one.soft->worldVertices();
    if (mask) {
      const PhForceSampler &sampler = samplerOf(mask);
      PhVector3f sum(0.0f, 0.0f, 0.0f);
      for (const PhVector3f &at : vertices) {
        desc.pulls.push_back(pullOf(sampler.at(at)));
        sum += at;
      }
      if (sampler.at(PhVector3f(sum / static_cast<float>(vertices.size())))
              .ends)
        _reached.emplace_back(one.node);
    }
    waters.pull(desc, vertices, _snapshot->world.gravity);
  }
  _forces = std::move(places);
}

void PhPhysicsReader3d::endReached() {
  for (const auto &node : std::exchange(_reached, {}))
    if (PhNode3d *one = node.get())
      one->setActive(false);
  for (const auto &[copies, body] : std::exchange(_reachedCopies, {}))
    if (auto *many = dynamic_cast<PhManyBodies3d *>(copies.get()))
      many->end(body);
}
