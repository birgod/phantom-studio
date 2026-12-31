#include "scene/3d/PhPhysicsWriter3d.hpp"

#include "core/PhObjectRegistry.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/physics/PhCopyBodiesComponent3d.hpp"
#include "scene/3d/components/physics/PhDeformableComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/3d/components/physics/PhTactileSensorComponent3d.hpp"
#include "scene/PhTreeChanges.hpp"

#include <algorithm>
#include <numeric>
#include <string_view>
#include <utility>

PhPhysicsWriter3d::Way::Taken PhPhysicsWriter3d::Way::take(double resultSimTime,
                                                           uint64_t now,
                                                           double frequency) {
  if (hasPrev && resultSimTime <= currSimTime)
    return Taken::Old;
  const bool isFirst = !std::exchange(hasPrev, true);
  if (isFirst) {
    prevSimTime = resultSimTime;
    presentationSimTime = resultSimTime;
  } else {
    const double wallDt = static_cast<double>(now - lastSampleTick) / frequency;
    const double simDt = resultSimTime - currSimTime;
    if (wallDt > 0.0 && simDt > 0.0) {
      const double measuredRate = std::clamp(simDt / wallDt, 0.05, 1.0);
      playbackRate = playbackRate > 0.0
                         ? 0.75 * playbackRate + 0.25 * measuredRate
                         : measuredRate;
    }
    prevSimTime = currSimTime;
    presentationSimTime = std::max(presentationSimTime, prevSimTime);
  }
  currSimTime = resultSimTime;
  lastSampleTick = now;
  lastRenderTick = now;
  return isFirst ? Taken::First : Taken::Next;
}

double PhPhysicsWriter3d::Way::advance(uint64_t now, double frequency) {
  if (lastRenderTick != 0 && playbackRate > 0.0) {
    const double wallDt = static_cast<double>(now - lastRenderTick) / frequency;
    presentationSimTime =
        std::min(currSimTime,
                 presentationSimTime + std::max(0.0, wallDt) * playbackRate);
  }
  lastRenderTick = now;
  const double interval = currSimTime - prevSimTime;
  return interval > 0.0
             ? std::clamp((presentationSimTime - prevSimTime) / interval, 0.0,
                          1.0)
             : 1.0;
}

size_t PhPhysicsWriter3d::depthOf(const PhNode3d &node) {
  size_t depth = 0;
  for (const auto *parent = node.parent(); parent; parent = parent->parent())
    ++depth;
  return depth;
}

PhPhysicsWriter3d::Pose PhPhysicsWriter3d::Pose::towards(const Pose &other,
                                                         float share) const {
  Pose pose;
  pose.position = position.lerp(other.position, share);
  pose.rotation = rotation.slerp(other.rotation, share);
  return pose;
}

void PhPhysicsWriter3d::place(PhNode3d &node, const PhTransformf &worldPose) {
  if (const auto *parent = node.parent())
    if (const PhMatrix4f world = parent->worldMatrix();
        !(world == PhMatrix4f::Identity())) {
      const PhTransformf local(world.inverse() * worldPose.toMatrix());
      return placeIn(node, local.position(), local.rotation());
    }
  placeIn(node, worldPose.position(), worldPose.rotation());
}

void PhPhysicsWriter3d::place(PhNode3d &node, const Pose &worldPose) {
  if (const auto *parent = node.parent();
      parent && !(parent->worldMatrix() == PhMatrix4f::Identity()))
    return place(node, PhTransformf(worldPose.position, worldPose.rotation));
  placeIn(node, worldPose.position, worldPose.rotation);
}

void PhPhysicsWriter3d::placeIn(PhNode3d &node, const PhVector3f &position,
                                const PhQuaternionf &rotation) {
  // Never assign a whole PhTransform: the scale is the node's own. One that
  // lies still tells nobody anything.
  PhTransformf &transform = node.transform();
  if (!(position == transform.position()) ||
      !(rotation.normalized() == transform.rotation()))
    transform.setPositionAndRotation(position, rotation);
}

PhNode3d *PhPhysicsWriter3d::movedNode(const Body &body) {
  if (body.isCopy)
    return nullptr;
  // A kinematic body goes where its node says. The same pose back, through the
  // backend's arithmetic, would only walk the node away a little each step, and
  // leave the scene forever unsaved; so would a speed worked out from it, which
  // is saved too.
  const auto *rigid = body.rigid.get();
  return rigid && rigid->effectiveMotionType() == PhPhysicsBodyMotion::Kinematic
             ? nullptr
             : body.node.get();
}

void PhPhysicsWriter3d::find(PhScene3d &scene,
                             const PhPhysicsWriteBack &result) {
  const bool isSame =
      std::exchange(_scene, scene.serial()) == scene.serial() &&
      std::ranges::equal(
          _bodies, result.bodies, [](const Body &held, const auto &body) {
            return held.nodeId == body.nodeId && held.bodyId == body.bodyId;
          });
  if (isSame && _tree == scene.treeChanges().now() &&
      _renames == PhObjectRegistry::renames())
    return;
  if (!isSame) {
    std::unordered_map<std::string, Body> before;
    for (Body &body : _bodies)
      if (!body.isCopy)
        before.emplace(body.nodeId, std::move(body));
    _bodies.clear();
    _bodies.reserve(result.bodies.size());
    for (const PhPhysicsBodyWriteBack &body : result.bodies) {
      const auto known = before.find(body.nodeId);
      Body &held = known != before.end()
                       ? _bodies.emplace_back(std::move(known->second))
                       : _bodies.emplace_back();
      held.bodyId = body.bodyId;
      held.nodeId = body.nodeId;
      held.isCopy = !PhCopyBodiesComponent3d::ownerOf(body.bodyId).empty();
      if (known != before.end())
        before.erase(known);
    }
  }
  findNodes(scene);
}

