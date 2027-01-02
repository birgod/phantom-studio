#include <PhEngine.hpp>
#include <physics/PhPhysics2d.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhColliderComponent2d.hpp>
#include <scene/2d/components/PhJointComponent2d.hpp>
#include <scene/2d/components/PhParticleForceComponent2d.hpp>
#include <scene/2d/components/PhPhysicsComponent2d.hpp>
#include <scene/2d/components/PhRigidBodyComponent2d.hpp>
#include "PhBox2dWorld.hpp"
#include "PhTestProviders.hpp"

#include <cmath>
#include <cstddef>
#include <memory>
#include <new>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// Box2D under the engine's 2D physics: first the world on its own, against
// what the physics should do (a fall, a pendulum's period), then whole scenes
// through their components, as the editor plays them.
namespace {

constexpr float kStep = 1.0f / 60.0f;
constexpr float kPi = std::numbers::pi_v<float>;

PhPhysics2dShape box(float w, float h, PhVector2f at = {0.0f, 0.0f}) {
  PhPhysics2dShape s;
  s.id = "box";
  s.type = PhShape2dType::Box;
  s.points = {{at.x() - w / 2, at.y() - h / 2},
              {at.x() + w / 2, at.y() - h / 2},
              {at.x() + w / 2, at.y() + h / 2},
              {at.x() - w / 2, at.y() + h / 2}};
  return s;
}

PhPhysics2dShape circle(float radius) {
  PhPhysics2dShape s;
  s.id = "ball";
  s.type = PhShape2dType::Circle;
  s.radius = radius;
  return s;
}

PhPhysics2dBody body(const std::string &id, PhBody2dMotion motion,
                     PhVector2f at, PhPhysics2dShape shape) {
  PhPhysics2dBody b;
  b.id = id;
  b.motion = motion;
  b.position = at;
  b.shapes.push_back(std::move(shape));
  return b;
}

// A static floor whose top is y = 0.
PhPhysics2dBody ground() {
  auto g = body("ground", PhBody2dMotion::Static, {0.0f, -0.5f}, box(40, 1));
  g.shapes[0].id = "floor";
  return g;
}

const PhPhysics2dBodyState *stateOf(const std::vector<PhPhysics2dBodyState> &s,
                                    const std::string &id) {
  for (const auto &state : s)
    if (state.id == id)
      return &state;
  return nullptr;
}

struct World {
  PhBox2dProvider provider;
  std::unique_ptr<PhPhysics2dWorld> world;
  std::vector<PhPhysics2dContact> contacts;

  explicit World(const PhPhysics2dSnapshot &snapshot,
                 PhPhysics2dWorldDesc desc = {}) {
    world = provider.createWorld(desc);
    world->rebuild(snapshot);
  }
  void run(float seconds) {
    for (int i = 0; i < static_cast<int>(std::lround(seconds / kStep)); ++i) {
      world->step(kStep);
      for (auto &c : world->drainContacts())
        contacts.push_back(std::move(c));
    }
  }
  PhPhysics2dBodyState state(const std::string &id) {
    std::vector<PhPhysics2dBodyState> states;
    world->writeBack(states);
    const auto *s = stateOf(states, id);
    return s ? *s : PhPhysics2dBodyState{};
  }
};

} // namespace

// A second of free fall: Box2D's integrator (velocity first, then position)
// covers g h^2 n(n+1)/2 over its n sub-steps h, a touch more than g t^2 / 2.
TEST(PhBox2dWorld, AFallIsWhatGravityMakesIt) {
  PhPhysics2dSnapshot snapshot;
  snapshot.bodies.push_back(
      body("ball", PhBody2dMotion::Dynamic, {0.0f, 10.0f}, circle(0.25f)));
  World w(snapshot);
  w.run(1.0f);
  const float n = 60.0f * 4, h = kStep / 4; // the default four sub-steps
  const float expected = 10.0f - 9.81f * h * h * n * (n + 1) / 2;
  EXPECT_NEAR(w.state("ball").position.y(), expected, 0.01f);
  EXPECT_NEAR(w.state("ball").linearVelocity.y(), -9.81f, 0.01f);
  EXPECT_NEAR(w.state("ball").position.x(), 0.0f, 1e-5f);
}

