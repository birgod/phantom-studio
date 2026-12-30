#include "scene/3d/PhPhysicsReader3d.hpp"

#include "core/PhObjectRegistry.hpp"
#include "render/PhForceSampler.hpp"
#include "resource/3d/PhCollisionShapeResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPhysicsMaterialResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhParticleSurroundings3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/physics/PhActuatorComponent3d.hpp"
#include "scene/3d/components/physics/PhColliderComponent3d.hpp"
#include "scene/3d/components/physics/PhCopyBodiesComponent3d.hpp"
#include "scene/3d/components/physics/PhDeformableComponent3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"
#include "scene/3d/components/physics/PhJointCouplingComponent3d.hpp"
#include "scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/3d/components/physics/PhTactileSensorComponent3d.hpp"
#include "scene/3d/components/physics/PhTendonComponent3d.hpp"

#include <algorithm>
#include <atomic>
#include <iterator>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>

// Puts values where they were told before, and notes whether any is another.
struct PhPhysicsReader3d::Told {
  bool isOther = false;
  uint64_t settings = 0;
  bool isNew = true;     // nothing was told yet
  bool withNames = true; // the ids of nodes and components may be others

  template <typename T> void operator()(T &held, const T &value) {
    if (held == value)
      return;
    held = value;
    isOther = true;
  }
  // A backend may go by what is in them, not only by which they are.
  void operator()(std::shared_ptr<PhPhysicsSettingsResource> &held,
                  const PhRef<PhPhysicsSettingsResource> &value) {
    (*this)(held, value.shared());
    add(held);
  }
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
                 PhJointCouplingComponent3d, PhDeformableComponent3d,
                 PhTactileSensorComponent3d, PhCopyBodiesComponent3d,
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

// Where a node is in the frame of the one its body is on. Composed from *local*
// transforms rather than bodyWorld^-1 * world: the latter is mathematically the
// same but carries float noise from the body's world pose, which makes this
// frame jitter every render-interpolated frame and spuriously rebuilds a
// backend's compiled model (resetting the simulation).
PhMatrix4f inBody(const PhNode3d &node, const PhNode3d *bodyNode) {
  PhMatrix4f relative = PhMatrix4f::Identity();
  for (const PhNode3d *n = &node; n && n != bodyNode; n = n->parent())
    relative = n->transform().toMatrix() * relative;
  return relative;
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
  told(desc.meshId, mesh.get() ? mesh->id() : std::string());
  // What it collides with, which for a detailed mesh is a simplified one
  // (PhCollisionShapeResource::simplifyError).
  told(desc.mesh,
       mesh.get() ? shape.collisionMesh() : std::shared_ptr<const PhMesh3d>());
  told(desc.heights, shape.heightField());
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
                        const PhPhysicsWorldComponent3d &world) {
  const auto worlds = scene.physicsWorlds();
  const PhPhysicsWorldComponent3d *first =
      worlds.empty() ? nullptr : worlds.front();
  const bool isSame =
      _world == &world && _default == first && _scene == scene.serial();
  _world = &world;
  _default = first;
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
  _bodies.clear();
  _colliders.clear();
  _copies.clear();
  _sensors.clear();
  _joints.clear();
  _actuators.clear();
  _tendons.clear();
  _couplings.clear();
  _deformables.clear();
  const PhNode3d *root = scene.rootNode();
  _nodes.insert(root->serial());
  if (root->isActive())
    for (size_t child = 0; child < root->childCount(); ++child)
      if (PhNode3d *node = root->getChild(child))
        findUnder(*node, nullptr, nullptr, _default);

  // A shape or material that several colliders have is told of by the first.
  std::unordered_set<std::string> shapes;
  std::unordered_set<std::string> materials;
  for (ColliderAt &at : _colliders) {
    if (const auto shape = at.collider->shape(); shape.get()) {
      at.shape = shape->serial();
      if (shapes.insert(shape->id()).second)
        at.tellsShape = static_cast<int>(shapes.size()) - 1;
    }
    if (const auto material = at.collider->material(); material.get()) {
      at.material = material->serial();
      if (materials.insert(material->id()).second)
        at.tellsMaterial = static_cast<int>(materials.size()) - 1;
    }
  }
  _shapes.assign(shapes.size(), {});
  _materials = materials.size();
  _snapshot->bodies.resize(_bodies.size());
  _snapshot->colliders.resize(_colliders.size());
  _snapshot->shapes.resize(_shapes.size());
  _snapshot->materials.resize(_materials);
}

// `body` is the nearest rigid body at or above the node, on `bodyNode`. A
// collider carries this owner and states its transform in the body's frame, so
// a collider on a child (e.g. a geom node under a body) follows edits to its
// own node instead of being pinned to the body.
void PhPhysicsReader3d::findUnder(PhNode3d &node, PhRigidBodyComponent3d *body,
                                  PhNode3d *bodyNode,
                                  const PhPhysicsWorldComponent3d *world) {
  // Every one above is active, as the walk has come here.
  if (!node.isActive() || node.hasFlag(PhNodeFlag::EditorOnly))
    return;

  PhRigidBodyComponent3d *own = nullptr;
  PhCopyBodiesComponent3d *copies = nullptr;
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
    } else if (auto *many = dynamic_cast<PhCopyBodiesComponent3d *>(one)) {
      if (!copies && many->isEnabled())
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
    if (copies && copies->hasFlag(PhComponentFlag::EditorOnly))
      copies = nullptr;
    const bool hasBody = own && takesPart(*own);
    // Beside Copy Bodies, what the body and the colliders say goes for each of
    // the copies, and the node itself is no body.
    if (copies) {
      _copies.push_back({copies, hasBody ? own : nullptr, &node, {}});
    } else if (hasBody) {
      _bodies.push_back({own, &node, {}});
      body = own;
      bodyNode = &node;
    }
    for (size_t i = 0; i < node.componentCount(); ++i) {
      PhComponent *one = node.nodeComponentAt(i);
      if (!takesPart(*one))
        continue;
      if (auto *collider = dynamic_cast<PhColliderComponent3d *>(one)) {
        if (copies)
          _copies.back().colliders.push_back(collider);
        else
          _colliders.push_back({collider, &node, body, bodyNode});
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
      } else if (auto *deformable =
                     dynamic_cast<PhDeformableComponent3d *>(one)) {
        _deformables.push_back(deformable);
      } else if (auto *sensor =
                     dynamic_cast<PhTactileSensorComponent3d *>(one)) {
        if (body)
          _sensors.push_back({sensor, &node, body, bodyNode});
      }
    }
  }

