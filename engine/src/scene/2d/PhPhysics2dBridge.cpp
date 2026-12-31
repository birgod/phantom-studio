#include "scene/2d/PhPhysics2dBridge.hpp"

#include "PhEngine.hpp"
#include "core/PhHash.hpp"
#include "core/PhLog.hpp"
#include "core/PhRef.hpp"
#include "math/PhAABB.hpp"
#include "math/PhQuaternion.hpp"
#include "physics/PhPhysicsProvider.hpp"
#include "render/PhForceSampler.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/PhScene2d.hpp"
#include "scene/2d/components/PhColliderComponent2d.hpp"
#include "scene/2d/components/PhJointComponent2d.hpp"
#include "scene/2d/components/PhParticleForceComponent2d.hpp"
#include "scene/2d/components/PhPhysicsComponent2d.hpp"
#include "scene/2d/components/PhRigidBodyComponent2d.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <map>
#include <numbers>
#include <unordered_map>
#include <utility>

namespace {

constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;
// A frame's time beyond this many steps is dropped: a hitch is not caught up
// by a burst that makes the next frame late too.
constexpr int kMaxStepsPerFrame = 5;
// How far a node has to be from where the physics left it to be a teleport.
constexpr float kMovedBy = 1e-4f;

// The body's frame: where it is and which way it turns, not its scale.
PhMatrix4f frameMatrix(PhVector2f position, float angle) {
  PhMatrix4f m = PhMatrix4f::Identity();
  const float c = std::cos(angle), s = std::sin(angle);
  m(0, 0) = c;
  m(0, 1) = -s;
  m(1, 0) = s;
  m(1, 1) = c;
  m(0, 3) = position.x();
  m(1, 3) = position.y();
  return m;
}

PhVector2f apply(const PhMatrix4f &m, const PhVector2f &p) {
  return {m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 3),
          m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 3)};
}

// A frame (point, axis angle) of the world, in the frame `body`.
PhPhysics2dFrame frameIn(PhVector2f bodyPosition, float bodyAngle,
                         PhVector2f point, float angle) {
  const PhVector2f local =
      apply(frameMatrix(bodyPosition, bodyAngle).inverse(), point);
  return {local, angle - bodyAngle};
}

float wrapAngle(float a) {
  const float pi = std::numbers::pi_v<float>;
  return std::remainder(a, 2.0f * pi);
}

void hashNode(uint64_t &seed, const PhNode2d &node) {
  const float values[] = {node.position().x(), node.position().y(),
                          node.rotation(), node.scale().x(), node.scale().y()};
  PhHash::combineFloats(seed, values, std::size(values));
}

void hashString(uint64_t &seed, const std::string &text) {
  PhHash::combine(seed, std::hash<std::string>{}(text));
}

} // namespace

struct PhPhysics2dBridge::Impl {
  PhScene2d &scene;
  std::unique_ptr<PhPhysics2dWorld> world;
  std::string provider;
  bool running = false;
  bool tried = false;
  uint64_t signature = 0;
  uint64_t worldKey = 0;
  double accumulator = 0.0;
  float timeStep = 1.0f / 60.0f;

  struct Body {
    PhRef<PhNode2d> node;
    PhRigidBodyComponent2d *component = nullptr; // null: a collider's world
    PhBody2dMotion motion = PhBody2dMotion::Static;
    PhVector2f written{0.0f, 0.0f};
    float writtenAngle = 0.0f;
    PhVector3f reach{0.0f, 0.0f, 0.0f};
  };
  std::unordered_map<std::string, Body> bodies;
  PhPhysics2dSnapshot snapshot;
  PhRef<PhPhysicsWorldComponent2d> settings;
  std::vector<PhRef<PhNode2d>> reached; // by a Kill, over these steps

  explicit Impl(PhScene2d &s) : scene(s) {}

  // --- Collect --------------------------------------------------------------

  struct Gathered {
    PhPhysics2dSnapshot snapshot;
    std::unordered_map<std::string, Body> bodies;
    PhPhysicsWorldComponent2d *settings = nullptr;
    uint64_t signature = 0;
    std::vector<std::pair<PhNode2d *, PhJointComponent2d *>> joints;
    // The body each node's colliders and joints belong to.
    std::unordered_map<const PhNode2d *, std::string> bodyOf;
  };

  // The body a node belongs to, walking up: its id, or empty for the world.
  static std::string bodyAbove(const Gathered &g, PhNode2d *node) {
    for (PhNode2d *n = node; n; n = n->parent())
      if (auto it = g.bodyOf.find(n); it != g.bodyOf.end())
        return it->second;
    return {};
  }