// A box dropped on the floor comes to rest on it, once touching.
TEST(PhBox2dWorld, ABoxRestsOnTheFloorAndSaysItTouched) {
  PhPhysics2dSnapshot snapshot;
  snapshot.bodies.push_back(ground());
  snapshot.bodies.push_back(
      body("crate", PhBody2dMotion::Dynamic, {0.0f, 2.0f}, box(1, 1)));
  World w(snapshot);
  w.run(3.0f);
  EXPECT_NEAR(w.state("crate").position.y(), 0.5f, 0.02f);
  EXPECT_NEAR(w.state("crate").angle, 0.0f, 1e-3f);
  int begins = 0;
  for (const auto &c : w.contacts)
    if (c.phase == PhContact2dPhase::Begin && !c.sensor) {
      ++begins;
      const bool crateFirst = c.bodyA == "crate";
      EXPECT_EQ(crateFirst ? c.bodyB : c.bodyA, "ground");
      EXPECT_EQ(crateFirst ? c.shapeB : c.shapeA, "floor");
      EXPECT_NEAR(c.point.y(), 0.0f, 0.05f);
      EXPECT_NEAR(std::fabs(c.normal.y()), 1.0f, 1e-3f);
      EXPECT_GT(c.speed, 5.0f); // fell 1.5 units: about 5.4 per second
    }
  EXPECT_EQ(begins, 1);
}

// A bob on a massless rod swings with the period a pendulum has: 2 pi
// sqrt(L / g) for a small swing.
TEST(PhBox2dWorld, APendulumKeepsItsPeriod) {
  const float length = 2.0f;
  PhPhysics2dSnapshot snapshot;
  auto bob =
      body("bob", PhBody2dMotion::Dynamic,
           {length * std::sin(0.1f), -length * std::cos(0.1f)}, circle(0.05f));
  snapshot.bodies.push_back(bob);
  PhPhysics2dJoint pin;
  pin.id = "pin";
  pin.type = PhJoint2dType::Revolute;
  pin.bodyA = "bob";
  // The pivot, in the bob's frame, and in the world's.
  pin.frameA.position = {-bob.position.x(), -bob.position.y()};
  pin.frameB.position = {0.0f, 0.0f};
  snapshot.joints.push_back(pin);
  World w(snapshot);

  // Crossings of the bottom, from one side to the other.
  std::vector<float> crossings;
  float last = w.state("bob").position.x();
  for (int i = 0; i < 60 * 8; ++i) {
    w.world->step(kStep);
    const float x = w.state("bob").position.x();
    if ((last > 0.0f) != (x > 0.0f))
      crossings.push_back((i + last / (last - x)) * kStep);
    last = x;
  }
  ASSERT_GE(crossings.size(), 4u);
  const float period =
      2.0f * (crossings.back() - crossings.front()) / (crossings.size() - 1);
  const float expected = 2.0f * kPi * std::sqrt(length / 9.81f);
  EXPECT_NEAR(period, expected, 0.01f * expected);
}

// Along a slide down, as far as its limit.
TEST(PhBox2dWorld, APrismaticJointStopsAtItsLimit) {
  PhPhysics2dSnapshot snapshot;
  snapshot.bodies.push_back(
      body("slider", PhBody2dMotion::Dynamic, {0.0f, 0.0f}, box(0.5f, 0.5f)));
  PhPhysics2dJoint rail;
  rail.id = "rail";
  rail.type = PhJoint2dType::Prismatic;
  rail.bodyA = "slider";
  // The axis up; down is negative along it.
  rail.frameA.angle = kPi / 2;
  rail.frameB.angle = kPi / 2;
  rail.enableLimit = true;
  rail.lower = -1.0f;
  rail.upper = 1.0f;
  snapshot.joints.push_back(rail);
  World w(snapshot);
  w.run(2.0f);
  EXPECT_NEAR(w.state("slider").position.y(), -1.0f, 0.01f);
  EXPECT_NEAR(w.state("slider").position.x(), 0.0f, 1e-3f);
}

// The nearest collider along a ray, by name, with its normal.
TEST(PhBox2dWorld, ARayFindsTheNearestCollider) {
  PhPhysics2dSnapshot snapshot;
  snapshot.bodies.push_back(ground());
  auto crate = body("crate", PhBody2dMotion::Static, {2.0f, 0.5f}, box(1, 1));
  crate.shapes[0].layer = 2;
  snapshot.bodies.push_back(crate);
  World w(snapshot);

  auto hit = w.world->raycast({2.0f, 5.0f}, {0.0f, -10.0f}, 0xffffffffu);
  ASSERT_TRUE(hit.hit);
  EXPECT_EQ(hit.body, "crate");
  EXPECT_NEAR(hit.point.y(), 1.0f, 1e-3f);
  EXPECT_NEAR(hit.normal.y(), 1.0f, 1e-3f);
  EXPECT_NEAR(hit.fraction, 0.4f, 1e-3f);

  // Past the crate's layer, down to the floor.
  hit = w.world->raycast({2.0f, 5.0f}, {0.0f, -10.0f}, 1u);
  ASSERT_TRUE(hit.hit);
  EXPECT_EQ(hit.body, "ground");
  EXPECT_EQ(hit.shape, "floor");
  EXPECT_NEAR(hit.point.y(), 0.0f, 1e-3f);
  EXPECT_FALSE(w.world->raycast({0, 5}, {0, 1}, 0xffffffffu).hit);
}

