#include "resource/3d/PhCollisionShapeResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPhysicsMaterialResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dImpl.hpp"
#include "scene/3d/components/physics/PhActuatorComponent3d.hpp"
#include "scene/3d/components/physics/PhColliderComponent3d.hpp"
#include "scene/3d/components/physics/PhDeformableComponent3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"
#include "scene/3d/components/physics/PhJointCouplingComponent3d.hpp"
#include "scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/3d/components/physics/PhTactileSensorComponent3d.hpp"
#include "scene/3d/components/physics/PhTendonComponent3d.hpp"

#include <algorithm>
#include <cmath>
#include <map>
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

std::vector<PhPhysicsWorldComponent3d *> PhScene3d::getPhysicsWorlds() const {
  std::vector<PhPhysicsWorldComponent3d *> worlds;
  std::function<void(PhNode3d *)> walk = [&](PhNode3d *node) {
    if (!node || node->hasFlag(PhNodeFlag::EditorOnly))
      return;
    for (auto *world : node->getComponents<PhPhysicsWorldComponent3d>())
      if (world && world->isEnabled())
        worlds.push_back(world);
    for (auto *child : node->getChildren())
      walk(child);
  };
  walk(_impl->rootNode.get());
  return worlds;
}

PhPhysicsSceneSnapshot PhScene3d::buildPhysicsSnapshot() const {
  const auto worlds = getPhysicsWorlds();
  return buildPhysicsSnapshot(worlds.empty() ? nullptr : worlds.front());
}