  void gather(PhNode2d *node, PhNode2d *bodyNode, Gathered &g) {
    if (!node->isShown())
      return;
    if (!g.settings)
      g.settings = node->getEnabledComponent<PhPhysicsWorldComponent2d>();
    if (g.settings)
      PhHash::combine(g.signature, g.settings->physicsVersion());

    auto *rigid = node->getEnabledComponent<PhRigidBodyComponent2d>();
    const auto colliders = node->getComponents<PhColliderComponent2d>();
    const bool hasCollider =
        std::ranges::any_of(colliders, [](auto *c) { return c->isEnabled(); });

    // A collider with no body above it: its node is a body of the world's.
    PhNode2d *owner = rigid ? node : bodyNode;
    if (!owner && hasCollider)
      owner = node;
    PhPhysics2dBody *body = nullptr;
    if (owner == node) {
      g.snapshot.bodies.emplace_back();
      body = &g.snapshot.bodies.back();
      body->id = node->id();
      body->position = PhPhysicsComponent2d::worldPositionOf(*node);
      body->angle = PhPhysicsComponent2d::worldAngleOf(*node);
      Body entry;
      entry.node = PhRef<PhNode2d>(node);
      entry.component = rigid;
      if (rigid) {
        body->motion = rigid->motion();
        body->linearVelocity = rigid->linearVelocity();
        body->angularVelocity = rigid->angularVelocity() * kRadians;
        body->linearDamping = rigid->linearDamping();
        body->angularDamping = rigid->angularDamping();
        body->gravityScale = rigid->gravityScale();
        body->mass = rigid->mass();
        body->fixedRotation = rigid->fixedRotation();
        body->bullet = rigid->bullet();
        body->sleepEnabled = rigid->sleepEnabled();
        PhHash::combine(g.signature, rigid->physicsVersion());
      } else {
        body->motion = PhBody2dMotion::Static;
      }
      entry.motion = body->motion;
      entry.written = body->position;
      entry.writtenAngle = body->angle;
      g.bodies[body->id] = entry;
      g.bodyOf[node] = body->id;
      hashString(g.signature, body->id);
      PhHash::combine(g.signature, static_cast<uint64_t>(body->motion));
      // The body's own scale scales its shapes; where it is does not count.
      const float scale[] = {node->scale().x(), node->scale().y()};
      PhHash::combineFloats(g.signature, scale, 2);
    } else if (owner) {
      // Below its body: where it sits on the body is part of the shapes.
      hashNode(g.signature, *node);
      body = nullptr;
      for (auto &b : g.snapshot.bodies)
        if (b.id == owner->id())
          body = &b;
    }

    if (body && hasCollider) {
      const PhMatrix4f toBody =
          frameMatrix(body->position, body->angle).inverse() *
          node->worldMatrix();
      for (auto *collider : colliders) {
        if (!collider->isEnabled())
          continue;
        body->shapes.push_back(collider->describe(toBody));
        hashString(g.signature, collider->id());
        PhHash::combine(g.signature, collider->physicsVersion());
      }
    }

    for (auto *joint : node->getComponents<PhJointComponent2d>())
      if (joint->isEnabled()) {
        g.joints.emplace_back(node, joint);
        hashString(g.signature, joint->id());
        PhHash::combine(g.signature, joint->physicsVersion());
        hashString(g.signature, joint->connected().id());
      }

    for (auto *child : node->children())
      gather(child, owner, g);
  }