// A ball falling through a sensor: in, then out, and it is not slowed.
TEST(PhBox2dWorld, ASensorFeelsWhatPassesThrough) {
  PhPhysics2dSnapshot snapshot;
  auto gate = body("gate", PhBody2dMotion::Static, {0.0f, 5.0f}, box(4, 1));
  gate.shapes[0].sensor = true;
  snapshot.bodies.push_back(gate);
  snapshot.bodies.push_back(
      body("ball", PhBody2dMotion::Dynamic, {0.0f, 8.0f}, circle(0.2f)));
  World w(snapshot);
  w.run(1.5f);
  std::vector<PhContact2dPhase> seen;
  for (const auto &c : w.contacts) {
    EXPECT_TRUE(c.sensor);
    EXPECT_EQ(c.bodyA, "gate");
    EXPECT_EQ(c.bodyB, "ball");
    seen.push_back(c.phase);
  }
  EXPECT_EQ(seen,
            (std::vector{PhContact2dPhase::Begin, PhContact2dPhase::End}));
  EXPECT_NEAR(w.state("ball").linearVelocity.y(), -9.81f * 1.5f, 0.05f);
}

// A kinematic paddle sent somewhere gets there in the step, and what it meets
// is pushed.
TEST(PhBox2dWorld, AKinematicBodyGoesWhereItIsSentAndPushes) {
  PhPhysics2dSnapshot snapshot;
  snapshot.bodies.push_back(ground());
  snapshot.bodies.push_back(
      body("paddle", PhBody2dMotion::Kinematic, {-3.0f, 0.5f}, box(0.5f, 1)));
  snapshot.bodies.push_back(
      body("crate", PhBody2dMotion::Dynamic, {0.0f, 0.5f}, box(1, 1)));
  World w(snapshot);
  w.run(0.5f);
  for (int i = 1; i <= 120; ++i) {
    w.world->moveKinematic("paddle", {-3.0f + i * 0.05f, 0.5f}, 0.0f, kStep);
    w.world->step(kStep);
  }
  EXPECT_NEAR(w.state("paddle").position.x(), 3.0f, 1e-3f);
  // In front of the paddle, half its width and half the crate's on.
  EXPECT_GT(w.state("crate").position.x(), 3.0f + 0.25f + 0.5f - 0.05f);
}

// Above zero, the mass is the mass whatever the density: an impulse moves it
// by impulse / mass.
TEST(PhBox2dWorld, WhatPullsABodyMovesAHeavyOneAsFast) {
  auto light = body("light", PhBody2dMotion::Dynamic, {0, 0}, box(1, 1));
  // Its mass beside its middle.
  auto heavy =
      body("heavy", PhBody2dMotion::Dynamic, {9, 0}, box(1, 1, {1, 0}));
  heavy.mass = 40.0f;
  auto still = body("still", PhBody2dMotion::Static, {18, 0}, box(1, 1));
  auto fixed = body("fixed", PhBody2dMotion::Dynamic, {27, 0}, box(1, 1));
  fixed.fixedRotation = true;
  World w({{light, heavy, still, fixed}, {}}, {.gravity = {0.0f, 0.0f}});
  const auto pull = [&](const PhPhysicsPull &by, float seconds) {
    for (int i = 0; i < static_cast<int>(std::lround(seconds / kStep)); ++i) {
      for (const char *name : {"light", "heavy", "still", "fixed", "none"})
        w.world->pull(name, by, kStep);
      w.world->step(kStep);
    }
  };
  pull({.push = {1.0f, -2.0f, 5.0f}, .turn = {4.0f, 4.0f, 3.0f}}, 1.0f);
  for (const char *name : {"light", "heavy", "fixed"}) {
    SCOPED_TRACE(name);
    const auto s = w.state(name);
    EXPECT_NEAR(s.linearVelocity.x(), 1.0f, 0.01f);
    EXPECT_NEAR(s.linearVelocity.y(), -2.0f, 0.01f);
    EXPECT_NEAR(s.angularVelocity, name == std::string("fixed") ? 0.0f : 3.0f,
                0.01f);
  }
  // A wind, however firm, has them as fast as it is.
  pull({.grip = 1e4f, .blow = {2e4f, 1e4f, 0.0f}}, 0.2f);
  for (const char *name : {"light", "heavy", "fixed"}) {
    SCOPED_TRACE(name);
    const auto s = w.state(name);
    EXPECT_NEAR(s.linearVelocity.x(), 2.0f, 0.01f);
    EXPECT_NEAR(s.linearVelocity.y(), 1.0f, 0.01f);
    EXPECT_NEAR(s.angularVelocity, 0.0f, 0.01f);
  }
  const auto s = w.state("heavy");
  EXPECT_NEAR(s.centerOfMass.x(), s.position.x() + std::cos(s.angle), 1e-3f);
  EXPECT_NEAR(s.centerOfMass.y(), s.position.y() + std::sin(s.angle), 1e-3f);
}

