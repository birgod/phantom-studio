#include "render/PhForceSampler.hpp"
#include "resource/3d/PhCollisionShapeResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPhysicsMaterialResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhParticleSurroundings3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dImpl.hpp"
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
#include <cmath>
#include <iterator>
#include <map>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// The scene's half of the physics boundary: read the tree into a
// PhPhysicsSceneSnapshot the provider can simulate without nodes, and write the
// results back onto the tree. The snapshot type belongs to physics/, so nothing
// of the simulation leaks into the scene beyond this file.

namespace {

const PhPhysicsWorldComponent3d *worldOnNode(const PhNode3d *node) {
  for (auto *world : node->getComponents<PhPhysicsWorldComponent3d>())
    if (world && world->isEnabled())
      return world;
  return nullptr;
}

} // namespace

std::vector<PhPhysicsWorldComponent3d *> PhScene3d::physicsWorlds() const {
  std::vector<PhPhysicsWorldComponent3d *> worlds;
  // Not only those that are active.
  const auto isEditors = [](const PhNode3d *node) {
    for (; node; node = node->parent())
      if (node->hasFlag(PhNodeFlag::EditorOnly))
        return true;
    return false;
  };
  for (auto *world : *_impl->roster.all<PhPhysicsWorldComponent3d>(*this))
    if (world->isEnabled() && !isEditors(world->node()))
      worlds.push_back(world);
  return worlds;
}

PhPhysicsSceneSnapshot PhScene3d::buildPhysicsSnapshot() const {
  const auto worlds = physicsWorlds();
  return buildPhysicsSnapshot(worlds.empty() ? nullptr : worlds.front());
}