  void resolveJoints(Gathered &g) {
    for (auto [node, joint] : g.joints) {
      const std::string a = bodyAbove(g, node);
      if (a.empty() || !g.bodies.contains(a))
        continue;
      PhNode2d *connected = joint->connected().get();
      const std::string b = connected ? bodyAbove(g, connected) : std::string();
      if (a == b)
        continue;
      const auto &bodyA = g.bodies.at(a);
      const PhVector2f posA =
          PhPhysicsComponent2d::worldPositionOf(*bodyA.node);
      const float angA = PhPhysicsComponent2d::worldAngleOf(*bodyA.node);

      PhPhysics2dJoint desc;
      desc.id = joint->id();
      desc.type = joint->type();
      desc.bodyA = a;
      desc.bodyB = b;
      const PhVector2f anchor = apply(node->worldMatrix(), joint->anchor());
      const float axis = PhPhysicsComponent2d::worldAngleOf(*node) +
                         joint->axisAngle() * kRadians;
      PhVector2f other = anchor;
      if (desc.type == PhJoint2dType::Distance)
        other = connected
                    ? apply(connected->worldMatrix(), joint->connectedAnchor())
                    : joint->connectedAnchor();
      desc.frameA = frameIn(posA, angA, anchor, axis);
      if (b.empty()) {
        desc.frameB = {other, axis};
      } else {
        const auto &bodyB = g.bodies.at(b);
        desc.frameB = frameIn(
            PhPhysicsComponent2d::worldPositionOf(*bodyB.node),
            PhPhysicsComponent2d::worldAngleOf(*bodyB.node), other, axis);
      }
      desc.collideConnected = joint->collideConnected();
      const bool angular = desc.type == PhJoint2dType::Revolute;
      const float unit = angular ? kRadians : 1.0f;
      desc.enableLimit = joint->enableLimit();
      desc.lower = joint->lower() * unit;
      desc.upper = joint->upper() * unit;
      desc.enableMotor = joint->enableMotor();
      desc.motorSpeed =
          joint->motorSpeed() *
          (angular || desc.type == PhJoint2dType::Wheel ? kRadians : 1.0f);
      desc.maxMotorForce = joint->maxMotorForce();
      desc.enableSpring = joint->enableSpring();
      desc.hertz = joint->hertz();
      desc.dampingRatio = joint->dampingRatio();
      desc.length = joint->length() > 0.0f ? joint->length()
                                           : std::hypot(other.x() - anchor.x(),
                                                        other.y() - anchor.y());
      g.snapshot.joints.push_back(std::move(desc));
    }
  }

  Gathered gatherAll() {
    Gathered g;
    if (auto *root = scene.rootNode())
      gather(root, nullptr, g);
    resolveJoints(g);
    PhHash::combine(g.signature, g.snapshot.bodies.size());
    return g;
  }

  // --- Describe -------------------------------------------------------------

  void say(PhDiagnostic status) {
    if (auto *s = settings.get())
      s->setStatus(std::move(status));
  }

  void build(Gathered &g) {
    signature = g.signature;
    settings = PhRef<PhPhysicsWorldComponent2d>(g.settings);
    // Bodies gone from the world are told so; the rest keep what they were
    // pushed this frame -- an impulse with an edit is still an impulse.
    for (auto &[id, body] : bodies)
      if (body.component && !g.bodies.contains(id))
        body.component->setLive(false);
    bodies = std::move(g.bodies);
    snapshot = std::move(g.snapshot);
    for (const PhPhysics2dBody &body : snapshot.bodies)
      bodies.at(body.id).reach = reachOf(body);
    if (snapshot.bodies.empty()) {
      world.reset();
      say(PhDiagnostic::info("No bodies or colliders."));
      return;
    }
    // A change of the world's settings (its backend, gravity) is a new world.
    uint64_t key = 0;
    if (g.settings) {
      PhHash::combine(key, reinterpret_cast<uintptr_t>(g.settings));
      PhHash::combine(key, g.settings->physicsVersion());
    }
    if (key != worldKey)
      world.reset();
    worldKey = key;
    if (!world) {
      PhPhysics2dWorldDesc desc;
      if (g.settings) {
        desc.gravity = g.settings->gravity();
        desc.subSteps = g.settings->subSteps();
      }
      world = phCreate2dWorld(g.settings ? g.settings->providerName() : "",
                              desc, &provider);
      if (!world) {
        if (!tried)
          PH_LOG_WARN("2D physics: no backend is registered (turn on "
                      "PhantomBox2D); the scene plays without it");
        tried = true;
        say(PhDiagnostic::error(
            "No 2D physics backend: turn on PhantomBox2D."));
        return;
      }
    }
    timeStep = g.settings ? g.settings->timeStep() : 1.0f / 60.0f;
    world->rebuild(snapshot);
    for (auto &[id, body] : bodies)
      if (body.component)
        body.component->setLive(true);
    say(PhDiagnostic::ok(std::format("Playing on {}: {} bodies, {} joints.",
                                     provider, snapshot.bodies.size(),
                                     snapshot.joints.size())));
  }

  // --- Force ----------------------------------------------------------------