TEST(PhBox2dWorld, AMassIsTheMassAskedFor) {
  PhPhysics2dSnapshot snapshot;
  auto puck = body("puck", PhBody2dMotion::Dynamic, {0, 0}, circle(0.5f));
  puck.gravityScale = 0.0f;
  puck.mass = 4.0f;
  snapshot.bodies.push_back(puck);
  World w(snapshot);
  PhPhysics2dPush push;
  push.body = "puck";
  push.kind = PhPhysics2dPush::Kind::Impulse;
  push.value = {8.0f, 0.0f};
  w.world->push(push);
  w.world->step(kStep);
  EXPECT_NEAR(w.state("puck").linearVelocity.x(), 2.0f, 1e-4f);
}

// --- Scenes -----------------------------------------------------------------

namespace {

class Box2DScene : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() {
    _ready = PhEngine::instance().initialize();
    if (_ready)
      PhTestProviders::server().add(std::make_shared<PhBox2dProvider>());
  }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_ready)
      GTEST_SKIP() << "engine init failed";
  }

  PhScene2d scene;

  void run(float seconds) {
    for (int i = 0; i < static_cast<int>(std::lround(seconds / kStep)); ++i)
      scene.update(kStep);
  }

  PhNode2d *floorNode() {
    auto *floor = scene.createNode("Floor");
    floor->setPosition({0.0f, -0.5f});
    auto collider = std::make_shared<PhColliderComponent2d>();
    collider->setSize({40.0f, 1.0f});
    floor->addComponent(std::move(collider));
    return floor;
  }

  PhNode2d *crateNode(const char *name, PhVector2f at) {
    auto *crate = scene.createNode(name);
    crate->setPosition(at);
    crate->addComponent(std::make_shared<PhRigidBodyComponent2d>());
    crate->addComponent(std::make_shared<PhColliderComponent2d>());
    return crate;
  }
};

bool Box2DScene::_ready = false;

// Counts what the physics told it.
class Listener : public PhComponent2d {
public:
  int begins = 0, ends = 0, enters = 0, exits = 0;
  std::string lastOther;
  void onContactBegin(PhNode2d *other) override {
    ++begins;
    lastOther = other ? other->name() : "";
  }
  void onContactEnd(PhNode2d *) override { ++ends; }
  void onSensorEnter(PhNode2d *other) override {
    ++enters;
    lastOther = other ? other->name() : "";
  }
  void onSensorExit(PhNode2d *) override { ++exits; }
};

} // namespace

// A crate with a collider but no body above it is the world's: playing drops
// the crate onto it, writes where it went to its node, and stopping leaves the
// scene to put it back.
TEST_F(Box2DScene, ABodyFallsOntoACollidersWorld) {
  floorNode();
  auto *crate = crateNode("Crate", {0.0f, 3.0f});
  crate->setRotation(10.0f);
  scene.load();
  scene.start();
  EXPECT_TRUE(scene.isPhysicsRunning());
  run(3.0f);
  // On a corner first, then flat on its face.
  EXPECT_NEAR(crate->position().y(), 0.5f, 0.02f);
  EXPECT_NEAR(std::remainder(crate->rotation(), 90.0f), 0.0f, 0.5f);
  auto *body = crate->getComponent<PhRigidBodyComponent2d>();
  EXPECT_EQ(body->contactCount(), 1);
  EXPECT_NEAR(body->linearVelocity().y(), 0.0f, 0.05f);
  scene.stop();
  EXPECT_FALSE(scene.isPhysicsRunning());
  EXPECT_EQ(body->contactCount(), 0);
}

