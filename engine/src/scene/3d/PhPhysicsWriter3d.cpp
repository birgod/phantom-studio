#include "scene/3d/PhPhysicsWriter3d.hpp"

#include "core/PhObjectChanges.hpp"
#include "core/PhObjectRegistry.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/physics/PhCopyBodiesComponent3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/3d/components/physics/PhSimulatedShape3d.hpp"
#include "scene/3d/components/physics/PhTactileSensorComponent3d.hpp"
#include "scene/PhTreeChanges.hpp"

#include <algorithm>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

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

namespace {

// Of a pose in the world, under what `inverse` leads into. Under what mirrors
// it a node was told of as turned along x (PhPhysicsReader3d): back it goes.
PhTransformf localOf(const PhMatrix4f &inverse, const PhTransformf &worldPose) {
  PhMatrix4f local = inverse * worldPose.toMatrix();
  if (local.toEigen().topLeftCorner<3, 3>().determinant() < 0.0f)
    for (int row = 0; row < 3; ++row)
      local(row, 0) *= -1.0f;
  return PhTransformf(local);
}

} // namespace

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
      const PhTransformf local = localOf(world.inverse(), worldPose);
      placeIn(node, local.position(), local.rotation());
      return;
    }
  placeIn(node, worldPose.position(), worldPose.rotation());
}

bool PhPhysicsWriter3d::placeIn(PhNode3d &node, const PhVector3f &position,
                                const PhQuaternionf &rotation) {
  // Never assign a whole PhTransform: the scale is the node's own. One that
  // lies still tells nobody anything.
  PhTransformf &transform = node.transform();
  if (position == transform.position() &&
      rotation.normalized() == transform.rotation())
    return false;
  transform.setPositionAndRotation(position, rotation);
  return true;
}

bool PhPhysicsWriter3d::put(const PhScene3d &scene, Body &body,
                            const Pose &worldPose) {
  const Place &place = _places[body.place];
  // Whoever is told of a node that moved may have changed the tree since.
  if (!isInPlace(scene)) {
    if (PhNode3d *node = body.node.get())
      PhPhysicsWriter3d::place(
          *node, PhTransformf(worldPose.position, worldPose.rotation));
    return true;
  }
  if (place.above != kNone) {
    const Place &above = _places[place.above];
    Frame &frame = _frames[above.frame];
    if (!std::exchange(frame.isKnown, true)) {
      const PhMatrix4f world = above.node->worldMatrix();
      frame.isWorld = world == PhMatrix4f::Identity();
      if (!frame.isWorld)
        frame.inverse = world.inverse();
    }
    if (!frame.isWorld) {
      const PhTransformf local = localOf(
          frame.inverse, PhTransformf(worldPose.position, worldPose.rotation));
      return placeIn(*place.node, local.position(), local.rotation());
    }
  }
  return placeIn(*place.node, worldPose.position, worldPose.rotation);
}

PhPhysicsWriter3d::Said::Said(const PhPhysicsBodyWriteBack &body)
    : pose(body.transformIsWorld ? body.worldTransform : body.localTransform),
      linearVelocity(body.linearVelocity),
      angularVelocity(body.angularVelocity), hasTransform(body.hasTransform),
      isInWorld(body.transformIsWorld), hasVelocity(body.hasVelocity) {}

bool PhPhysicsWriter3d::isInPlace(const PhScene3d &scene) const {
  return _tree == scene.treeChanges().now();
}

void PhPhysicsWriter3d::take(const PhScene3d &scene, Body &body) {
  const bool isIn = isInPlace(scene);
  const Place &place = _places[body.place];
  PhRigidBodyComponent3d *rigid = isIn ? place.rigid : body.rigid.get();
  // A kinematic body goes where its node says. The same pose back, through the
  // backend's arithmetic, would only walk the node away a little each step, and
  // leave the scene forever unsaved; so would a speed worked out from it, which
  // is saved too.
  body.isMoved = (isIn || body.node.get()) &&
                 !(rigid && rigid->effectiveMotionType() ==
                                PhPhysicsBodyMotion::Kinematic);
  if (body.isMoved && rigid && body.isRigids && body.said.hasVelocity) {
    rigid->setLinearVelocity(body.said.linearVelocity);
    rigid->setAngularVelocity(body.said.angularVelocity);
  }
}

