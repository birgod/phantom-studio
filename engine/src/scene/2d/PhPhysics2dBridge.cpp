#include "scene/2d/PhPhysics2dBridge.hpp"

#include "PhEngine.hpp"
#include "core/PhHash.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectChanges.hpp"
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
#include "scene/PhSerialPlaces.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <map>
#include <numbers>
#include <optional>
#include <unordered_map>
#include <utility>

namespace {

constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;
// A frame's time beyond this many steps is dropped: a hitch is not caught up
// by a burst that makes the next frame late too.
constexpr int kMaxStepsPerFrame = 5;
// How far a node has to be from where the physics left it to be a teleport.
constexpr float kMovedBy = 1e-4f;
constexpr size_t kNoBody = SIZE_MAX;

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
  bool isBuilt = false;
  uint64_t signature = 0;
  uint64_t worldKey = 0;
  double accumulator = 0.0;
  float timeStep = 1.0f / 60.0f;

  struct Body {
    PhRef<PhNode2d> node;
    // Null: a collider's world. ⚠️ Not by its address alone: one may go while
    // it plays, and the next may lie where it lay.
    PhRef<PhRigidBodyComponent2d> component;
    PhBody2dMotion motion = PhBody2dMotion::Static;
    PhVector2f written{0.0f, 0.0f};
    float writtenAngle = 0.0f;
    PhVector3f reach{0.0f, 0.0f, 0.0f};
    std::string id;
    // Those below it are the next ones, before this.
    uint32_t endBelow = 0;
    bool isBelow = false; // another one
    // It may be elsewhere than where it was written.
    bool isDue = true;
    // What the physics said last, once it was written to the node, which then
    // had this place in its own frame.
    std::optional<PhPhysics2dBodyState> said;
    PhVector2f place{0.0f, 0.0f};
    float turn = 0.0f;
  };
  std::vector<Body> bodies; // in tree order
  std::unordered_map<std::string, uint32_t> bodyAt;

  // What the world was built from, each as it was then. As long as the tree
  // stays and none of these is another, so does the world: nothing else is
  // looked at in a step.
  struct Watched {
    enum class Kind : uint8_t {
      Component, // by its physicsVersion()
      Body,      // by its scale; where it is, is the physics' to say
      Below,     // part of the shapes of the body it is below, by its place
      Above      // of bodies, which it takes along
    };
    Kind kind = Kind::Component;
    const PhObject *object = nullptr;
    uint64_t version = 0;
    PhVector2f place{0.0f, 0.0f};
    float turn = 0.0f;
    PhVector2f scale{1.0f, 1.0f};
    uint32_t body = 0, endBody = 0; // itself or those below
  };
  std::vector<Watched> watched;
  PhSerialPlaces watchedAt;
  uint64_t tree = 0, state = 0;
  uint64_t changesUntil = 0;
  std::vector<uint64_t> changed;
  PhPhysics2dSnapshot snapshot;
  PhRef<PhPhysicsWorldComponent2d> settings;
  std::vector<PhRef<PhNode2d>> reached; // by a Kill, over these steps

  explicit Impl(PhScene2d &s) : scene(s) {}

  // --- Collect --------------------------------------------------------------

  struct Gathered {
    PhPhysics2dSnapshot snapshot;
    std::vector<Body> bodies; // as the snapshot's
    std::vector<Watched> watched;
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

  static void watch(Gathered &g, const PhPhysicsComponent2d &component) {
    g.watched.push_back(
        {.object = &component, .version = component.physicsVersion()});
  }
  static void watch(Gathered &g, Watched::Kind kind, const PhNode2d &node,
                    size_t body) {
    g.watched.push_back({.kind = kind,
                         .object = &node,
                         .place = node.position(),
                         .turn = node.rotation(),
                         .scale = node.scale(),
                         .body = static_cast<uint32_t>(body),
                         .endBody = static_cast<uint32_t>(g.bodies.size())});
  }