// A child node's collider is part of its parent's body, where the child sits
// and as large as it is scaled; the body's node its own scale scales too.
TEST_F(Box2DScene, AChildsColliderIsPartOfItsBodyWhereItSits) {
  auto *platform = scene.createNode("Platform");
  platform->setPosition({1.0f, 0.0f});
  platform->setScale({2.0f, 2.0f});
  auto rigid = std::make_shared<PhRigidBodyComponent2d>();
  rigid->setMotion(PhBody2dMotion::Static);
  platform->addComponent(std::move(rigid));
  auto *step = platform->createChild("Step");
  step->setPosition({1.0f, 0.5f});
  step->setScale({1.0f, 0.5f});
  step->addComponent(std::make_shared<PhColliderComponent2d>());
  scene.load();
  scene.start();
  // The step's box: 2 x 1 (its 1 x 0.5 doubled), centred at 1 + 2, 1.
  auto hit = scene.raycast({3.0f, 5.0f}, {0.0f, -1.0f}, 10.0f);
  ASSERT_TRUE(hit.hit);
  EXPECT_EQ(hit.body, platform->id());
  EXPECT_NEAR(hit.point.y(), 1.5f, 1e-3f);
  EXPECT_TRUE(scene.raycast({3.9f, 5.0f}, {0.0f, -1.0f}, 10.0f).hit);
  EXPECT_FALSE(scene.raycast({4.1f, 5.0f}, {0.0f, -1.0f}, 10.0f).hit);
  scene.stop();
  EXPECT_FALSE(scene.raycast({3.0f, 5.0f}, {0.0f, -1.0f}, 10.0f).hit);
}

// The components of both nodes hear it touch and part, and of a sensor's and
// what passed through it.
TEST_F(Box2DScene, ComponentsHearWhatTouchedThem) {
  floorNode();
  auto *crate = crateNode("Crate", {0.0f, 6.0f});
  auto listener = std::make_shared<Listener>();
  auto *heard = listener.get();
  crate->addComponent(std::move(listener));
  auto *gate = scene.createNode("Gate");
  gate->setPosition({0.0f, 3.0f});
  auto sensor = std::make_shared<PhColliderComponent2d>();
  sensor->setSize({4.0f, 0.5f});
  sensor->setSensor(true);
  gate->addComponent(std::move(sensor));
  auto gateListener = std::make_shared<Listener>();
  auto *gateHeard = gateListener.get();
  gate->addComponent(std::move(gateListener));

  scene.load();
  scene.start();
  run(2.5f);
  EXPECT_EQ(heard->enters, 1);
  EXPECT_EQ(heard->exits, 1);
  EXPECT_EQ(gateHeard->enters, 1);
  EXPECT_EQ(heard->begins, 1);
  EXPECT_EQ(heard->lastOther, "Floor");
  EXPECT_EQ(gateHeard->lastOther, "Crate");

  // Lifted off the floor by hand: a teleport, then an end.
  crate->setPosition({0.0f, 1.5f});
  run(0.05f);
  EXPECT_EQ(heard->ends, 1);
  scene.stop();
}

// Edits while playing are the world's at once: a larger collider is larger,
// a velocity is the velocity.
TEST_F(Box2DScene, EditsWhilePlayingAreTheWorlds) {
  floorNode();
  auto *crate = crateNode("Crate", {0.0f, 0.5f});
  scene.load();
  scene.start();
  run(0.5f);
  EXPECT_NEAR(scene.raycast({0, 5}, {0, -1}, 10.0f).point.y(), 1.0f, 0.01f);

  EXPECT_NE(scene.raycast({1.2f, 5}, {0, -1}, 10.0f).body, crate->id());
  crate->getComponent<PhColliderComponent2d>()->setSize({3.0f, 1.0f});
  run(0.5f);
  // Rebuilt from where it was, now three wide.
  EXPECT_NEAR(crate->position().y(), 0.5f, 0.01f);
  const auto wide = scene.raycast({1.2f, 5}, {0, -1}, 10.0f);
  EXPECT_EQ(wide.body, crate->id());
  EXPECT_NEAR(wide.point.y(), 1.0f, 0.01f);

  // An edit (gravity) and a velocity in one frame: both are kept.
  auto *body = crate->getComponent<PhRigidBodyComponent2d>();
  const float x = crate->position().x();
  body->setGravityScale(0.0f);
  body->setLinearVelocity({2.0f, 0.0f});
  // Three square units of density 1: an impulse of 3 is a unit of speed up.
  body->applyImpulse({0.0f, 3.0f});
  run(1.0f);
  EXPECT_NEAR(crate->position().x() - x, 2.0f, 0.1f);
  EXPECT_NEAR(crate->position().y(), 1.5f, 0.05f);
  scene.stop();
}