void PhPhysicsWriter3d::find(PhScene3d &scene,
                             const PhPhysicsWriteBack &result) {
  const bool isSame =
      std::exchange(_scene, scene.serial()) == scene.serial() &&
      std::ranges::equal(
          _names, result.bodies, [](const Name &held, const auto &body) {
            return held.nodeId == body.nodeId && held.bodyId == body.bodyId;
          });
  if (isSame && isInPlace(scene) && _renames == PhObjectRegistry::renames())
    return;
  if (!isSame) {
    std::unordered_map<std::string, Body> before;
    for (Name &name : _names)
      if (name.body != kNone)
        before.emplace(std::move(name.nodeId), std::move(_bodies[name.body]));
    _names.clear();
    _names.reserve(result.bodies.size());
    _bodies.clear();
    _bodies.reserve(result.bodies.size());
    for (const PhPhysicsBodyWriteBack &body : result.bodies) {
      Name &name = _names.emplace_back(Name{body.bodyId, body.nodeId});
      if (!PhCopyBodiesComponent3d::ownerOf(body.bodyId).empty())
        continue;
      name.body = static_cast<uint32_t>(_bodies.size());
      const auto known = before.find(body.nodeId);
      if (known == before.end()) {
        _bodies.emplace_back();
        continue;
      }
      _bodies.push_back(std::move(known->second));
      before.erase(known);
    }
  }
  findNodes(scene);
}

void PhPhysicsWriter3d::findNodes(PhScene3d &scene) {
  _tree = scene.treeChanges().now();
  _renames = PhObjectRegistry::renames();
  _changesUntil = PhObjectChanges::now();
  _places.clear();
  _frames.clear();
  _rigidsAt.clear();
  _placeOf.keep(0, 2 * _bodies.size() + 8);
  std::vector<std::pair<uint64_t, Name *>> found; // PhObject::serial
  found.reserve(_bodies.size());
  for (Name &name : _names) {
    if (name.body == kNone)
      continue;
    Body &body = _bodies[name.body];
    PhNode3d *node = body.node.get();
    if (!node || node->scene() != &scene || node->id() != name.nodeId) {
      node = dynamic_cast<PhNode3d *>(scene.findObjectById(name.nodeId));
      body.node = node;
    }
    auto *rigid = node ? node->getComponent<PhRigidBodyComponent3d>() : nullptr;
    body.rigid = rigid;
    body.isRigids =
        rigid && (name.bodyId.empty() || rigid->id() == name.bodyId);
    body.isNew = true;
    body.place = kNone;
    found.emplace_back(node ? node->serial() : 0, &name);
  }
  std::ranges::sort(found);
  std::vector<Body> bodies;
  bodies.reserve(found.size());
  for (const auto &[serial, name] : found) {
    const auto at = static_cast<uint32_t>(bodies.size());
    Body &body =
        bodies.emplace_back(std::move(_bodies[std::exchange(name->body, at)]));
    if (!serial)
      continue; // it has no node
    body.place = placeOf(*body.node.get());
    _places[body.place].body = at;
    _places[body.place].rigid = body.rigid.get();
  }
  _bodies = std::move(bodies);
  for (uint32_t at = 0; at < _places.size(); ++at)
    if (const auto *rigid = _places[at].rigid;
        rigid && _placeOf.add(rigid->serial()))
      _rigidsAt.push_back(at);
  _due.assign(_places.size(), IsDue);
  _hasMoved.resize(_places.size());
}