PhPhysicsSceneSnapshot
PhScene3d::buildPhysicsSnapshot(const PhPhysicsWorldComponent3d *world) const {
  PhPhysicsSceneSnapshot snapshot;
  if (!world)
    return snapshot;

  const auto worlds = physicsWorlds();
  const PhPhysicsWorldComponent3d *sceneDefault =
      worlds.empty() ? nullptr : worlds.front();

  snapshot.world.sceneId = id();
  snapshot.world.gravity = world->gravity();
  snapshot.world.substeps = world->substeps();
  snapshot.world.deterministic = world->deterministic();
  snapshot.world.collisionFilterMode = world->collisionFilterMode();
  snapshot.world.fluidDensity = world->fluidDensity();
  snapshot.world.fluidViscosity = world->fluidViscosity();
  snapshot.world.fluidVelocity = world->fluidVelocity();
  snapshot.world.settings = world->settings().shared();

  // Of those that the scene's forces move: which bodies, and by which forces.
  struct Moved {
    size_t first;
    size_t count;
    uint32_t mask;
  };
  std::vector<Moved> moved;

  std::unordered_set<std::string> shapeIds;
  std::unordered_set<std::string> materialIds;

  // inheritedBody / inheritedBodyNode are the nearest rigid body at or above
  // the node. A collider carries this owner and states its transform in the
  // body's frame, so a collider on a child (e.g. a geom node under a body)
  // follows edits to its own node instead of being pinned to the body.
  std::function<void(PhNode3d *, PhRigidBodyComponent3d *, PhNode3d *,
                     const PhPhysicsWorldComponent3d *)>
      walk = [&](PhNode3d *node, PhRigidBodyComponent3d *inheritedBody,
                 PhNode3d *inheritedBodyNode,
                 const PhPhysicsWorldComponent3d *inheritedWorld) {
        // The recursive walk has already established that every ancestor is
        // active, so checking the local bit avoids walking the parent chain for
        // every node in large replicated scenes.
        if (!node || !node->isActive())
          return;
        if (node->hasFlag(PhNodeFlag::EditorOnly))
          return;
        const PhPhysicsWorldComponent3d *nodeWorld = worldOnNode(node);
        if (!nodeWorld)
          nodeWorld = inheritedWorld;
        // Another world owns this node; its own snapshot picks it up.
        // Descendants may still belong here, so the walk continues with the
        // same inherited body.
        if (nodeWorld != world) {
          for (size_t child = 0; child < node->childCount(); ++child)
            walk(node->getChild(child), inheritedBody, inheritedBodyNode,
                 nodeWorld);
          return;
        }

        auto *body = node->getComponent<PhRigidBodyComponent3d>();
        const bool hasBody = body && body->isEnabled() &&
                             !body->hasFlag(PhComponentFlag::EditorOnly);
        const auto *copies =
            node->getEnabledComponent<PhCopyBodiesComponent3d>();
        if (copies && copies->hasFlag(PhComponentFlag::EditorOnly))
          copies = nullptr;
        PhPhysicsBodyDesc desc;
        if (hasBody) {
          desc.bodyId = body->id();
          desc.nodeId = node->id();
          desc.motion = body->effectiveMotionType();
          desc.localTransform = node->transform();
          desc.worldTransform = PhTransformf(node->worldMatrix());
          desc.linearVelocity = body->linearVelocity();
          desc.angularVelocity = body->angularVelocity();
          desc.mass = body->mass();
          desc.centerOfMass = body->centerOfMass();
          desc.inertiaDiagonal = body->inertiaDiagonal();
          desc.inertiaRotation = body->inertiaRotation();
          desc.gravityScale = body->gravityScale();
          desc.linearDamping = body->linearDamping();
          desc.angularDamping = body->angularDamping();
          desc.lockFlags = body->lockFlags();
          desc.continuousCollision = body->continuousCollision();
          desc.sleepEnabled = body->sleepEnabled();
          desc.startAsleep = body->startAsleep();
          desc.collisionExclusions = body->collisionExclusions();
          desc.fluidModel = body->fluidModel();
          desc.buoyancyScale = body->buoyancyScale();
          desc.bluntDrag = body->bluntDrag();
          desc.slenderDrag = body->slenderDrag();
          desc.angularDrag = body->fluidAngularDrag();
          desc.kuttaLift = body->kuttaLift();
          desc.magnusLift = body->magnusLift();
          desc.fluidSemiAxes = body->fluidSemiAxes();
          desc.fluidCenter = body->fluidCenter();
          desc.fluidRotation = body->fluidRotation();
          desc.settings = body->settings().shared();
          desc.fluidDensity = body->fluidDensity();
          desc.fluidViscosity = body->fluidViscosity();
          // The ambient fluid is a world property. When the world does not name
          // a medium, lift it from the bodies that opted in (they share one,
          // e.g. air) -- this is how an imported model brings its own.
          if (desc.fluidModel != PhPhysicsFluidModel::Disabled &&
              desc.fluidDensity > 0.0f && snapshot.world.fluidDensity <= 0.0f) {
            snapshot.world.fluidDensity = desc.fluidDensity;
            snapshot.world.fluidViscosity = desc.fluidViscosity;
          }
        }
        // Beside Copy Bodies, what the body and the colliders say goes for each
        // of the copies, and the node itself is no body.
        std::vector<PhCopyBodiesComponent3d::Part> copyParts;
        if (hasBody && !copies) {
          if (body->forceMask())
            moved.push_back({snapshot.bodies.size(), 1, body->forceMask()});
          snapshot.bodies.push_back(desc);
        }

        auto *owningBody = hasBody && !copies ? body : inheritedBody;
        auto *owningBodyNode = hasBody && !copies ? node : inheritedBodyNode;

        for (auto *collider : node->getComponents<PhColliderComponent3d>()) {
          if (!collider || !collider->isEnabled() ||
              collider->hasFlag(PhComponentFlag::EditorOnly))
            continue;

          PhPhysicsColliderDesc desc;
          PhCollisionShapeDesc shapeDesc;
          desc.colliderId = collider->id();
          desc.nodeId = node->id();
          // State the collider in its owning body's frame. When it sits on the
          // body node this is just its own local transform; on a descendant it
          // composes the intervening node transforms, so moving that node moves
          // the shape. Compose those from *local* transforms rather than
          // bodyWorld^-1 * colliderWorld: the latter is mathematically the same
          // but carries float noise from the body's world pose, which makes
          // this frame jitter every render-interpolated frame and spuriously
          // rebuilds a backend's compiled model (resetting the simulation).
          if (owningBody && !copies)
            desc.bodyId = owningBody->id();
          if (owningBodyNode && !copies) {
            PhMatrix4f relative = PhMatrix4f::Identity();
            for (PhNode3d *n = node; n && n != owningBodyNode; n = n->parent())
              relative = n->transform().toMatrix() * relative;
            desc.localTransform =
                PhTransformf(relative * collider->localTransform().toMatrix());
          } else {
            desc.localTransform = collider->localTransform();
          }
          desc.trigger = collider->isTrigger();
          desc.contactMargin = collider->contactMargin();
          desc.settings = collider->settings().shared();
          desc.surfaceLinearVelocity = collider->surfaceLinearVelocity();
          desc.surfaceAngularVelocity = collider->surfaceAngularVelocity();
          desc.layer = collider->layer();
          desc.mask = collider->mask();

          if (auto shapeRef = collider->shape(); auto *shape = shapeRef.get()) {
            desc.shapeId = shape->id();
            if (copies || shapeIds.insert(desc.shapeId).second) {
              shapeDesc.shapeId = shape->id();
              shapeDesc.type = shape->shapeType();
              shapeDesc.halfExtents = shape->halfExtents();
              shapeDesc.radius = shape->radius();
              shapeDesc.height = shape->height();
              if (auto mesh = shape->mesh(); mesh.get()) {
                shapeDesc.meshId = mesh->id();
                // What it collides with, which for a detailed mesh is a
                // simplified one (PhCollisionShapeResource::simplifyError).
                shapeDesc.mesh = shape->collisionMesh();
              }
              shapeDesc.heights = shape->heightField();
              if (!copies)
                snapshot.shapes.push_back(std::move(shapeDesc));
            }
          }

          if (auto materialRef = collider->material();
              auto *material = materialRef.get()) {
            desc.materialId = material->id();
            if (materialIds.insert(desc.materialId).second) {
              PhPhysicsMaterialDesc materialDesc;
              materialDesc.materialId = material->id();
              materialDesc.contactDimensions = material->contactDimensions();
              materialDesc.friction = material->friction();
              materialDesc.torsionalFriction = material->torsionalFriction();
              materialDesc.rollingFriction = material->rollingFriction();
              materialDesc.restitution = material->restitution();
              materialDesc.density = material->density();
              materialDesc.settings = material->settings().shared();
              snapshot.materials.push_back(std::move(materialDesc));
            }
          }

          if (!copies)
            snapshot.colliders.push_back(std::move(desc));
          else if (!desc.shapeId.empty())
            copyParts.push_back({std::move(desc), std::move(shapeDesc)});
        }

        if (copies) {
          desc.nodeId = node->id();
          auto told = copies->describe(desc, std::move(copyParts));
          if (hasBody && body->forceMask())
            moved.push_back({snapshot.bodies.size(), told.bodies.size(),
                             body->forceMask()});
          std::ranges::move(told.bodies, std::back_inserter(snapshot.bodies));
          std::ranges::move(told.colliders,
                            std::back_inserter(snapshot.colliders));
          for (PhCollisionShapeDesc &shape : told.shapes)
            if (shapeIds.insert(shape.shapeId).second)
              snapshot.shapes.push_back(std::move(shape));
        }

        for (auto *sensor : node->getComponents<PhTactileSensorComponent3d>()) {
          if (!sensor || !sensor->isEnabled() || !owningBody ||
              sensor->hasFlag(PhComponentFlag::EditorOnly) ||
              sensor->taxelPositions().empty())
            continue;
          PhPhysicsTactileSensorDesc desc;
          desc.sensorId = sensor->id();
          desc.nodeId = node->id();
          desc.bodyId = owningBody->id();
          if (owningBodyNode) {
            PhMatrix4f relative = PhMatrix4f::Identity();
            for (PhNode3d *n = node; n && n != owningBodyNode; n = n->parent())
              relative = n->transform().toMatrix() * relative;
            desc.localTransform = PhTransformf(relative);
          }
          desc.positions = sensor->taxelPositions();
          desc.normals = sensor->taxelNormals();
          desc.tangent1 = sensor->taxelTangent1();
          desc.tangent2 = sensor->taxelTangent2();
          desc.triangles = sensor->triangles();
          snapshot.tactileSensors.push_back(std::move(desc));
        }

        for (auto *joint : node->getComponents<PhJointComponent3d>()) {
          if (!joint || !joint->isEnabled() ||
              joint->hasFlag(PhComponentFlag::EditorOnly) || !body)
            continue;

          PhPhysicsJointDesc desc;
          desc.jointId = joint->id();
          desc.bodyId = body->id();
          if (auto connected = joint->connectedBody().get())
            desc.connectedBodyId = connected->id();
          desc.type = joint->jointType();
          desc.anchor = joint->anchor();
          desc.axis = joint->axis();
          desc.lowerLimit = joint->lowerLimit();
          desc.upperLimit = joint->upperLimit();
          desc.motorEnabled = joint->isMotorEnabled();
          desc.motorTarget = joint->motorTarget();
          desc.motorStrength = joint->motorStrength();
          desc.damping = joint->damping();
          desc.stiffness = joint->stiffness();
          desc.springReference = joint->springReference();
          desc.springYield = joint->springYield();
          desc.armature = joint->armature();
          desc.frictionLoss = joint->frictionLoss();
          desc.initialPosition = joint->initialPosition();
          desc.settings = joint->settings().shared();
          snapshot.joints.push_back(std::move(desc));
        }

        for (auto *actuator : node->getComponents<PhActuatorComponent3d>()) {
          if (!actuator || !actuator->isEnabled() ||
              actuator->hasFlag(PhComponentFlag::EditorOnly))
            continue;
          // Whichever transmission the actuator is wired to; without one it
          // drives nothing and is not a constraint on the simulation.
          PhPhysicsActuatorDesc desc;
          const auto &sliderCrank = actuator->sliderCrank();
          if (!sliderCrank.crankBodyId.empty() &&
              !sliderCrank.sliderBodyId.empty()) {
            desc.target = PhPhysicsActuatorTarget::SliderCrank;
            desc.sliderCrank = sliderCrank;
          } else if (auto *tendon = actuator->targetTendon().get()) {
            desc.target = PhPhysicsActuatorTarget::Tendon;
            desc.targetId = tendon->id();
          } else if (auto *targetBody = actuator->targetBody().get()) {
            desc.target = PhPhysicsActuatorTarget::Body;
            desc.targetId = targetBody->id();
            desc.forceGear = actuator->forceGear();
            desc.torqueGear = actuator->torqueGear();
            if (targetBody->node() && (desc.forceGear.squaredNorm() > 0.0f ||
                                       desc.torqueGear.squaredNorm() > 0.0f)) {
              desc.target = PhPhysicsActuatorTarget::Wrench;
              desc.wrenchFrame =
                  PhTransformf(targetBody->node()->worldMatrix().inverse() *
                               node->worldMatrix());
            }
          } else if (auto *joint = actuator->targetJoint().get()) {
            desc.target = PhPhysicsActuatorTarget::Joint;
            desc.targetId = joint->id();
          } else if (auto *deformable = actuator->targetDeformable().get()) {
            desc.target = PhPhysicsActuatorTarget::DeformableTwist;
            desc.targetId = deformable->id();
            desc.twistEdge = actuator->twistEdge();
          } else {
            continue;
          }
          desc.actuatorId = actuator->id();
          desc.type = actuator->actuatorType();
          desc.gear = actuator->gear();
          desc.gain = actuator->gain();
          desc.damping = actuator->damping();
          desc.bias = actuator->bias();
          desc.muscle = actuator->muscle();
          desc.ctrlMin = actuator->controlMin();
          desc.ctrlMax = actuator->controlMax();
          desc.forceMin = actuator->forceMin();
          desc.forceMax = actuator->forceMax();
          desc.noLoadSpeed = actuator->noLoadSpeed();
          desc.settings = actuator->settings().shared();
          desc.control = actuator->control();
          snapshot.actuators.push_back(std::move(desc));
        }

        for (auto *tendon : node->getComponents<PhTendonComponent3d>()) {
          if (!tendon || !tendon->isEnabled() ||
              tendon->hasFlag(PhComponentFlag::EditorOnly))
            continue;
          const auto describe = [&](PhPhysicsTendonDesc &desc) {
            desc.tendonId = tendon->id();
            desc.minLength = tendon->minLength();
            desc.maxLength = tendon->maxLength();
            desc.stiffness = tendon->stiffness();
            desc.damping = tendon->damping();
            desc.springMinLength = tendon->springMinLength();
            desc.springMaxLength = tendon->springMaxLength();
            desc.springYield = tendon->springYield();
            desc.tensionReference = tendon->tensionReference();
            desc.settings = tendon->settings().shared();
            desc.frictionSettings = tendon->frictionSettings().shared();
          };
          // A fixed tendon couples joints instead of measuring a path.
          if (!tendon->jointTerms().empty()) {
            PhPhysicsTendonDesc fixed;
            describe(fixed);
            fixed.jointTerms = tendon->jointTerms();
            snapshot.tendons.push_back(std::move(fixed));
            continue;
          }

          // A cord needs both ends; a partly-authored one is not a constraint.
          const auto &attachments = tendon->attachments();
          if (attachments.size() < 2)
            continue;
          bool complete = true;
          for (const auto &attachment : attachments)
            complete = complete && !attachment.bodyId.empty();
          if (!complete)
            continue;

          PhPhysicsTendonDesc desc;
          describe(desc);
          desc.attachments = attachments;
          snapshot.tendons.push_back(std::move(desc));
        }

        for (auto *coupling :
             node->getComponents<PhJointCouplingComponent3d>()) {
          if (!coupling || !coupling->isEnabled() ||
              coupling->hasFlag(PhComponentFlag::EditorOnly))
            continue;
          auto *jointA = coupling->jointA().get();
          if (!jointA)
            continue; // a coupling needs at least the first joint
          PhPhysicsJointCouplingDesc desc;
          desc.couplingId = coupling->id();
          desc.jointId1 = jointA->id();
          if (auto *jointB = coupling->jointB().get())
            desc.jointId2 = jointB->id();
          desc.polycoef = coupling->polycoef();
          desc.settings = coupling->settings().shared();
          snapshot.jointCouplings.push_back(std::move(desc));
        }

        for (auto *deformable :
             node->getComponents<PhDeformableComponent3d>()) {
          if (!deformable || !deformable->isEnabled() ||
              deformable->hasFlag(PhComponentFlag::EditorOnly))
            continue;
          auto desc = deformable->buildPhysicsDesc();
          const size_t elementSize =
              static_cast<size_t>(std::clamp(desc.dimension, 1, 3) + 1);
          if (!desc.vertices.empty() && desc.elements.size() >= elementSize &&
              desc.elements.size() % elementSize == 0)
            snapshot.deformables.push_back(std::move(desc));
        }

        for (size_t child = 0; child < node->childCount(); ++child)
          walk(node->getChild(child), owningBody, owningBodyNode, nodeWorld);
      };

  if (!rootNode()->isActive())
    return snapshot;
  for (size_t child = 0; child < rootNode()->childCount(); ++child)
    walk(rootNode()->getChild(child), nullptr, nullptr, sceneDefault);

  std::map<uint32_t, PhForceSampler> forces;
  for (const Moved &some : moved) {
    auto found = forces.find(some.mask);
    if (found == forces.end())
      found = forces
                  .emplace(some.mask,
                           PhForceSampler(phForcesOn(*rootNode(), some.mask,
                                                     PhMatrix4f::Identity()),
                                          contentTime()))
                  .first;
    for (size_t i = some.first; i < some.first + some.count; ++i) {
      PhPhysicsBodyDesc &body = snapshot.bodies[i];
      if (body.motion != PhPhysicsBodyMotion::Dynamic)
        continue;
      const PhForceSampler::Pull pull = found->second.at(
          PhVector3f(body.worldTransform.position() +
                     body.worldTransform.rotation() * body.centerOfMass));
      body.pull = {.push = pull.push, .grip = pull.grip, .blow = pull.blow};
    }
  }
  return snapshot;
}