// What lies still is not looked at in every step: moved with the node it is
// under, or by its own, it is where it was put.
TEST_F(Box2DScene, WhatLiesStillCanBeMoved) {
  floorNode();
  auto *group = scene.createNode("Group");
  auto *crate = crateNode("Crate", {0.0f, 0.5f});
  crate->moveTo(*group);
  auto *wall = scene.createNode("Wall");
  wall->setPosition({-10.0f, 2.0f});
  wall->addComponent(std::make_shared<PhColliderComponent2d>());
  scene.load();
  scene.start();
  run(2.0f);
  auto *body = crate->getComponent<PhRigidBodyComponent2d>();
  ASSERT_FALSE(body->isAwake());

  group->setPosition({5.0f, 3.0f});
  run(0.1f);
  EXPECT_TRUE(body->isAwake());
  EXPECT_NEAR(crate->worldPosition().x(), 5.0f, 0.01f);
  EXPECT_GT(crate->worldPosition().y(), 3.0f);
  run(3.0f);
  EXPECT_NEAR(crate->worldPosition().y(), 0.5f, 0.02f);
  ASSERT_FALSE(body->isAwake());
  crate->setPosition({0.0f, 0.0f});
  run(0.1f);
  EXPECT_GT(crate->worldPosition().y(), 2.5f);

  wall->setPosition({-10.0f, 6.0f});
  run(0.1f);
  const auto hit = scene.raycast({-10.0f, 10.0f}, {0.0f, -1.0f}, 9.0f);
  ASSERT_TRUE(hit.hit);
  EXPECT_NEAR(hit.point.y(), 6.5f, 1e-3f);

  // Another body on the same node is pushed as the one before was.
  crate->removeComponent(body);
  crate->addComponent(std::make_shared<PhRigidBodyComponent2d>());
  run(0.1f);
  const float x = crate->worldPosition().x();
  crate->getComponent<PhRigidBodyComponent2d>()->applyImpulse({5.0f, 0.0f});
  run(0.2f);
  EXPECT_GT(crate->worldPosition().x(), x + 0.5f);
  scene.stop();
}

// A new component may lie in memory where the one before lay, and is another
// all the same. Here it does for certain, whatever the allocator.
TEST_F(Box2DScene, ABodyWhereAnotherLayInMemoryIsPushed) {
  alignas(PhRigidBodyComponent2d) static std::byte
      place[sizeof(PhRigidBodyComponent2d)];
  const auto make = [] {
    return std::shared_ptr<PhRigidBodyComponent2d>(
        ::new (place) PhRigidBodyComponent2d,
        [](PhRigidBodyComponent2d *body) { std::destroy_at(body); });
  };
  auto *crate = scene.createNode("Crate");
  crate->addComponent(std::make_shared<PhColliderComponent2d>());
  crate->addComponent(make());
  scene.load();
  scene.start();
  run(0.1f);
  auto *before = crate->getComponent<PhRigidBodyComponent2d>();
  crate->removeComponent(before);
  crate->addComponent(make());
  auto *body = crate->getComponent<PhRigidBodyComponent2d>();
  ASSERT_EQ(body, before);
  run(0.1f);
  const float x = crate->worldPosition().x();
  body->applyImpulse({5.0f, 0.0f});
  run(0.2f);
  EXPECT_GT(crate->worldPosition().x(), x + 0.5f);
  scene.stop();
  crate->removeComponent(body);
}

// A body below another is not taken along: where it is, the physics says.
TEST_F(Box2DScene, ABodyBelowAnotherStaysWhereItLies) {
  floorNode();
  auto *carrier = crateNode("Carrier", {0.0f, 5.0f});
  auto *rigid = carrier->getComponent<PhRigidBodyComponent2d>();
  rigid->setGravityScale(0.0f);
  auto *crate = crateNode("Crate", {0.0f, 0.5f});
  crate->moveTo(*carrier);
  crate->setPosition({0.0f, -4.5f});
  scene.load();
  scene.start();
  run(2.0f);
  ASSERT_FALSE(crate->getComponent<PhRigidBodyComponent2d>()->isAwake());
  rigid->setLinearVelocity({1.0f, 0.0f});
  run(1.0f);
  EXPECT_NEAR(carrier->worldPosition().x(), 1.0f, 0.05f);
  EXPECT_NEAR(crate->worldPosition().x(), 0.0f, 0.01f);
  EXPECT_NEAR(crate->worldPosition().y(), 0.5f, 0.01f);
  scene.stop();
}

// What only shows a body may move on it without the world being made anew,
// where all that touches would begin to once more.
TEST_F(Box2DScene, WhatIsNoPartOfABodyLeavesTheWorldAlone) {
  floorNode();
  auto *crate = crateNode("Crate", {0.0f, 0.5f});
  auto listener = std::make_shared<Listener>();
  auto *heard = listener.get();
  crate->addComponent(std::move(listener));
  auto *wheel = crate->createChild("Wheel");
  scene.load();
  scene.start();
  run(0.5f);
  ASSERT_EQ(heard->begins, 1);
  for (int i = 0; i < 20; ++i) {
    wheel->setRotation(static_cast<float>(i) * 7.0f);
    run(kStep);
  }
  EXPECT_EQ(heard->begins, 1);
  // Until it has a shape.
  wheel->addComponent(std::make_shared<PhColliderComponent2d>());
  wheel->setPosition({3.0f, 0.0f});
  run(kStep);
  EXPECT_EQ(scene.raycast({3.0f, 5.0f}, {0.0f, -1.0f}, 10.0f).body,
            crate->id());
  wheel->setPosition({-3.0f, 0.0f});
  run(kStep);
  EXPECT_EQ(scene.raycast({-3.0f, 5.0f}, {0.0f, -1.0f}, 10.0f).body,
            crate->id());
  scene.stop();
}