PhPhysicsSceneSnapshot
PhScene3d::buildPhysicsSnapshot(const PhPhysicsWorldComponent3d *world) const {
  PhPhysicsSceneSnapshot snapshot;
  if (!world)
    return snapshot;

  const auto worlds = getPhysicsWorlds();
  const PhPhysicsWorldComponent3d *sceneDefault =
      worlds.empty() ? nullptr : worlds.front();

  snapshot.world.sceneId = getId();
  snapshot.world.gravity = world->getGravity();
  snapshot.world.substeps = world->getSubsteps();
  snapshot.world.deterministic = world->getDeterministic();
  snapshot.world.collisionFilterMode = world->getCollisionFilterMode();
  snapshot.world.fluidDensity = world->getFluidDensity();
  snapshot.world.fluidViscosity = world->getFluidViscosity();
  snapshot.world.fluidVelocity = world->getFluidVelocity();
  snapshot.world.settings = world->getSettings().shared();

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
          for (size_t child = 0; child < node->getChildCount(); ++child)
            walk(node->getChild(child), inheritedBody, inheritedBodyNode,
                 nodeWorld);
          return;
        }

        auto *body = node->getComponent<PhRigidBodyComponent3d>();
        const bool hasBody = body && body->isEnabled() &&
                             !body->hasFlag(PhComponentFlag::EditorOnly);
        if (hasBody) {
          PhPhysicsBodyDesc desc;
          desc.bodyId = body->getId();
          desc.nodeId = node->getId();
          desc.motion = body->getEffectiveMotionType();
          desc.localTransform = node->transform();
          desc.worldTransform = PhTransformf(node->getWorldMatrix());
          desc.linearVelocity = body->getLinearVelocity();
          desc.angularVelocity = body->getAngularVelocity();
          desc.mass = body->getMass();
          desc.centerOfMass = body->getCenterOfMass();
          desc.inertiaDiagonal = body->getInertiaDiagonal();
          desc.inertiaRotation = body->getInertiaRotation();
          desc.gravityScale = body->getGravityScale();
          desc.linearDamping = body->getLinearDamping();
          desc.angularDamping = body->getAngularDamping();
          desc.lockFlags = body->getLockFlags();
          desc.continuousCollision = body->getContinuousCollision();
          desc.sleepEnabled = body->getSleepEnabled();
          desc.startAsleep = body->getStartAsleep();
          desc.collisionExclusions = body->getCollisionExclusions();
          desc.fluidModel = body->getFluidModel();
          desc.buoyancyScale = body->getBuoyancyScale();
          desc.bluntDrag = body->getBluntDrag();
          desc.slenderDrag = body->getSlenderDrag();
          desc.angularDrag = body->getFluidAngularDrag();
          desc.kuttaLift = body->getKuttaLift();
          desc.magnusLift = body->getMagnusLift();
          desc.fluidSemiAxes = body->getFluidSemiAxes();
          desc.fluidCenter = body->getFluidCenter();
          desc.fluidRotation = body->getFluidRotation();
          desc.settings = body->getSettings().shared();
          desc.fluidDensity = body->getFluidDensity();
          desc.fluidViscosity = body->getFluidViscosity();
          // The ambient fluid is a world property. When the world does not name
          // a medium, lift it from the bodies that opted in (they share one,
          // e.g. air) -- this is how an imported model brings its own.
          if (desc.fluidModel != PhPhysicsFluidModel::Disabled &&
              desc.fluidDensity > 0.0f && snapshot.world.fluidDensity <= 0.0f) {
            snapshot.world.fluidDensity = desc.fluidDensity;
            snapshot.world.fluidViscosity = desc.fluidViscosity;
          }
          snapshot.bodies.push_back(std::move(desc));
        }

        auto *owningBody = hasBody ? body : inheritedBody;
        auto *owningBodyNode = hasBody ? node : inheritedBodyNode;

        for (auto *collider : node->getComponents<PhColliderComponent3d>()) {
          if (!collider || !collider->isEnabled() ||
              collider->hasFlag(PhComponentFlag::EditorOnly))
            continue;

          PhPhysicsColliderDesc desc;
          desc.colliderId = collider->getId();
          desc.nodeId = node->getId();
          // State the collider in its owning body's frame. When it sits on the
          // body node this is just its own local transform; on a descendant it
          // composes the intervening node transforms, so moving that node moves
          // the shape. Compose those from *local* transforms rather than
          // bodyWorld^-1 * colliderWorld: the latter is mathematically the same
          // but carries float noise from the body's world pose, which makes
          // this frame jitter every render-interpolated frame and spuriously
          // rebuilds a backend's compiled model (resetting the simulation).
          if (owningBody)
            desc.bodyId = owningBody->getId();
          if (owningBodyNode) {
            PhMatrix4f relative = PhMatrix4f::Identity();
            for (PhNode3d *n = node; n && n != owningBodyNode;
                 n = n->getParent())
              relative = n->transform().toMatrix() * relative;
            desc.localTransform = PhTransformf(
                relative * collider->getLocalTransform().toMatrix());
          } else {
            desc.localTransform = collider->getLocalTransform();
          }
          desc.trigger = collider->isTrigger();
          desc.contactMargin = collider->getContactMargin();
          desc.settings = collider->getSettings().shared();
          desc.surfaceLinearVelocity = collider->getSurfaceLinearVelocity();
          desc.surfaceAngularVelocity = collider->getSurfaceAngularVelocity();
          desc.layer = collider->getLayer();
          desc.mask = collider->getMask();

          if (auto shapeRef = collider->getShape();
              auto *shape = shapeRef.get()) {
            desc.shapeId = shape->getId();
            if (shapeIds.insert(desc.shapeId).second) {
              PhCollisionShapeDesc shapeDesc;
              shapeDesc.shapeId = shape->getId();
              shapeDesc.type = shape->getShapeType();
              shapeDesc.halfExtents = shape->getHalfExtents();
              shapeDesc.radius = shape->getRadius();
              shapeDesc.height = shape->getHeight();
              if (auto mesh = shape->getMesh(); mesh.get()) {
                shapeDesc.meshId = mesh->getId();
                // What it collides with, which for a detailed mesh is a
                // simplified one (PhCollisionShapeResource::simplifyError).
                shapeDesc.mesh = shape->getCollisionMesh();
              }
              snapshot.shapes.push_back(std::move(shapeDesc));
            }
          }

          if (auto materialRef = collider->getMaterial();
              auto *material = materialRef.get()) {
            desc.materialId = material->getId();
            if (materialIds.insert(desc.materialId).second) {
              PhPhysicsMaterialDesc materialDesc;
              materialDesc.materialId = material->getId();
              materialDesc.contactDimensions = material->getContactDimensions();
              materialDesc.friction = material->getFriction();
              materialDesc.torsionalFriction = material->getTorsionalFriction();
              materialDesc.rollingFriction = material->getRollingFriction();
              materialDesc.restitution = material->getRestitution();
              materialDesc.density = material->getDensity();
              materialDesc.settings = material->getSettings().shared();
              snapshot.materials.push_back(std::move(materialDesc));
            }
          }

          snapshot.colliders.push_back(std::move(desc));
        }

        for (auto *sensor : node->getComponents<PhTactileSensorComponent3d>()) {
          if (!sensor || !sensor->isEnabled() || !owningBody ||
              sensor->hasFlag(PhComponentFlag::EditorOnly) ||
              sensor->getTaxelPositions().empty())
            continue;
          PhPhysicsTactileSensorDesc desc;
          desc.sensorId = sensor->getId();
          desc.nodeId = node->getId();
          desc.bodyId = owningBody->getId();
          if (owningBodyNode) {
            PhMatrix4f relative = PhMatrix4f::Identity();
            for (PhNode3d *n = node; n && n != owningBodyNode;
                 n = n->getParent())
              relative = n->transform().toMatrix() * relative;
            desc.localTransform = PhTransformf(relative);
          }
          desc.positions = sensor->getTaxelPositions();
          desc.normals = sensor->getTaxelNormals();
          desc.tangent1 = sensor->getTaxelTangent1();
          desc.tangent2 = sensor->getTaxelTangent2();
          desc.triangles = sensor->getTriangles();
          snapshot.tactileSensors.push_back(std::move(desc));
        }

        for (auto *joint : node->getComponents<PhJointComponent3d>()) {
          if (!joint || !joint->isEnabled() ||
              joint->hasFlag(PhComponentFlag::EditorOnly) || !body)
            continue;

          PhPhysicsJointDesc desc;
          desc.jointId = joint->getId();
          desc.bodyId = body->getId();
          if (auto connected = joint->getConnectedBody().get())
            desc.connectedBodyId = connected->getId();
          desc.type = joint->getJointType();
          desc.anchor = joint->getAnchor();
          desc.axis = joint->getAxis();
          desc.lowerLimit = joint->getLowerLimit();
          desc.upperLimit = joint->getUpperLimit();
          desc.motorEnabled = joint->isMotorEnabled();
          desc.motorTarget = joint->getMotorTarget();
          desc.motorStrength = joint->getMotorStrength();
          desc.damping = joint->getDamping();
          desc.stiffness = joint->getStiffness();
          desc.springReference = joint->getSpringReference();
          desc.springYield = joint->getSpringYield();
          desc.armature = joint->getArmature();
          desc.frictionLoss = joint->getFrictionLoss();
          desc.initialPosition = joint->getInitialPosition();
          desc.settings = joint->getSettings().shared();
          snapshot.joints.push_back(std::move(desc));
        }

        for (auto *actuator : node->getComponents<PhActuatorComponent3d>()) {
          if (!actuator || !actuator->isEnabled() ||
              actuator->hasFlag(PhComponentFlag::EditorOnly))
            continue;
          // Whichever transmission the actuator is wired to; without one it
          // drives nothing and is not a constraint on the simulation.
          PhPhysicsActuatorDesc desc;
          const auto &sliderCrank = actuator->getSliderCrank();
          if (!sliderCrank.crankBodyId.empty() &&
              !sliderCrank.sliderBodyId.empty()) {
            desc.target = PhPhysicsActuatorTarget::SliderCrank;
            desc.sliderCrank = sliderCrank;
          } else if (auto *tendon = actuator->getTargetTendon().get()) {
            desc.target = PhPhysicsActuatorTarget::Tendon;
            desc.targetId = tendon->getId();
          } else if (auto *targetBody = actuator->getTargetBody().get()) {
            desc.target = PhPhysicsActuatorTarget::Body;
            desc.targetId = targetBody->getId();
            desc.forceGear = actuator->getForceGear();
            desc.torqueGear = actuator->getTorqueGear();
            if (targetBody->getNode() &&
                (desc.forceGear.squaredNorm() > 0.0f ||
                 desc.torqueGear.squaredNorm() > 0.0f)) {
              desc.target = PhPhysicsActuatorTarget::Wrench;
              desc.wrenchFrame = PhTransformf(
                  targetBody->getNode()->getWorldMatrix().inverse() *
                  node->getWorldMatrix());
            }
          } else if (auto *joint = actuator->getTargetJoint().get()) {
            desc.target = PhPhysicsActuatorTarget::Joint;
            desc.targetId = joint->getId();
          } else if (auto *deformable = actuator->getTargetDeformable().get()) {
            desc.target = PhPhysicsActuatorTarget::DeformableTwist;
            desc.targetId = deformable->getId();
            desc.twistEdge = actuator->getTwistEdge();
          } else {
            continue;
          }
          desc.actuatorId = actuator->getId();
          desc.type = actuator->getActuatorType();
          desc.gear = actuator->getGear();
          desc.gain = actuator->getGain();
          desc.damping = actuator->getDamping();
          desc.bias = actuator->getBias();
          desc.muscle = actuator->getMuscle();
          desc.ctrlMin = actuator->getControlMin();
          desc.ctrlMax = actuator->getControlMax();
          desc.forceMin = actuator->getForceMin();
          desc.forceMax = actuator->getForceMax();
          desc.noLoadSpeed = actuator->getNoLoadSpeed();
          desc.settings = actuator->getSettings().shared();
          desc.control = actuator->getControl();
          snapshot.actuators.push_back(std::move(desc));
        }

        for (auto *tendon : node->getComponents<PhTendonComponent3d>()) {
          if (!tendon || !tendon->isEnabled() ||
              tendon->hasFlag(PhComponentFlag::EditorOnly))
            continue;
          const auto describe = [&](PhPhysicsTendonDesc &desc) {
            desc.tendonId = tendon->getId();
            desc.minLength = tendon->getMinLength();
            desc.maxLength = tendon->getMaxLength();
            desc.stiffness = tendon->getStiffness();
            desc.damping = tendon->getDamping();
            desc.springMinLength = tendon->getSpringMinLength();
            desc.springMaxLength = tendon->getSpringMaxLength();
            desc.springYield = tendon->getSpringYield();
            desc.tensionReference = tendon->getTensionReference();
            desc.settings = tendon->getSettings().shared();
            desc.frictionSettings = tendon->getFrictionSettings().shared();
          };
          // A fixed tendon couples joints instead of measuring a path.
          if (!tendon->getJointTerms().empty()) {
            PhPhysicsTendonDesc fixed;
            describe(fixed);
            fixed.jointTerms = tendon->getJointTerms();
            snapshot.tendons.push_back(std::move(fixed));
            continue;
          }

          // A cord needs both ends; a partly-authored one is not a constraint.
          const auto &attachments = tendon->getAttachments();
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
          auto *jointA = coupling->getJointA().get();
          if (!jointA)
            continue; // a coupling needs at least the first joint
          PhPhysicsJointCouplingDesc desc;
          desc.couplingId = coupling->getId();
          desc.jointId1 = jointA->getId();
          if (auto *jointB = coupling->getJointB().get())
            desc.jointId2 = jointB->getId();
          desc.polycoef = coupling->getPolycoef();
          desc.settings = coupling->getSettings().shared();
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

        for (size_t child = 0; child < node->getChildCount(); ++child)
          walk(node->getChild(child), owningBody, owningBodyNode, nodeWorld);
      };

  if (!getRootNode()->isActive())
    return snapshot;
  for (size_t child = 0; child < getRootNode()->getChildCount(); ++child)
    walk(getRootNode()->getChild(child), nullptr, nullptr, sceneDefault);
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
  if (auto *parent = node->getParent())
    localMatrix = parent->getWorldMatrix().inverse() * localMatrix;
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
    for (auto *parent = node->getParent(); parent; parent = parent->getParent())
      ++depth;
    pending.push_back({node, std::move(worldPose), depth});
  }
  std::stable_sort(
      pending.begin(), pending.end(),
      [](const auto &a, const auto &b) { return a.depth < b.depth; });
  for (const auto &pose : pending)
    setBodyWorldPose(pose.node->getId(), pose.worldPose);
}