void PhScene3d::setBodyWorldPose(const std::string &nodeId,
                                 const PhTransformf &worldPose) {
  auto *node = dynamic_cast<PhNode3d *>(findObjectById(nodeId));
  if (!node)
    return;
  // Set position/rotation in place; never assign a whole PhTransform (that
  // copies a null parent and severs the node's parent link, which breaks
  // nested bodies e.g. an imported model under a converted root).
  PhMatrix4f localMatrix = worldPose.toMatrix();
  if (auto *parent = node->parent())
    localMatrix = parent->worldMatrix().inverse() * localMatrix;
  const PhTransformf local(localMatrix);
  node->transform().setPosition(local.position());
  node->transform().setRotation(local.rotation());
}

void PhScene3d::setBodyWorldPoses(
    std::vector<std::pair<std::string, PhTransformf>> worldPoses) {
  struct PendingPose {
    PhNode3d *node = nullptr;
    PhTransformf worldPose;
    size_t depth = 0;
  };

  std::vector<PendingPose> pending;
  pending.reserve(worldPoses.size());
  for (auto &[nodeId, worldPose] : worldPoses) {
    auto *node = dynamic_cast<PhNode3d *>(findObjectById(nodeId));
    if (!node)
      continue;
    size_t depth = 0;
    for (auto *parent = node->parent(); parent; parent = parent->parent())
      ++depth;
    pending.push_back({node, std::move(worldPose), depth});
  }
  std::stable_sort(
      pending.begin(), pending.end(),
      [](const auto &a, const auto &b) { return a.depth < b.depth; });
  for (const auto &pose : pending)
    setBodyWorldPose(pose.node->id(), pose.worldPose);
}