// A pendulum made of components: a bob whose joint holds it to the world,
// swinging with a pendulum's period.
TEST_F(Box2DScene, AJointOfComponentsSwingsAsAPendulum) {
  const float length = 2.0f;
  auto *bob = scene.createNode("Bob");
  bob->setPosition({length * std::sin(0.1f), -length * std::cos(0.1f)});
  bob->addComponent(std::make_shared<PhRigidBodyComponent2d>());
  auto ball = std::make_shared<PhColliderComponent2d>();
  ball->setShape(PhShape2dType::Circle);
  ball->setRadius(0.05f);
  bob->addComponent(std::move(ball));
  auto pin = std::make_shared<PhJointComponent2d>();
  // The pivot at the world's origin, in the bob's frame.
  pin->setAnchor({-bob->position().x(), -bob->position().y()});
  bob->addComponent(std::move(pin));
  scene.load();
  scene.start();

  std::vector<float> crossings;
  float last = bob->position().x();
  for (int i = 0; i < 60 * 8; ++i) {
    scene.update(kStep);
    const float x = bob->position().x();
    if ((last > 0.0f) != (x > 0.0f))
      crossings.push_back((i + last / (last - x)) * kStep);
    last = x;
    // Always at the rod's length from the pivot.
    ASSERT_NEAR(std::hypot(bob->position().x(), bob->position().y()), length,
                0.01f);
  }
  ASSERT_GE(crossings.size(), 4u);
  const float period =
      2.0f * (crossings.back() - crossings.front()) / (crossings.size() - 1);
  EXPECT_NEAR(period, 2.0f * kPi * std::sqrt(length / 9.81f), 0.03f);
  scene.stop();
}

// A cart on a rail with a pole on a hinge: the ML environment's classic, made
// of a prismatic and a revolute joint. Pushed one way, the pole falls the
// other.
TEST_F(Box2DScene, ACartPoleFallsAwayFromThePush) {
  auto *cart = scene.createNode("Cart");
  auto cartBody = std::make_shared<PhRigidBodyComponent2d>();
  cartBody->setGravityScale(0.0f);
  auto *cartRigid = cartBody.get();
  cart->addComponent(std::move(cartBody));
  auto cartBox = std::make_shared<PhColliderComponent2d>();
  cartBox->setSize({1.0f, 0.5f});
  cartBox->setLayer(2);
  cartBox->setMask(0);
  cart->addComponent(std::move(cartBox));
  auto rail = std::make_shared<PhJointComponent2d>();
  rail->setType(PhJoint2dType::Prismatic);
  cart->addComponent(std::move(rail));

  auto *pole = scene.createNode("Pole");
  pole->setPosition({0.0f, 1.0f});
  pole->setRotation(1.0f);
  pole->addComponent(std::make_shared<PhRigidBodyComponent2d>());
  auto stick = std::make_shared<PhColliderComponent2d>();
  stick->setSize({0.1f, 2.0f});
  stick->setMask(0);
  pole->addComponent(std::move(stick));
  auto hinge = std::make_shared<PhJointComponent2d>();
  hinge->setAnchor({0.0f, -1.0f});
  hinge->setConnected(PhRef<PhNode2d>(cart));
  pole->addComponent(std::move(hinge));

  scene.load();
  scene.start();
  // Upright on its own, it leans on: a push right leans it more, and faster.
  run(0.1f);
  cartRigid->applyImpulse({0.4f, 0.0f});
  run(0.4f);
  // The cart went right, along its rail only; the pole leant left.
  EXPECT_GT(cart->position().x(), 0.2f);
  EXPECT_NEAR(cart->position().y(), 0.0f, 1e-3f);
  EXPECT_GT(pole->rotation(), 5.0f);
  EXPECT_LT(pole->rotation(), 90.0f);
  // Still pinned to the cart where the hinge is.
  const PhMatrix4f m = pole->worldMatrix();
  const PhVector2f base(m(0, 1) * -1.0f + m(0, 3), m(1, 1) * -1.0f + m(1, 3));
  EXPECT_NEAR(base.x(), cart->position().x(), 0.02f);
  EXPECT_NEAR(base.y(), 0.0f, 0.02f);
  scene.stop();
}