  // `above` is the body the node is below, or kNoBody. Returns whether it or
  // what is below it is part of that body.
  bool gather(PhNode2d *node, size_t above, Gathered &g) {
    if (!node->isShown())
      return false;
    if (!g.settings) {
      g.settings = node->getEnabledComponent<PhPhysicsWorldComponent2d>();
      if (g.settings)
        watch(g, *g.settings);
    }
    if (g.settings)
      PhHash::combine(g.signature, g.settings->physicsVersion());

    auto *rigid = node->getEnabledComponent<PhRigidBodyComponent2d>();
    const auto colliders = node->getComponents<PhColliderComponent2d>();
    const bool hasCollider =
        std::ranges::any_of(colliders, [](auto *c) { return c->isEnabled(); });

    // A collider with no body above it: its node is a body of the world's.
    const size_t firstBody = g.bodies.size();
    const bool isBody = rigid || (above == kNoBody && hasCollider);
    const size_t owner = isBody ? firstBody : above;
    if (isBody) {
      PhPhysics2dBody *body = &g.snapshot.bodies.emplace_back();
      body->id = node->id();
      body->position = PhPhysicsComponent2d::worldPositionOf(*node);
      body->angle = PhPhysicsComponent2d::worldAngleOf(*node);
      Body &entry = g.bodies.emplace_back();
      entry.id = body->id;
      entry.isBelow = above != kNoBody;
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
        watch(g, *rigid);
      } else {
        body->motion = PhBody2dMotion::Static;
      }
      entry.motion = body->motion;
      entry.written = body->position;
      entry.writtenAngle = body->angle;
      g.bodyOf[node] = body->id;
      hashString(g.signature, body->id);
      PhHash::combine(g.signature, static_cast<uint64_t>(body->motion));
      // The body's own scale scales its shapes; where it is does not count.
      const float scale[] = {node->scale().x(), node->scale().y()};
      PhHash::combineFloats(g.signature, scale, 2);
    }

    bool isPart = false;
    if (owner != kNoBody && hasCollider) {
      isPart = true;
      PhPhysics2dBody &body = g.snapshot.bodies[owner];
      const PhMatrix4f toBody =
          frameMatrix(body.position, body.angle).inverse() *
          node->worldMatrix();
      for (auto *collider : colliders) {
        if (!collider->isEnabled())
          continue;
        body.shapes.push_back(collider->describe(toBody));
        hashString(g.signature, collider->id());
        PhHash::combine(g.signature, collider->physicsVersion());
        watch(g, *collider);
      }
    }
    for (auto *joint : node->getComponents<PhJointComponent2d>())
      if (joint->isEnabled()) {
        g.joints.emplace_back(node, joint);
        hashString(g.signature, joint->id());
        PhHash::combine(g.signature, joint->physicsVersion());
        hashString(g.signature, joint->connected().id());
        watch(g, *joint);
        isPart = true;
      }

    for (size_t i = 0; i < node->childCount(); ++i)
      if (gather(node->getChild(i), owner, g))
        isPart = true;
    if (isBody) {
      g.bodies[firstBody].endBelow = static_cast<uint32_t>(g.bodies.size());
      watch(g, Watched::Kind::Body, *node, firstBody);
      return false;
    }
    if (above != kNoBody && isPart) {
      // Where it sits on the body is part of the shapes.
      hashNode(g.signature, *node);
      watch(g, Watched::Kind::Below, *node, firstBody);
    } else if (firstBody < g.bodies.size()) {
      watch(g, Watched::Kind::Above, *node, firstBody);
    }
    return isPart;
  }