  for (size_t child = 0; child < node.childCount(); ++child)
    if (PhNode3d *next = node.getChild(child))
      findUnder(*next, body, bodyNode, world);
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
  if (!tellColliders(told))
    return false;
  _moved.clear();
  _movedSoft.clear();
  tellBodies(told);
  tellCopies();
  tellWorld(scene, told);
  tellOthers(told);
  tellForces(scene);
  // Of the copies and of what bends, it is not known.
  if (!_copies.empty() || !_deformables.empty() || !_sensors.empty())
    _snapshot->structure = 0;
  else if (told.isOther || told.settings != _settings || !_snapshot->structure)
    _snapshot->structure = nextStructure();
  _settings = told.settings;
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
  float density = _world->fluidDensity();
  float viscosity = _world->fluidViscosity();
  // The ambient fluid is a world property. When the world does not name a
  // medium, lift it from the bodies that opted in (they share one, e.g. air) --
  // this is how an imported model brings its own.
  if (density <= 0.0f)
    for (const PhPhysicsBodyDesc &body : _snapshot->bodies)
      if (body.fluidModel != PhPhysicsFluidModel::Disabled &&
          body.fluidDensity > 0.0f) {
        density = body.fluidDensity;
        viscosity = body.fluidViscosity;
        break;
      }
  told(desc.fluidDensity, density);
  told(desc.fluidViscosity, viscosity);
}