// The scene's forces move the bodies that ask for them, and turn them.
TEST_F(Box2DScene, ForcesMoveTheBodiesOfTheirGroup) {
  using F = PhParticleForce;
  auto settings = std::make_shared<PhPhysicsWorldComponent2d>();
  settings->setGravity({0.0f, 0.0f});
  scene.rootNode()->addComponent(std::move(settings));
  auto force = std::make_shared<PhParticleForceComponent2d>();
  force->change(&F::kind, PhParticleForceKind::Wind, "kind");
  force->change(&F::area, PhFalloffArea::Everywhere, "area");
  force->change(&F::strength, 2.0f, "strength");
  force->change(&F::grip, 1.0f, "grip");
  auto *fan = scene.createNode("Fan");
  fan->setRotation(-90.0f); // its up is the world's right
  fan->addComponent(force);
  auto *blown = crateNode("Blown", {0.0f, 0.0f});
  blown->getComponent<PhRigidBodyComponent2d>()->setForceMask(1);
  auto *other = crateNode("Other", {0.0f, 5.0f});
  other->getComponent<PhRigidBodyComponent2d>()->setForceMask(2);
  auto *none = crateNode("None", {0.0f, -5.0f});
  scene.load();
  scene.start();
  run(1.0f);
  const float went = 2.0f * std::exp(-1.0f); // 2 (t - 1 + e^-t)
  EXPECT_NEAR(blown->position().x(), went, 0.03f);
  EXPECT_NEAR(blown->position().y(), 0.0f, 1e-3f);
  EXPECT_NEAR(blown->rotation(), 0.0f, 0.01f);
  EXPECT_EQ(other->position().x(), 0.0f);
  EXPECT_EQ(none->position().x(), 0.0f);
  scene.stop();

  // In the middle of a vortex it turns where it is, against the clock.
  force->change(&F::kind, PhParticleForceKind::Vortex, "kind");
  blown->setPosition({0.0f, 0.0f});
  // It keeps how fast it was.
  blown->getComponent<PhRigidBodyComponent2d>()->setLinearVelocity(
      {0.0f, 0.0f});
  scene.start();
  run(0.25f);
  EXPECT_NEAR(blown->position().x(), 0.0f, 1e-3f);
  // 2 m/s2 at 0.5 / sqrt(3) from its middle, over a quarter of a second.
  EXPECT_NEAR(blown->rotation(),
              0.5f * 2.0f / (0.5f / std::sqrt(3.0f)) * 0.0625f * 180.0f / kPi,
              1.0f);
  scene.stop();
}

TEST_F(Box2DScene, AKillEndsWhatFallsIntoIt) {
  using F = PhParticleForce;
  auto kill = std::make_shared<PhParticleForceComponent2d>();
  kill->change(&F::kind, PhParticleForceKind::Kill, "kind");
  kill->change(&F::area, PhFalloffArea::Box, "area");
  kill->setBoxSize({4.0f, 1.0f});
  scene.createNode("Kill")->addComponent(kill);
  floorNode()->setPosition({0.0f, -4.0f});
  auto *in = crateNode("In", {0.0f, 2.0f});
  auto *beside = crateNode("Beside", {3.0f, 2.0f});
  auto *other = crateNode("Other", {1.5f, 2.0f});
  for (auto *node : {in, beside})
    node->getComponent<PhRigidBodyComponent2d>()->setForceMask(1);
  scene.load();
  scene.start();
  run(0.4f);
  EXPECT_TRUE(in->isActive());
  run(1.6f);
  EXPECT_FALSE(in->isActive());
  EXPECT_LT(in->position().y(), 0.51f);
  EXPECT_GT(in->position().y(), 0.2f);
  EXPECT_TRUE(beside->isActive());
  EXPECT_TRUE(other->isActive());
  EXPECT_NEAR(other->position().y(), -3.0f, 0.05f);
  scene.stop();
}

// A world without a backend plays without physics and says why.
TEST_F(Box2DScene, WithoutABackendItSaysSo) {
  auto &providers = PhTestProviders::server();
  providers.remove(PhPhysics2dProvider::kKind, PhBox2dProvider::kName);
  auto settings = std::make_shared<PhPhysicsWorldComponent2d>();
  auto *world = settings.get();
  scene.rootNode()->addComponent(std::move(settings));
  auto *crate = crateNode("Crate", {0.0f, 3.0f});
  scene.load();
  scene.start();
  run(0.5f);
  EXPECT_FALSE(scene.isPhysicsRunning());
  EXPECT_FLOAT_EQ(crate->position().y(), 3.0f);
  EXPECT_NE(world->status().message.find("PhantomBox2D"), std::string::npos);
  scene.stop();
  providers.add(std::make_shared<PhBox2dProvider>());
}