void PhScene3d::applyPhysicsWriteBack(const PhPhysicsWriteBack &writeBack) {
  std::vector<std::pair<std::string, PhTransformf>> worldPoses;
  worldPoses.reserve(writeBack.bodies.size());
  for (const auto &body : writeBack.bodies) {
    auto *node = dynamic_cast<PhNode3d *>(findObjectById(body.nodeId));
    if (!node)
      continue;
    auto *rigidBody = node->getComponent<PhRigidBodyComponent3d>();
    // A kinematic body goes where its node says. The same pose back, through
    // the backend's arithmetic, would only walk the node away a little each
    // step, and leave the scene forever unsaved; so would a speed worked out
    // from it, which is saved too.
    if (rigidBody &&
        rigidBody->getEffectiveMotionType() == PhPhysicsBodyMotion::Kinematic)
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
        (body.bodyId.empty() || rigidBody->getId() == body.bodyId)) {
      rigidBody->setLinearVelocity(body.linearVelocity);
      rigidBody->setAngularVelocity(body.angularVelocity);
    }
  }
  setBodyWorldPoses(std::move(worldPoses));
  for (const auto &deformable : writeBack.deformables) {
    auto *node = dynamic_cast<PhNode3d *>(findObjectById(deformable.nodeId));
    if (!node)
      continue;
    auto *component = node->getComponent<PhDeformableComponent3d>();
    if (!component || (!deformable.deformableId.empty() &&
                       component->getId() != deformable.deformableId))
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