void PhScene3d::applyPhysicsWriteBack(const PhPhysicsWriteBack &writeBack) {
  std::vector<std::pair<std::string, PhTransformf>> worldPoses;
  worldPoses.reserve(writeBack.bodies.size());
  std::unordered_map<std::string_view,
                     std::vector<const PhPhysicsBodyWriteBack *>>
      copies;
  for (const auto &body : writeBack.bodies) {
    // Of a copy, whose node stays where it is.
    if (const auto owner = PhCopyBodiesComponent3d::ownerOf(body.bodyId);
        !owner.empty()) {
      copies[owner].push_back(&body);
      continue;
    }
    auto *node = dynamic_cast<PhNode3d *>(findObjectById(body.nodeId));
    if (!node)
      continue;
    auto *rigidBody = node->getComponent<PhRigidBodyComponent3d>();
    // A kinematic body goes where its node says. The same pose back, through
    // the backend's arithmetic, would only walk the node away a little each
    // step, and leave the scene forever unsaved; so would a speed worked out
    // from it, which is saved too.
    if (rigidBody &&
        rigidBody->effectiveMotionType() == PhPhysicsBodyMotion::Kinematic)
      continue;
    if (body.hasTransform) {
      if (body.transformIsWorld) {
        worldPoses.emplace_back(body.nodeId, body.worldTransform);
      } else {
        node->transform().setPosition(body.localTransform.position());
        node->transform().setRotation(body.localTransform.rotation());
      }
    }
    if (body.hasVelocity && rigidBody &&
        (body.bodyId.empty() || rigidBody->id() == body.bodyId)) {
      rigidBody->setLinearVelocity(body.linearVelocity);
      rigidBody->setAngularVelocity(body.angularVelocity);
    }
  }
  for (const auto &[owner, bodies] : copies)
    if (auto *component = dynamic_cast<PhCopyBodiesComponent3d *>(
            findObjectById(std::string(owner))))
      component->apply(bodies);
  setBodyWorldPoses(std::move(worldPoses));
  for (const auto &deformable : writeBack.deformables) {
    auto *node = dynamic_cast<PhNode3d *>(findObjectById(deformable.nodeId));
    if (!node)
      continue;
    auto *component = node->getComponent<PhDeformableComponent3d>();
    if (!component || (!deformable.deformableId.empty() &&
                       component->id() != deformable.deformableId))
      continue;
    component->applyWorldVertices(deformable.worldVertices);
  }
  for (const auto &sensor : writeBack.tactileSensors) {
    auto *component = dynamic_cast<PhTactileSensorComponent3d *>(
        findObjectById(sensor.sensorId));
    if (!component)
      continue;
    component->applyValues(sensor.values);
  }
}