// A single result may contain both an articulated parent and its children.
uint32_t PhPhysicsWriter3d::placeOf(PhNode3d &node) {
  if (const uint32_t at = _placeOf.find(node.serial()); at != kNone)
    return at;
  uint32_t above = kNone;
  if (PhNode3d *parent = node.parent()) {
    above = placeOf(*parent);
    if (uint32_t &frame = _places[above].frame; frame == kNone) {
      frame = static_cast<uint32_t>(_frames.size());
      _frames.emplace_back();
    }
  }
  _placeOf.add(node.serial());
  _places.push_back({.node = &node, .above = above});
  return static_cast<uint32_t>(_places.size() - 1);
}

void PhPhysicsWriter3d::takeChanges() {
  _changed.clear();
  if (!PhObjectChanges::since(_changesUntil, _changed)) {
    std::ranges::fill(_due, IsDue);
    return;
  }
  for (const uint64_t serial : _changed)
    if (const uint32_t at = _placeOf.find(serial); at != kNone)
      _due[at < _places.size() ? at : _rigidsAt[at - _places.size()]] = IsDue;
}

template <typename Put>
void PhPhysicsWriter3d::eachBody(Due due, const Put &put) {
  for (uint32_t at = 0; at < _places.size(); ++at) {
    const Place &place = _places[at];
    const bool isDue = _due[at] & due;
    _due[at] &= ~due;
    bool hasMoved = isDue || (place.above != kNone && _hasMoved[place.above]);
    if (place.body != kNone && put(_bodies[place.body], isDue, hasMoved))
      hasMoved = true;
    _hasMoved[at] = hasMoved;
    if (hasMoved && place.frame != kNone)
      _frames[place.frame].isKnown = false;
  }
}

namespace {

// What gives way to what it had to take. ⚠️ While the bodies are still told of
// as they were before the step.
void breakThings(PhScene3d &scene, const PhPhysicsWriteBack &result) {
  for (const PhPhysicsJointWriteBack &load : result.joints)
    if (auto *joint = dynamic_cast<PhJointComponent3d *>(
            scene.findObjectById(load.jointId)))
      joint->bear(load.force, load.torque);
  if (result.hits.empty())
    return;
  using Copies = PhCopyBodiesComponent3d;
  const auto copiesOf = [&](std::string_view bodyId) {
    const std::string_view owner = Copies::ownerOf(bodyId);
    return owner.empty() ? nullptr
                         : dynamic_cast<Copies *>(scene.findObjectById(owner));
  };
  Copies::Results results;
  for (const PhPhysicsBodyWriteBack &body : result.bodies)
    results.emplace(body.bodyId, &body);
  std::map<Copies *, std::vector<Copies::Strike>> strikes;
  for (const PhPhysicsHit &hit : result.hits) {
    Copies *copies = copiesOf(hit.bodyId);
    if (!copies)
      continue;
    Copies::Strike strike{.hit = &hit, .other = {}};
    if (const Copies *others = copiesOf(hit.otherId))
      strike.other = others->motionOf(hit.otherId);
    else if (const auto *rigid = dynamic_cast<PhRigidBodyComponent3d *>(
                 scene.findObjectById(hit.otherId)))
      strike.other = {rigid->effectiveMotionType() ==
                          PhPhysicsBodyMotion::Dynamic,
                      rigid->linearVelocity(), rigid->angularVelocity()};
    strikes[copies].push_back(strike);
  }
  for (const auto &[copies, all] : strikes)
    copies->strike(all, results);
}

} // namespace

