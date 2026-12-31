#include "physics/PhPhysicsBodyChanges.hpp"

#include "core/PhHash.hpp"

#include <algorithm>
#include <iterator>
#include <string_view>

namespace {

void add(PhHash::Stream &stream, const PhTransformf &at) {
  stream << at.position().transpose() << ' ' << at.rotation().w() << ' '
         << at.rotation().x() << ' ' << at.rotation().y() << ' '
         << at.rotation().z() << ';';
}

// What a body is built of: not where it is, nor how fast.
void add(PhHash::Stream &stream, const PhPhysicsBodyDesc &body) {
  stream << body.nodeId << ':' << static_cast<int>(body.motion) << ':'
         << body.mass << ':' << body.centerOfMass.transpose() << ':'
         << body.inertiaDiagonal.transpose() << ':' << body.inertiaRotation.w()
         << ':' << body.inertiaRotation.x() << ':' << body.inertiaRotation.y()
         << ':' << body.inertiaRotation.z() << ':' << body.lockFlags << ':'
         << body.continuousCollision << ':' << body.sleepEnabled << ':'
         << body.startAsleep << ':' << static_cast<int>(body.fluidModel) << ':'
         << body.buoyancyScale << ':' << body.bluntDrag << ':'
         << body.slenderDrag << ':' << body.angularDrag << ':' << body.kuttaLift
         << ':' << body.magnusLift << ':' << body.settings.get() << ';';
}

void add(PhHash::Stream &stream, const PhPhysicsColliderDesc &collider) {
  stream << collider.colliderId << ':' << collider.shapeId << ':'
         << collider.materialId << ':' << collider.trigger << ':'
         << collider.layer << ':' << collider.mask << ':'
         << collider.contactMargin << ':'
         << collider.surfaceLinearVelocity.transpose() << ':'
         << collider.surfaceAngularVelocity.transpose() << ':'
         << collider.settings.get() << ':';
  add(stream, collider.localTransform);
}

void add(PhHash::Stream &stream, const PhCollisionShapeDesc &shape) {
  stream << static_cast<int>(shape.type) << ':' << shape.halfExtents.transpose()
         << ':' << shape.radius << ':' << shape.height << ':'
         << shape.mesh.get() << ':' << phPhysicsGroundKey(shape) << ';';
}

std::unordered_map<std::string, uint64_t>
keysOf(const PhPhysicsSceneSnapshot &snapshot) {
  std::unordered_map<std::string_view, const PhCollisionShapeDesc *> shapes;
  for (const PhCollisionShapeDesc &shape : snapshot.shapes)
    shapes.emplace(shape.shapeId, &shape);
  std::unordered_map<std::string, PhHash::Stream> streams;
  for (const PhPhysicsBodyDesc &body : snapshot.bodies)
    add(streams[body.bodyId], body);
  for (const PhPhysicsColliderDesc &collider : snapshot.colliders) {
    PhHash::Stream &stream = streams[collider.bodyId];
    add(stream, collider);
    if (const auto shape = shapes.find(collider.shapeId); shape != shapes.end())
      add(stream, *shape->second);
  }
  std::unordered_map<std::string, uint64_t> keys;
  for (const auto &[id, stream] : streams)
    keys.emplace(id, stream.value());
  return keys;
}

std::unordered_set<std::string> tiedIn(const PhPhysicsSceneSnapshot &snapshot) {
  std::unordered_set<std::string> tied{""};
  for (const PhPhysicsBodyDesc &body : snapshot.bodies)
    if (!body.collisionExclusions.empty()) {
      tied.insert(body.bodyId);
      tied.insert(body.collisionExclusions.begin(),
                  body.collisionExclusions.end());
    }
  for (const PhPhysicsJointDesc &joint : snapshot.joints) {
    tied.insert(joint.bodyId);
    tied.insert(joint.connectedBodyId);
  }
  for (const PhPhysicsActuatorDesc &actuator : snapshot.actuators) {
    tied.insert(actuator.targetId);
    tied.insert(actuator.sliderCrank.crankBodyId);
    tied.insert(actuator.sliderCrank.sliderBodyId);
  }
  for (const PhPhysicsTendonDesc &tendon : snapshot.tendons)
    for (const auto &attachment : tendon.attachments) {
      tied.insert(attachment.bodyId);
      tied.insert(attachment.sideBodyId);
    }
  return tied;
}

} // namespace

PhPhysicsBodyChanges::Others::Others(const PhPhysicsSceneSnapshot &snapshot)
    : filter(static_cast<int>(snapshot.world.collisionFilterMode)),
      materials(snapshot.materials), joints(snapshot.joints),
      actuators(snapshot.actuators), tendons(snapshot.tendons),
      couplings(snapshot.jointCouplings) {
  for (PhPhysicsJointDesc &joint : joints)
    joint.broken = false;
  for (PhPhysicsActuatorDesc &actuator : actuators)
    actuator.control = 0.0f;
}

void PhPhysicsBodyChanges::take(const PhPhysicsSceneSnapshot &snapshot) {
  _bodies = keysOf(snapshot);
  _tied = tiedIn(snapshot);
  _others = Others(snapshot);
  _isKnown = true;
}

std::optional<PhPhysicsBodyChanges::Change>
PhPhysicsBodyChanges::since(const PhPhysicsSceneSnapshot &snapshot) const {
  // What bends goes by what it touches in too many ways.
  if (!_isKnown || !snapshot.deformables.empty() ||
      !snapshot.tactileSensors.empty() || !(Others(snapshot) == _others))
    return std::nullopt;
  const auto keys = keysOf(snapshot);
  const auto tied = tiedIn(snapshot);
  const auto isFree = [&](const std::string &id) {
    return !_tied.contains(id) && !tied.contains(id);
  };
  Change change;
  for (const auto &[id, key] : _bodies) {
    const auto now = keys.find(id);
    if (now == keys.end())
      change.gone.push_back(id);
    else if (now->second != key)
      return std::nullopt; // one that stays, but as another
  }
  for (size_t i = 0; i < snapshot.bodies.size(); ++i) {
    const std::string &id = snapshot.bodies[i].bodyId;
    if (!_bodies.contains(id)) {
      if (!isFree(id))
        return std::nullopt;
      change.come.push_back(i);
    }
  }
  // Colliders of no body, or of one that is not told of, are in neither.
  if (!std::ranges::all_of(change.gone, isFree))
    return std::nullopt;
  // As it was: something else was what changed.
  if (change.gone.empty() && change.come.empty())
    return std::nullopt;
  return change;
}

void PhPhysicsHits::add(std::string_view body, std::string_view other,
                        const PhVector3f &point, const PhVector3f &impulse) {
  const float weight = impulse.norm();
  if (!(weight > 0.0f) || !point.toEigen().allFinite())
    return;
  std::string key(body);
  key += '\n';
  key += other;
  std::vector<size_t> &held = _of[key];
  for (const size_t i : held)
    if ((_hits[i].point - point).norm() < kPlace) {
      const float share = weight / (_weights[i] += weight);
      _hits[i].point = _hits[i].point + (point - _hits[i].point) * share;
      _hits[i].impulse = _hits[i].impulse + impulse;
      return;
    }
  held.push_back(_hits.size());
  _hits.push_back({std::string(body), std::string(other), point, impulse});
  _weights.push_back(weight);
}

void PhPhysicsHits::take(std::vector<PhPhysicsHit> &out) {
  std::ranges::move(_hits, std::back_inserter(out));
  clear();
}

void PhPhysicsHits::clear() {
  _hits.clear();
  _weights.clear();
  _of.clear();
}