  // How far a body reaches along its own axes.
  static PhVector3f reachOf(const PhPhysics2dBody &body) {
    PhAABB box;
    const auto round = [&](const PhVector2f &at, float radius) {
      box.expand({at.x() - radius, at.y() - radius, 0.0f});
      box.expand({at.x() + radius, at.y() + radius, 0.0f});
    };
    for (const PhPhysics2dShape &shape : body.shapes) {
      if (shape.sensor)
        continue;
      if (shape.type == PhShape2dType::Circle)
        round(shape.center, shape.radius);
      else if (shape.type == PhShape2dType::Capsule)
        for (const PhVector2f &end : {shape.point0, shape.point1})
          round(end, shape.radius);
      else
        for (const PhVector2f &point : shape.points)
          round(point, shape.radius);
    }
    return box.isValid() ? PhVector3f((box.max - box.min) * 0.5f)
                         : PhVector3f(0.0f, 0.0f, 0.0f);
  }

  std::vector<PhParticleSystem::Force> forcesOf(uint32_t mask) const {
    std::vector<PhParticleSystem::Force> forces;
    for (auto *each : PhParticleForceRoll::of(&scene))
      if (const auto *force = dynamic_cast<PhParticleForceComponent2d *>(each);
          force && force->reaches(mask))
        forces.push_back(force->placed());
    return forces;
  }

  // The scene's forces on the bodies, for the next step.
  void pullBodies(float h) {
    if (std::ranges::none_of(bodies, [](const auto &entry) {
          return entry.second.component && entry.second.component->forceMask();
        }))
      return;
    std::map<uint32_t, PhForceSampler> samplers;
    std::vector<PhPhysics2dBodyState> states;
    world->writeBack(states);
    for (const PhPhysics2dBodyState &state : states) {
      const auto it = bodies.find(state.id);
      if (it == bodies.end() || !it->second.component ||
          it->second.motion != PhBody2dMotion::Dynamic)
        continue;
      const uint32_t mask = it->second.component->forceMask();
      if (!mask)
        continue;
      auto sampler = samplers.find(mask);
      if (sampler == samplers.end())
        sampler = samplers
                      .emplace(mask, PhForceSampler(forcesOf(mask),
                                                    scene.contentTime()))
                      .first;
      const PhVector2f &at = state.centerOfMass, &v = state.linearVelocity;
      const PhForceSampler::Pull pull = sampler->second.on(
          {.middle = {at.x(), at.y(), 0.0f},
           .rotation = PhQuaternionf(PhVector3f::UnitZ(), state.angle),
           .half = it->second.reach,
           .velocity = {v.x(), v.y(), 0.0f}});
      if (pull.ends)
        reached.push_back(it->second.node);
      world->pull(state.id,
                  {.push = pull.push,
                   .grip = pull.grip,
                   .blow = pull.blow,
                   .turn = pull.turn},
                  h);
    }
  }

  // --- Apply ----------------------------------------------------------------

  void stepOnce(float h, bool first, float frameTime) {
    for (auto &[id, body] : bodies) {
      PhNode2d *node = body.node.get();
      if (!node)
        continue;
      const PhVector2f at = PhPhysicsComponent2d::worldPositionOf(*node);
      const float angle = PhPhysicsComponent2d::worldAngleOf(*node);
      if (body.motion == PhBody2dMotion::Kinematic) {
        if (first)
          world->moveKinematic(id, at, angle, frameTime);
        continue;
      }
      if (first &&
          (std::hypot(at.x() - body.written.x(), at.y() - body.written.y()) >
               kMovedBy ||
           std::fabs(wrapAngle(angle - body.writtenAngle)) > kMovedBy)) {
        PhPhysics2dPush teleport;
        teleport.body = id;
        teleport.kind = PhPhysics2dPush::Kind::Teleport;
        teleport.value = at;
        teleport.scalar = angle;
        world->push(teleport);
        body.written = at;
        body.writtenAngle = angle;
      }
      if (first && body.component)
        for (auto push : body.component->takePushes()) {
          push.body = id;
          world->push(push);
        }
    }
    pullBodies(h);
    world->step(h);
  }

  void writeBack() {
    std::vector<PhPhysics2dBodyState> states;
    world->writeBack(states);
    for (const auto &state : states) {
      auto it = bodies.find(state.id);
      if (it == bodies.end() || it->second.motion != PhBody2dMotion::Dynamic)
        continue;
      Body &body = it->second;
      PhNode2d *node = body.node.get();
      if (!node)
        continue;
      PhNode2d *parent = node->parent();
      if (parent) {
        node->setPosition(parent->worldToLocal(state.position));
        node->setRotation(
            (state.angle - PhPhysicsComponent2d::worldAngleOf(*parent)) /
            kRadians);
      } else {
        node->setPosition(state.position);
        node->setRotation(state.angle / kRadians);
      }
      // Where it ended up after the round trip through the node.
      body.written = PhPhysicsComponent2d::worldPositionOf(*node);
      body.writtenAngle = PhPhysicsComponent2d::worldAngleOf(*node);
      if (body.component)
        body.component->receiveState(state);
    }
  }