void PhPhysicsWriter3d::findNodes(PhScene3d &scene) {
  _tree = scene.treeChanges().now();
  _renames = PhObjectRegistry::renames();
  for (Body &body : _bodies) {
    if (body.isCopy)
      continue;
    PhNode3d *node = body.node.get();
    if (!node || node->scene() != &scene || node->id() != body.nodeId) {
      node = dynamic_cast<PhNode3d *>(scene.findObjectById(body.nodeId));
      body.node = node;
    }
    auto *rigid = node ? node->getComponent<PhRigidBodyComponent3d>() : nullptr;
    body.rigid = rigid;
    body.isRigids =
        rigid && (body.bodyId.empty() || rigid->id() == body.bodyId);
    body.depth = node ? depthOf(*node) : 0;
  }
  // A single result may contain both an articulated parent and its children.
  _order.resize(_bodies.size());
  std::iota(_order.begin(), _order.end(), 0u);
  std::ranges::stable_sort(
      _order, {}, [&](uint32_t index) { return _bodies[index].depth; });
}

void PhPhysicsWriter3d::apply(PhScene3d &scene,
                              const PhPhysicsWriteBack &result) {
  find(scene, result);
  std::unordered_map<std::string_view,
                     std::vector<const PhPhysicsBodyWriteBack *>>
      copies;
  for (size_t i = 0; i < _bodies.size(); ++i) {
    const PhPhysicsBodyWriteBack &body = result.bodies[i];
    if (_bodies[i].isCopy) {
      copies[PhCopyBodiesComponent3d::ownerOf(body.bodyId)].push_back(&body);
      continue;
    }
    PhNode3d *node = movedNode(_bodies[i]);
    if (!node)
      continue;
    if (body.hasTransform && !body.transformIsWorld)
      node->transform().setPositionAndRotation(body.localTransform.position(),
                                               body.localTransform.rotation());
    if (auto *rigid = _bodies[i].rigid.get();
        rigid && body.hasVelocity && _bodies[i].isRigids) {
      rigid->setLinearVelocity(body.linearVelocity);
      rigid->setAngularVelocity(body.angularVelocity);
    }
  }
  for (const auto &[owner, bodies] : copies)
    if (auto *component = dynamic_cast<PhCopyBodiesComponent3d *>(
            scene.findObjectById(owner)))
      component->apply(bodies);
  for (const uint32_t index : _order) {
    const PhPhysicsBodyWriteBack &body = result.bodies[index];
    if (body.hasTransform && body.transformIsWorld)
      if (PhNode3d *node = movedNode(_bodies[index]))
        place(*node, body.worldTransform);
  }
  for (const auto &deformable : result.deformables) {
    auto *node =
        dynamic_cast<PhNode3d *>(scene.findObjectById(deformable.nodeId));
    if (!node)
      continue;
    auto *component = node->getComponent<PhDeformableComponent3d>();
    if (!component || (!deformable.deformableId.empty() &&
                       component->id() != deformable.deformableId))
      continue;
    component->applyWorldVertices(deformable.worldVertices);
  }
  for (const auto &sensor : result.tactileSensors)
    if (auto *component = dynamic_cast<PhTactileSensorComponent3d *>(
            scene.findObjectById(sensor.sensorId)))
      component->applyValues(sensor.values);
}

void PhPhysicsWriter3d::take(const PhPhysicsWriteBack &result, double simTime,
                             uint64_t now, double frequency) {
  std::string_view copiesOf;
  for (size_t i = 0; i < _bodies.size() && i < result.bodies.size(); ++i) {
    const PhPhysicsBodyWriteBack &body = result.bodies[i];
    if (!body.hasTransform || !body.transformIsWorld)
      continue;
    _isUnderWay = true;
    Body &held = _bodies[i];
    if (held.isCopy) {
      if (const auto owner = PhCopyBodiesComponent3d::ownerOf(body.bodyId);
          owner != copiesOf) {
        copiesOf = owner;
        _copies[std::string(owner)].take(simTime, now, frequency);
      }
      continue;
    }
    // A body posed by its node is shown where that is, not put back to where
    // the solver last saw it.
    if (!movedNode(held)) {
      held.way = {};
      continue;
    }
    const auto taken = held.way.take(simTime, now, frequency);
    if (taken == Way::Taken::Old)
      continue;
    const Pose pose(body.worldTransform);
    held.prev = taken == Way::Taken::First ? pose : held.curr;
    held.curr = pose;
  }
}

void PhPhysicsWriter3d::present(PhScene3d &scene, uint64_t now,
                                double frequency) {
  if (!_isUnderWay)
    return;
  // Something of the tree may have gone since they were found.
  if (_tree != scene.treeChanges().now())
    findNodes(scene);
  for (const uint32_t index : _order) {
    Body &body = _bodies[index];
    PhNode3d *node = body.node.get();
    if (!body.way.hasPrev || !node)
      continue;
    const double share = body.way.advance(now, frequency);
    place(*node, body.prev == body.curr
                     ? body.curr
                     : body.prev.towards(body.curr, static_cast<float>(share)));
  }
  std::erase_if(_copies, [&](auto &entry) {
    auto *copies = dynamic_cast<PhCopyBodiesComponent3d *>(
        scene.findObjectById(entry.first));
    if (copies)
      copies->present(static_cast<float>(entry.second.advance(now, frequency)));
    return !copies;
  });
}

void PhPhysicsWriter3d::rest() {
  if (!std::exchange(_isUnderWay, false))
    return;
  for (Body &body : _bodies)
    body.way = {};
  _copies.clear();
}