void PhPhysicsReader3d::tellBodies(Told &told) {
  for (size_t i = 0; i < _bodies.size(); ++i) {
    BodyAt &at = _bodies[i];
    PhPhysicsBodyDesc &desc = _snapshot->bodies[i];
    tellBody(*at.node, *at.body, desc, told);
    desc.localTransform = at.node->transform();
    if (const PhMatrix4f world = at.node->worldMatrix();
        told.isNew || !(world == at.world)) {
      at.world = world;
      desc.worldTransform = PhTransformf(world);
      if (desc.motion == PhPhysicsBodyMotion::Static)
        told.isOther = true;
    }
    desc.pull = {};
    if (const uint32_t mask = at.body->forceMask())
      _moved.push_back({i, 1, mask});
  }
}

bool PhPhysicsReader3d::tellColliders(Told &told) {
  for (size_t i = 0; i < _colliders.size(); ++i) {
    ColliderAt &at = _colliders[i];
    PhPhysicsColliderDesc &desc = _snapshot->colliders[i];
    const auto shape = at.collider->shape();
    const auto material = at.collider->material();
    if ((shape.get() ? shape->serial() : 0) != at.shape ||
        (material.get() ? material->serial() : 0) != at.material)
      return false;

    tellCollider(*at.node, *at.collider, desc, told);
    if (at.body && told.withNames)
      told(desc.bodyId, at.body->id());
    // On the body's node this is just its own transform; on a descendant it
    // composes the intervening ones, so moving that node moves the shape.
    uint64_t place = at.collider->propertyRevision();
    if (at.bodyNode)
      for (const PhNode3d *n = at.node; n && n != at.bodyNode; n = n->parent())
        place += n->propertyRevision();
    if (told.isNew || place != at.place) {
      at.place = place;
      told(desc.localTransform,
           at.bodyNode ? PhTransformf(inBody(*at.node, at.bodyNode) *
                                      at.collider->localTransform().toMatrix())
                       : at.collider->localTransform());
    }

    if (shape.get()) {
      if (told.withNames)
        told(desc.shapeId, shape->id());
      if (at.tellsShape >= 0) {
        const auto index = static_cast<size_t>(at.tellsShape);
        ShapeAt &shapeAt = _shapes[index];
        // A mesh or a ground may become another without a word of the shape.
        const PhCollisionShapeType type = shape->shapeType();
        const uint64_t revision = shape->propertyRevision();
        if (told.isNew || revision != shapeAt.revision || shapeAt.hasMesh ||
            type == PhCollisionShapeType::ConvexHull ||
            type == PhCollisionShapeType::TriangleMesh ||
            type == PhCollisionShapeType::HeightField) {
          tellShape(*shape, _snapshot->shapes[index], told);
          shapeAt = {revision, shape->mesh().get() != nullptr};
        }
      }
    }
    if (material.get()) {
      if (told.withNames)
        told(desc.materialId, material->id());
      if (at.tellsMaterial >= 0)
        tellMaterial(
            *material,
            _snapshot->materials[static_cast<size_t>(at.tellsMaterial)], told);
    }
  }
  return true;
}

void PhPhysicsReader3d::tellOthers(Told &told) {
  std::vector<PhPhysicsJointDesc> joints;
  joints.reserve(_joints.size());
  for (const JointAt &at : _joints) {
    joints.push_back(describe(*at.joint, *at.body));
    told.add(joints.back().settings);
  }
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

  _snapshot->deformables.clear();
  for (const PhDeformableComponent3d *deformable : _deformables) {
    auto desc = deformable->buildPhysicsDesc();
    const size_t elementSize =
        static_cast<size_t>(std::clamp(desc.dimension, 1, 3) + 1);
    if (!desc.vertices.empty() && desc.elements.size() >= elementSize &&
        desc.elements.size() % elementSize == 0) {
      if (deformable->forceMask())
        _movedSoft.emplace_back(_snapshot->deformables.size(), deformable);
      _snapshot->deformables.push_back(std::move(desc));
    }
  }

  _snapshot->tactileSensors.clear();
  for (const SensorAt &at : _sensors) {
    if (at.sensor->taxelPositions().empty())
      continue;
    PhPhysicsTactileSensorDesc desc;
    desc.sensorId = at.sensor->id();
    desc.nodeId = at.node->id();
    desc.bodyId = at.body->id();
    if (at.bodyNode)
      desc.localTransform = PhTransformf(inBody(*at.node, at.bodyNode));
    desc.positions = at.sensor->taxelPositions();
    desc.normals = at.sensor->taxelNormals();
    desc.tangent1 = at.sensor->taxelTangent1();
    desc.tangent2 = at.sensor->taxelTangent2();
    desc.triangles = at.sensor->triangles();
    _snapshot->tactileSensors.push_back(std::move(desc));
  }
}