void PhPhysicsWriter3d::apply(PhScene3d &scene,
                              const PhPhysicsWriteBack &result) {
  breakThings(scene, result);
  find(scene, result);
  takeChanges();
  std::unordered_map<std::string_view,
                     std::vector<const PhPhysicsBodyWriteBack *>>
      copies;
  for (size_t i = 0; i < _names.size(); ++i) {
    const PhPhysicsBodyWriteBack &body = result.bodies[i];
    if (_names[i].body == kNone) {
      copies[PhCopyBodiesComponent3d::ownerOf(body.bodyId)].push_back(&body);
      continue;
    }
    Body &held = _bodies[_names[i].body];
    if (held.place == kNone)
      continue;
    const Said said(body);
    const bool isNew = std::exchange(held.isNew, false);
    if (!isNew && said == held.said)
      continue;
    held.said = said;
    // Only by a change of its own does a body cease to go where its node says.
    if (isNew || held.isMoved)
      _due[held.place] |= ToApply;
  }
  for (const auto &[owner, bodies] : copies)
    if (auto *component = dynamic_cast<PhCopyBodiesComponent3d *>(
            scene.findObjectById(owner)))
      component->apply(bodies);
  eachBody(ToApply, [&](Body &body, bool isDue, bool hasMoved) {
    if (isDue)
      take(scene, body);
    if (!hasMoved || !body.isMoved || !body.said.hasTransform)
      return false;
    if (body.said.isInWorld)
      return put(scene, body, body.said.pose);
    PhNode3d *node =
        isInPlace(scene) ? _places[body.place].node : body.node.get();
    return node &&
           placeIn(*node, body.said.pose.position, body.said.pose.rotation);
  });
  for (const auto &deformable : result.deformables) {
    auto *node =
        dynamic_cast<PhNode3d *>(scene.findObjectById(deformable.nodeId));
    if (!node)
      continue;
    for (auto *shape : node->getComponents<PhSimulatedShape3d>())
      if (shape->isCalled(deformable.deformableId)) {
        shape->applyWorldVertices(deformable.worldVertices);
        break;
      }
  }
  for (const auto &sensor : result.tactileSensors)
    if (auto *component = dynamic_cast<PhTactileSensorComponent3d *>(
            scene.findObjectById(sensor.sensorId)))
      component->applyValues(sensor.values);
}

void PhPhysicsWriter3d::take(const PhPhysicsWriteBack &result, double simTime,
                             uint64_t now, double frequency) {
  if (_names.empty())
    return;
  std::string_view copiesOf;
  for (size_t i = 0; i < _names.size() && i < result.bodies.size(); ++i) {
    const PhPhysicsBodyWriteBack &body = result.bodies[i];
    if (_names[i].body != kNone || !body.hasTransform || !body.transformIsWorld)
      continue;
    _isUnderWay = true;
    if (const auto owner = PhCopyBodiesComponent3d::ownerOf(body.bodyId);
        owner != copiesOf) {
      copiesOf = owner;
      _copies[std::string(owner)].take(simTime, now, frequency);
    }
  }
  const bool isOld = _way.take(simTime, now, frequency) == Way::Taken::Old;
  for (Body &held : _bodies) {
    // A body posed by its node is shown where that is, not put back to where
    // the solver last saw it.
    if (!held.isMoved) {
      held.isUnderWay = false;
      continue;
    }
    if (!held.said.hasTransform || !held.said.isInWorld) {
      if (!isOld)
        held.prev = held.curr;
      continue;
    }
    _isUnderWay = true;
    if (const bool isFirst = !std::exchange(held.isUnderWay, true);
        isFirst || !isOld) {
      held.prev = isFirst ? held.said.pose : held.curr;
      held.curr = held.said.pose;
    }
  }
}

void PhPhysicsWriter3d::present(PhScene3d &scene, uint64_t now,
                                double frequency) {
  if (!_isUnderWay)
    return;
  // Something of the tree may have gone since they were found.
  if (!isInPlace(scene))
    findNodes(scene);
  takeChanges();
  const auto share = static_cast<float>(_way.advance(now, frequency));
  eachBody(ToPresent, [&](Body &body, bool, bool hasMoved) {
    if (!body.isUnderWay)
      return false;
    if (body.prev == body.curr)
      return hasMoved && put(scene, body, body.curr);
    return put(scene, body, body.prev.towards(body.curr, share));
  });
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
    body.isUnderWay = false;
  _way = {};
  _copies.clear();
}