  PhNode2d *nodeOf(const std::string &id) {
    auto it = bodies.find(id);
    return it == bodies.end() ? nullptr : it->second.node.get();
  }

  // Nodes are looked up again for each call: a script answering one may
  // delete the other.
  void deliver(const PhPhysics2dContact &contact) {
    const auto tell = [&](const std::string &to, const std::string &from) {
      PhNode2d *node = nodeOf(to);
      PhNode2d *other = nodeOf(from);
      if (!node)
        return;
      const bool begin = contact.phase == PhContact2dPhase::Begin;
      if (!contact.sensor)
        if (auto it = bodies.find(to);
            it != bodies.end() && it->second.component)
          it->second.component->addContacts(begin ? 1 : -1);
      std::vector<PhRef<PhComponent2d>> components;
      for (auto *c : node->allComponents())
        components.emplace_back(c);
      for (auto &ref : components) {
        auto *c = ref.get();
        if (!c || !c->isEnabled())
          continue;
        if (contact.sensor)
          begin ? c->onSensorEnter(other) : c->onSensorExit(other);
        else
          begin ? c->onContactBegin(other) : c->onContactEnd(other);
      }
    };
    tell(contact.bodyA, contact.bodyB);
    tell(contact.bodyB, contact.bodyA);
  }
};

PhPhysics2dBridge::PhPhysics2dBridge(PhScene2d &scene)
    : _impl(std::make_unique<Impl>(scene)) {}

PhPhysics2dBridge::~PhPhysics2dBridge() { stop(); }

void PhPhysics2dBridge::start() {
  stop();
  _impl->running = true;
  _impl->tried = false;
  auto g = _impl->gatherAll();
  _impl->build(g);
}

void PhPhysics2dBridge::stop() {
  if (!_impl->running && !_impl->world)
    return;
  for (auto &[id, body] : _impl->bodies)
    if (body.component)
      body.component->setLive(false);
  _impl->say(PhDiagnostic::info("Not playing."));
  _impl->world.reset();
  _impl->bodies.clear();
  _impl->reached.clear();
  _impl->snapshot = {};
  _impl->accumulator = 0.0;
  _impl->signature = 0;
  _impl->worldKey = 0;
  _impl->running = false;
}

void PhPhysics2dBridge::update(double deltaTime) {
  if (!_impl->running)
    return;
  auto g = _impl->gatherAll();
  // Rebuilt from where everything is now when something in it was edited.
  if (g.signature != _impl->signature)
    _impl->build(g);
  if (!_impl->world)
    return;

  _impl->accumulator += deltaTime;
  const float h = _impl->timeStep;
  int steps = 0;
  while (_impl->accumulator >= h && steps < kMaxStepsPerFrame) {
    _impl->stepOnce(h, steps == 0, static_cast<float>(deltaTime));
    _impl->accumulator -= h;
    ++steps;
    for (const auto &contact : _impl->world->drainContacts())
      _impl->deliver(contact);
    if (!_impl->world)
      return;
  }
  if (steps == kMaxStepsPerFrame)
    _impl->accumulator = 0.0;
  if (steps > 0)
    _impl->writeBack();
  // They are out of the world with the next update, which finds them off.
  for (const auto &node : std::exchange(_impl->reached, {}))
    if (PhNode2d *one = node.get())
      one->setActive(false);
}

bool PhPhysics2dBridge::isRunning() const {
  return _impl->running && _impl->world;
}

PhPhysics2dRayHit PhPhysics2dBridge::raycast(const PhVector2f &origin,
                                             const PhVector2f &direction,
                                             float distance,
                                             uint32_t mask) const {
  if (!_impl->world)
    return {};
  const float length = std::hypot(direction.x(), direction.y());
  if (length <= 0.0f || distance <= 0.0f)
    return {};
  const PhVector2f translation(direction.x() / length * distance,
                               direction.y() / length * distance);
  return _impl->world->raycast(origin, translation, mask);
}

const PhPhysics2dSnapshot &PhPhysics2dBridge::snapshot() const {
  return _impl->snapshot;
}