  void resolveJoints(Gathered &g) {
    if (g.joints.empty())
      return;
    std::unordered_map<std::string, const Body *> byId;
    for (const Body &body : g.bodies)
      byId.emplace(body.id, &body);
    const auto at = [&](const std::string &id) -> const Body & {
      return *byId.at(id);
    };
    for (auto [node, joint] : g.joints) {
      const std::string a = bodyAbove(g, node);
      if (a.empty())
        continue;
      PhNode2d *connected = joint->connected().get();
      const std::string b = connected ? bodyAbove(g, connected) : std::string();
      if (a == b)
        continue;
      const auto &bodyA = at(a);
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
        const auto &bodyB = at(b);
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
      gather(root, kNoBody, g);
    resolveJoints(g);
    PhHash::combine(g.signature, g.snapshot.bodies.size());
    return g;
  }

  // Whether the world may have to be another; and notes which bodies may be
  // elsewhere. ⚠️ What is watched is asked nothing before it is known that
  // nothing went.
  bool isOther() {
    changed.clear();
    if (tree != scene.treeRevision() || state != scene.stateRevision() ||
        !PhObjectChanges::since(changesUntil, changed))
      return true;
    for (const uint64_t serial : changed) {
      const uint32_t found = watchedAt.find(serial);
      if (found == PhSerialPlaces::kNone)
        continue;
      const Watched &was = watched[found];
      if (was.kind == Watched::Kind::Component) {
        if (static_cast<const PhPhysicsComponent2d *>(was.object)
                ->physicsVersion() != was.version)
          return true;
        continue;
      }
      const auto &node = static_cast<const PhNode2d &>(*was.object);
      if (was.kind == Watched::Kind::Above) {
        for (uint32_t i = was.body; i < was.endBody; ++i)
          bodies[i].isDue = true;
        continue;
      }
      if (node.scale() != was.scale)
        return true;
      if (was.kind == Watched::Kind::Below) {
        if (node.position() != was.place || node.rotation() != was.turn)
          return true;
        continue;
      }
      Body &body = bodies[was.body];
      if (node.id() != body.id)
        return true;
      // As the physics put it itself, most of the time.
      if (!body.said || node.position() != body.place ||
          node.rotation() != body.turn)
        body.isDue = true;
      for (uint32_t i = was.body + 1; i < body.endBelow; ++i)
        bodies[i].isDue = true;
    }
    return false;
  }

  // The world as the scene is now.
  void follow() {
    const uint64_t treeNow = scene.treeRevision();
    const uint64_t stateNow = scene.stateRevision();
    const uint64_t until = PhObjectChanges::now();
    Gathered g = gatherAll();
    watched = std::move(g.watched);
    watchedAt.keep(0, watched.size());
    for (const Watched &each : watched)
      watchedAt.add(each.object->serial());
    tree = treeNow;
    state = stateNow;
    changesUntil = until;
    // Rebuilt from where everything is now when something in it was edited.
    if (!isBuilt || g.signature != signature) {
      build(g);
      return;
    }
    settings = PhRef<PhPhysicsWorldComponent2d>(g.settings);
    for (size_t i = 0; i < bodies.size(); ++i) {
      Body &body = bodies[i];
      body.node = g.bodies[i].node;
      if (body.component.get() != g.bodies[i].component.get()) {
        body.component = g.bodies[i].component;
        if (body.component)
          body.component->setLive(world != nullptr);
      }
      body.endBelow = g.bodies[i].endBelow;
      body.isBelow = g.bodies[i].isBelow;
      body.isDue = true;
      body.said.reset();
    }
  }

  // --- Describe -------------------------------------------------------------

  void say(PhDiagnostic status) {
    if (auto *s = settings.get())
      s->setStatus(std::move(status));
  }

  void build(Gathered &g) {
    isBuilt = true;
    signature = g.signature;
    settings = PhRef<PhPhysicsWorldComponent2d>(g.settings);
    // Bodies gone from the world are told so; the rest keep what they were
    // pushed this frame -- an impulse with an edit is still an impulse.
    std::unordered_map<std::string, uint32_t> places;
    for (const Body &body : g.bodies)
      places.emplace(body.id, static_cast<uint32_t>(places.size()));
    for (Body &body : bodies)
      if (body.component && !places.contains(body.id))
        body.component->setLive(false);
    bodies = std::move(g.bodies);
    bodyAt = std::move(places);
    snapshot = std::move(g.snapshot);
    for (size_t i = 0; i < bodies.size(); ++i)
      bodies[i].reach = reachOf(snapshot.bodies[i]);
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
    for (Body &body : bodies)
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
    if (std::ranges::none_of(bodies, [](const Body &body) {
          return body.component && body.component->forceMask();
        }))
      return;
    std::map<uint32_t, PhForceSampler> samplers;
    std::vector<PhPhysics2dBodyState> states;
    world->writeBack(states);
    for (const PhPhysics2dBodyState &state : states) {
      const Body *body = find(state.id);
      if (!body || !body->component || body->motion != PhBody2dMotion::Dynamic)
        continue;
      const uint32_t mask = body->component->forceMask();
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
           .half = body->reach,
           .velocity = {v.x(), v.y(), 0.0f}});
      if (pull.ends)
        reached.push_back(body->node);
      world->pull(state.id,
                  {.push = pull.push,
                   .grip = pull.grip,
                   .blow = pull.blow,
                   .turn = pull.turn},
                  h);
    }
  }

  // --- Apply ----------------------------------------------------------------

  Body *find(const std::string &id) {
    const auto it = bodyAt.find(id);
    return it == bodyAt.end() ? nullptr : &bodies[it->second];
  }

  // What was done to the bodies since the frame before.
  void tellBodies(float frameTime) {
    for (Body &body : bodies) {
      // What only stands there takes no time.
      const bool isLed = body.motion == PhBody2dMotion::Kinematic;
      if (!body.component && !body.isDue)
        continue;
      PhNode2d *node = body.node.get();
      if (!node)
        continue;
      if (isLed || std::exchange(body.isDue, false)) {
        const PhVector2f at = PhPhysicsComponent2d::worldPositionOf(*node);
        const float angle = PhPhysicsComponent2d::worldAngleOf(*node);
        if (isLed) {
          world->moveKinematic(body.id, at, angle, frameTime);
          continue;
        }
        if (std::hypot(at.x() - body.written.x(), at.y() - body.written.y()) >
                kMovedBy ||
            std::fabs(wrapAngle(angle - body.writtenAngle)) > kMovedBy) {
          PhPhysics2dPush teleport;
          teleport.body = body.id;
          teleport.kind = PhPhysics2dPush::Kind::Teleport;
          teleport.value = at;
          teleport.scalar = angle;
          world->push(teleport);
          body.written = at;
          body.writtenAngle = angle;
          body.said.reset();
        }
      }
      if (body.component)
        for (auto push : body.component->takePushes()) {
          push.body = body.id;
          world->push(push);
        }
    }
  }

  void stepOnce(float h, bool first, float frameTime) {
    if (first)
      tellBodies(frameTime);
    pullBodies(h);
    world->step(h);
  }

  static bool isSame(const PhPhysics2dBodyState &one,
                     const PhPhysics2dBodyState &other) {
    return one.position == other.position && one.angle == other.angle &&
           one.linearVelocity == other.linearVelocity &&
           one.angularVelocity == other.angularVelocity &&
           one.awake == other.awake;
  }

  void writeBack() {
    std::vector<PhPhysics2dBodyState> states;
    world->writeBack(states);
    size_t next = 0; // they come in the order of the bodies
    const PhNode2d *above = nullptr;
    PhMatrix4f aboveWorld, toAbove;
    float aboveAngle = 0.0f;
    for (const auto &state : states) {
      while (next < bodies.size() && bodies[next].id != state.id)
        ++next;
      Body *found = next < bodies.size() ? &bodies[next] : find(state.id);
      if (!found || found->motion != PhBody2dMotion::Dynamic)
        continue;
      Body &body = *found;
      PhNode2d *node = body.node.get();
      if (!node)
        continue;
      // One that lies still, and not on what may have moved.
      if (body.said && isSame(*body.said, state) &&
          node->position() == body.place && node->rotation() == body.turn &&
          !body.isBelow)
        continue;
      // Many are side by side.
      if (const PhNode2d *parent = node->parent(); parent != above) {
        above = parent;
        aboveWorld = parent ? parent->worldMatrix() : PhMatrix4f::Identity();
        toAbove = aboveWorld.inverse();
        aboveAngle =
            parent ? std::atan2(aboveWorld(1, 0), aboveWorld(0, 0)) : 0.0f;
      }
      node->setPosition(apply(toAbove, state.position));
      node->setRotation((state.angle - aboveAngle) / kRadians);
      // Where it ended up after the round trip through the node.
      const PhMatrix4f world = aboveWorld * node->localMatrix();
      body.written = {world(0, 3), world(1, 3)};
      body.writtenAngle = std::atan2(world(1, 0), world(0, 0));
      body.place = node->position();
      body.turn = node->rotation();
      body.said = state;
      if (body.component)
        body.component->receiveState(state);
    }
  }
  PhNode2d *nodeOf(const std::string &id) {
    const Body *body = find(id);
    return body ? body->node.get() : nullptr;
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
        if (const Body *body = find(to); body && body->component)
          body->component->addContacts(begin ? 1 : -1);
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
  _impl->follow();
}

void PhPhysics2dBridge::stop() {
  if (!_impl->running && !_impl->world)
    return;
  for (const Impl::Body &body : _impl->bodies)
    if (body.component)
      body.component->setLive(false);
  _impl->say(PhDiagnostic::info("Not playing."));
  _impl->world.reset();
  _impl->bodies.clear();
  _impl->bodyAt.clear();
  _impl->watched.clear();
  _impl->isBuilt = false;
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
  if (_impl->isOther())
    _impl->follow();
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