void PhPhysicsReader3d::tellCopies() {
  if (_copies.empty())
    return;
  std::unordered_set<std::string> shapes;
  for (const PhCollisionShapeDesc &shape : _snapshot->shapes)
    shapes.insert(shape.shapeId);
  std::unordered_set<std::string> materials;
  _snapshot->materials.resize(_materials);
  for (const PhPhysicsMaterialDesc &material : _snapshot->materials)
    materials.insert(material.materialId);
  for (const CopiesAt &at : _copies) {
    Told any;
    PhPhysicsBodyDesc body;
    if (at.body) {
      tellBody(*at.node, *at.body, body, any);
      body.localTransform = at.node->transform();
      body.worldTransform = PhTransformf(at.node->worldMatrix());
    }
    body.nodeId = at.node->id();
    std::vector<PhCopyBodiesComponent3d::Part> parts;
    for (const PhColliderComponent3d *collider : at.colliders) {
      PhCopyBodiesComponent3d::Part part;
      tellCollider(*at.node, *collider, part.collider, any);
      part.collider.localTransform = collider->localTransform();
      if (const auto material = collider->material(); material.get()) {
        part.collider.materialId = material->id();
        if (materials.insert(material->id()).second)
          tellMaterial(*material, _snapshot->materials.emplace_back(), any);
      }
      if (const auto shape = collider->shape(); shape.get()) {
        part.collider.shapeId = shape->id();
        tellShape(*shape, part.shape, any);
        parts.push_back(std::move(part));
      }
    }
    auto told = at.copies->describe(body, std::move(parts));
    if (at.body && at.body->forceMask())
      _moved.push_back(
          {_snapshot->bodies.size(), told.bodies.size(), at.body->forceMask()});
    std::ranges::move(told.bodies, std::back_inserter(_snapshot->bodies));
    std::ranges::move(told.colliders, std::back_inserter(_snapshot->colliders));
    for (PhCollisionShapeDesc &shape : told.shapes)
      if (shapes.insert(shape.shapeId).second)
        _snapshot->shapes.push_back(std::move(shape));
  }
}

void PhPhysicsReader3d::tellForces(const PhScene3d &scene) {
  std::map<uint32_t, PhForceSampler> forces;
  const auto pullAt = [&](uint32_t mask, const PhVector3f &at) {
    auto found = forces.find(mask);
    if (found == forces.end())
      found =
          forces
              .emplace(mask, PhForceSampler(phForcesOn(*scene.rootNode(), mask,
                                                       PhMatrix4f::Identity()),
                                            scene.contentTime()))
              .first;
    const PhForceSampler::Pull pull = found->second.at(at);
    return PhPhysicsPull{
        .push = pull.push, .grip = pull.grip, .blow = pull.blow};
  };
  for (const Moved &some : _moved) {
    for (size_t i = some.first; i < some.first + some.count; ++i) {
      PhPhysicsBodyDesc &body = _snapshot->bodies[i];
      if (body.motion != PhPhysicsBodyMotion::Dynamic)
        continue;
      body.pull = pullAt(some.mask, PhVector3f(body.worldTransform.position() +
                                               body.worldTransform.rotation() *
                                                   body.centerOfMass));
    }
  }
  for (const auto &[index, deformable] : _movedSoft)
    for (const PhVector3f &at : deformable->worldVertices())
      _snapshot->deformables[index].pulls.push_back(
          pullAt(deformable->forceMask(), at));
}
