#include <PhEngine.hpp>
#include <render/PhParticleSystem.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What particles do when they run into something, read back from the GPU that
// works it out.
namespace {

using Particle = PhParticleSystem::Particle;
using Collider = PhParticleSystem::Collider;
using Shape = Collider::Shape;

constexpr double kFrame = 1.0 / 60.0;

class PhParticleCollisionRender : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};

bool PhParticleCollisionRender::_engineReady = false;

PhVector3f positionOf(const Particle &p) {
  return {p.position[0], p.position[1], p.position[2]};
}
PhVector3f velocityOf(const Particle &p) {
  return {p.velocity[0], p.velocity[1], p.velocity[2]};
}

// One point at the emitter that goes up at `speed`.
PhParticleSettings single(float speed) {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = 1;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Point;
  s.spread = 0.0f;
  s.speed = PhVector2f(speed, speed);
  s.size = PhVector2f(0.2f, 0.2f);
  s.collision = PhParticleCollision::Bounce;
  s.collisionSize = 1.0f;
  s.friction = 0.0f;
  s.bounce = 0.0f;
  return s;
}

PhMatrix4f
placedAt(const PhVector3f &position,
         const Eigen::Quaternionf &turn = Eigen::Quaternionf::Identity()) {
  PhMatrix4f m = PhMatrix4f::Identity();
  m.toEigen().topLeftCorner<3, 3>() = turn.toRotationMatrix();
  m.toEigen().topRightCorner<3, 1>() = position.toEigen();
  return m;
}

void use(PhParticleSystem &system, const PhParticleSettings &settings) {
  system.setSettings(std::make_shared<const PhParticleSettings>(settings));
}

void runTo(PhParticleSystem &system, double seconds,
           const PhParticleSystem::Emitter &emitter) {
  system.moveTo(seconds, emitter);
  do
    ASSERT_TRUE(system.prepare());
  while (system.isBehind());
}

// `move` places the emitter's colliders for a moment.
template <typename Move>
void play(PhParticleSystem &system, double from, double to, double frame,
          PhParticleSystem::Emitter &emitter, Move &&move) {
  for (int i = 1; from + i * frame < to; ++i) {
    move(from + i * frame);
    runTo(system, from + i * frame, emitter);
  }
  move(to);
  runTo(system, to, emitter);
}
void play(PhParticleSystem &system, double to, double frame,
          PhParticleSystem::Emitter &emitter) {
  play(system, 0.0, to, frame, emitter, [](double) {});
}

// How far out of a shape `p` is, in its own frame, worked out apart from the
// shader. For an ellipsoid only the sign is right.
float outside(const Collider &collider, const PhVector3f &world) {
  const Eigen::Vector3f p =
      (collider.matrix.toEigen().inverse() * world.toEigen().homogeneous())
          .head<3>();
  const Eigen::Vector3f size = collider.size.toEigen();
  switch (collider.shape) {
  case Shape::Plane:
    return p.y();
  case Shape::Box: {
    const Eigen::Vector3f q = p.cwiseAbs() - size;
    return q.cwiseMax(0.0f).norm() + std::min(q.maxCoeff(), 0.0f);
  }
  case Shape::Capsule: {
    const Eigen::Vector3f on(0.0f, std::clamp(p.y(), -size.y(), size.y()),
                             0.0f);
    return (p - on).norm() - size.x();
  }
  case Shape::Cylinder: {
    const Eigen::Vector2f q(std::hypot(p.x(), p.z()) - size.x(),
                            std::abs(p.y()) - size.y());
    return q.cwiseMax(0.0f).norm() + std::min(q.maxCoeff(), 0.0f);
  }
  case Shape::Ellipsoid:
    return p.cwiseQuotient(size).norm() - 1.0f;
  }
  return 0.0f;
}

} // namespace

TEST_F(PhParticleCollisionRender, OneDroppedOnAFloorLiesOnItOrComesBack) {
  for (const float bounce : {0.0f, 1.0f, 0.5f}) {
    PhParticleSettings s = single(0.0f);
    s.gravity = PhVector3f(0.0f, -10.0f, 0.0f);
    s.bounce = bounce;
    PhParticleSystem system;
    use(system, s);
    PhParticleSystem::Emitter emitter;
    emitter.matrix = placedAt({0.0f, 1.1f, 0.0f});
    emitter.colliders.push_back({});
    // A metre down in 0.447 s: then up again to the top at 0.894.
    float highest = 0.0f;
    for (int i = 1; i <= 240; ++i) {
      runTo(system, i * kFrame, emitter);
      const auto alive = system.read();
      ASSERT_EQ(alive.size(), 1u);
      ASSERT_GE(alive[0].position[1], 0.1f - 1e-4f) << i;
      if (i > 28 && i < 80)
        highest = std::max(highest, alive[0].position[1] - 0.1f);
    }
    EXPECT_NEAR(highest, bounce * bounce, 0.08f) << bounce;
    if (bounce == 1.0f)
      continue;
    // Come to rest, and dead still there.
    const Particle rest = system.read()[0];
    EXPECT_NEAR(rest.position[1], 0.1f, 1e-3f) << bounce;
    EXPECT_NEAR(rest.velocity[1], 0.0f, 0.2f) << bounce;
  }
}

TEST_F(PhParticleCollisionRender, FrictionStopsASliderWhereItWould) {
  PhParticleSettings s = single(4.0f);
  s.gravity = PhVector3f(0.0f, -10.0f, 0.0f);
  s.friction = 0.4f;
  PhParticleSystem system;
  use(system, s);
  PhParticleSystem::Emitter emitter;
  // Its up is the world's +X, lying on the floor from the start.
  emitter.matrix = placedAt(
      {0.0f, 0.1f, 0.0f},
      Eigen::Quaternionf(Eigen::AngleAxisf(-std::numbers::pi_v<float> / 2.0f,
                                           Eigen::Vector3f::UnitZ())));
  emitter.colliders.push_back({});
  play(system, 0.5, kFrame, emitter);
  EXPECT_NEAR(system.read()[0].velocity[0], 2.0f, 0.1f);
  play(system, 0.5, 3.0, kFrame, emitter, [](double) {});
  const auto alive = system.read();
  ASSERT_EQ(alive.size(), 1u);
  // v^2 / (2 mu g).
  EXPECT_NEAR(alive[0].position[0], 2.0f, 0.05f);
  EXPECT_NEAR(alive[0].velocity[0], 0.0f, 1e-3f);
}

TEST_F(PhParticleCollisionRender, NoneIsEverInsideAnyOfTheShapes) {
  const Eigen::Quaternionf turned(
      Eigen::AngleAxisf(0.7f, Eigen::Vector3f(1.0f, 2.0f, 3.0f).normalized()));
  for (const Shape shape : {Shape::Plane, Shape::Box, Shape::Capsule,
                            Shape::Cylinder, Shape::Ellipsoid}) {
    Collider collider;
    collider.shape = shape;
    collider.size = PhVector3f(0.3f, 0.5f, 0.4f);
    collider.matrix = placedAt({0.1f, 0.2f, 0.3f}, turned);

    PhParticleSettings s;
    s.rate = 4000.0f;
    s.lifetime = PhVector2f(1.0f, 1.5f);
    // From all round it, and in it.
    s.shape = PhParticleShape::Sphere;
    s.shapeSize = PhVector3f(2.0f, 0.0f, 0.0f);
    s.speed = PhVector2f(-8.0f, 1.0f);
    s.attraction = 10.0f;
    s.turbulence = 5.0f;
    s.size = PhVector2f(0.0f, 0.1f);
    s.collision = PhParticleCollision::Bounce;
    // How far a point is from an ellipsoid has no short answer.
    s.collisionSize = shape == Shape::Ellipsoid ? 0.0f : 1.0f;
    PhParticleSystem system;
    use(system, s);
    PhParticleSystem::Emitter emitter;
    emitter.colliders = {collider};
    size_t touching = 0;
    for (int i = 0; i < 6; ++i) {
      runTo(system, 1.5 + i * 0.13, emitter);
      const auto alive = system.read();
      ASSERT_GT(alive.size(), 3000u);
      for (const Particle &p : alive) {
        const float radius = p.size * 0.5f * s.collisionSize;
        const float gap = outside(collider, positionOf(p)) - radius;
        ASSERT_GE(gap, -2e-3f) << int(shape);
        ASSERT_TRUE(velocityOf(p).toEigen().allFinite());
        touching += gap < 0.01f;
      }
    }
    EXPECT_GT(touching, 100u) << int(shape);
  }
}

TEST_F(PhParticleCollisionRender, AThinWallStopsAFastOne) {
  // 40 m/s is 0.67 m a step, and the wall 6 cm.
  PhParticleSettings s = single(0.0f);
  s.burst = 2000;
  s.speed = PhVector2f(30.0f, 40.0f);
  s.spread = 30.0f;
  s.size = PhVector2f(0.02f, 0.02f);
  PhParticleSystem system;
  use(system, s);
  PhParticleSystem::Emitter emitter;
  Collider wall;
  wall.shape = Shape::Box;
  wall.size = PhVector3f(50.0f, 0.03f, 50.0f);
  wall.matrix = placedAt({0.0f, 2.0f, 0.0f});
  emitter.colliders = {wall};
  play(system, 0.5, kFrame, emitter);
  for (const Particle &p : system.read())
    ASSERT_NEAR(p.position[1], 1.96f, 1e-3f);
}

TEST_F(PhParticleCollisionRender, OneThatDiesDoesSoThere) {
  PhParticleSettings s = single(2.0f);
  s.collision = PhParticleCollision::Die;
  s.trail = 0.3f;
  PhParticleSystem system;
  use(system, s);
  PhParticleSystem::Emitter emitter;
  Collider ceiling;
  ceiling.matrix =
      placedAt({0.0f, 1.0f, 0.0f},
               Eigen::Quaternionf(Eigen::AngleAxisf(std::numbers::pi_v<float>,
                                                    Eigen::Vector3f::UnitX())));
  emitter.colliders = {ceiling};
  play(system, 0.4, kFrame, emitter);
  EXPECT_EQ(system.read().size(), 1u);
  play(system, 0.4, 0.5, kFrame, emitter, [](double) {});
  EXPECT_TRUE(system.read().empty());
}

// The same whatever the picture's rate, and played to or sought.
TEST_F(PhParticleCollisionRender, WhatStandsStillIsMetTheSameAtAnyFrameRate) {
  PhParticleSettings s;
  s.rate = 500.0f;
  s.lifetime = PhVector2f(1.0f, 2.0f);
  s.speed = PhVector2f(2.0f, 5.0f);
  s.spread = 60.0f;
  s.gravity = PhVector3f(0.0f, -9.81f, 0.0f);
  s.collision = PhParticleCollision::Bounce;
  PhParticleSystem::Emitter emitter;
  Collider ball;
  ball.id = 1;
  ball.shape = Shape::Capsule;
  ball.size = PhVector3f(0.5f, 0.0f, 0.0f);
  ball.matrix = placedAt({0.2f, 1.0f, 0.1f});
  Collider floor;
  floor.id = 2;
  floor.matrix = placedAt(
      {0.0f, -0.1f, 0.0f},
      Eigen::Quaternionf(Eigen::AngleAxisf(0.2f, Eigen::Vector3f::UnitX())));
  emitter.colliders = {ball, floor};
  PhParticleSystem at60, at24, at144, sought;
  for (auto *system : {&at60, &at24, &at144, &sought})
    use(*system, s);
  play(at60, 2.5, 1.0 / 60.0, emitter);
  play(at24, 2.5, 1.0 / 24.0, emitter);
  play(at144, 2.5, 1.0 / 144.0, emitter);
  runTo(sought, 2.5, emitter);
  const auto expected = at60.read();
  ASSERT_GT(expected.size(), 500u);
  for (auto *other : {&at24, &at144, &sought}) {
    const auto got = other->read();
    ASSERT_EQ(got.size(), expected.size());
    EXPECT_EQ(
        std::memcmp(got.data(), expected.data(), got.size() * sizeof(Particle)),
        0);
  }
}

TEST_F(PhParticleCollisionRender, WhatMovesSweepsThemAlong) {
  for (const double frame : {1.0 / 60.0, 1.0 / 144.0, 1.0 / 25.0}) {
    PhParticleSettings s = single(0.0f);
    s.burst = 500;
    s.shape = PhParticleShape::Box;
    s.shapeSize = PhVector3f(1.0f, 1.0f, 1.0f);
    s.size = PhVector2f(0.02f, 0.02f);
    PhParticleSystem system;
    use(system, s);
    PhParticleSystem::Emitter emitter;
    // 5 cm thick at 6 m/s: 10 cm a step.
    Collider paddle;
    paddle.shape = Shape::Box;
    paddle.size = PhVector3f(0.025f, 5.0f, 5.0f);
    emitter.colliders = {paddle};
    const auto move = [&](double t) {
      emitter.colliders[0].matrix =
          placedAt({-1.0f + 6.0f * float(std::max(t - 0.1, 0.0)), 0.0f, 0.0f});
    };
    move(0.0);
    play(system, 0.0, 0.5, frame, emitter, move);
    const auto alive = system.read();
    ASSERT_EQ(alive.size(), 500u);
    for (const Particle &p : alive) {
      ASSERT_GE(p.position[0], 1.4f + 0.035f - 2e-2f) << frame;
      ASSERT_NEAR(p.velocity[0], 6.0f, 0.1f) << frame;
    }
  }
}

namespace {

struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhParticleResource> asset;
  std::shared_ptr<PhParticleComponent3d> emitter;
  PhNode3d *node = nullptr;

  explicit Stage(const PhParticleSettings &settings) {
    node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Emitter"));
    asset = std::make_shared<PhParticleResource>();
    asset->setSettings(settings);
    emitter = std::make_shared<PhParticleComponent3d>();
    emitter->setParticles(PhRef<PhParticleResource>(asset));
    node->addComponent(emitter);
    scene.load();
  }

  std::shared_ptr<PhColliderComponent3d>
  add(PhCollisionShapeType type, const PhVector3f &position,
      PhVector3f halfExtents = {0.5f, 0.5f, 0.5f}) {
    auto shape = std::make_shared<PhCollisionShapeResource>();
    shape->setShapeType(type);
    shape->setHalfExtents(halfExtents);
    auto collider = std::make_shared<PhColliderComponent3d>();
    collider->setShape(PhRef<PhCollisionShapeResource>(shape));
    auto *holder =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Collider"));
    holder->transform().setPosition(position);
    holder->addComponent(collider);
    return collider;
  }

  // Where the one particle is, in the world, a second after it set off.
  PhVector3f after(double seconds) {
    emitter->stop();
    scene.updateContent();
    emitter->seek(seconds);
    scene.updateContent();
    const auto alive = emitter->system().read();
    if (alive.size() != 1)
      return {-1.0f, -1.0f, -1.0f};
    const PhVector3f at = positionOf(alive[0]);
    if (emitter->space() == PhParticleSpace::World)
      return at;
    return PhVector3f(
        (node->worldMatrix().toEigen() * at.toEigen().homogeneous()).head<3>());
  }
};

} // namespace

TEST_F(PhParticleCollisionRender, TheScenesCollidersAreWhatTheyMeet) {
  // Up at a metre a second, into a box from 1.5 m on.
  Stage stage(single(1.0f));
  const auto box = stage.add(PhCollisionShapeType::Box, {0.0f, 2.0f, 0.0f});
  EXPECT_NEAR(stage.after(3.0).y(), 1.4f, 1e-3f);

  // As large as its node makes it, and it itself.
  box->node()->transform().setScale(PhVector3f(1.0f, 2.0f, 1.0f));
  EXPECT_NEAR(stage.after(3.0).y(), 0.9f, 1e-3f);
  box->node()->transform().setScale(PhVector3f(1.0f, 1.0f, 1.0f));
  box->setLocalTransform(PhTransformf::Scale({1.0f, 0.5f, 1.0f}));
  EXPECT_NEAR(stage.after(3.0).y(), 1.65f, 1e-3f);
  box->setLocalTransform({});

  // As large as they are drawn, whichever says so.
  stage.emitter->setSizeScale(2.0f);
  EXPECT_NEAR(stage.after(3.0).y(), 1.3f, 1e-3f);
  stage.emitter->setSizeScale(1.0f);
  stage.node->transform().setScale(PhVector3f(2.0f, 2.0f, 2.0f));
  stage.emitter->setSpace(PhParticleSpace::Local);
  EXPECT_NEAR(stage.after(3.0).y(), 1.3f, 1e-3f);
  stage.emitter->setSpace(PhParticleSpace::World);
  stage.node->transform().setScale(PhVector3f(1.0f, 1.0f, 1.0f));

  box->setTrigger(true);
  EXPECT_NEAR(stage.after(3.0).y(), 3.0f, 1e-3f);
  box->setTrigger(false);
  box->setLayer(4);
  EXPECT_NEAR(stage.after(3.0).y(), 1.4f, 1e-3f);
  stage.emitter->setCollisionMask(~4u);
  EXPECT_NEAR(stage.after(3.0).y(), 3.0f, 1e-3f);
  stage.emitter->setCollisionMask(4u);
  EXPECT_NEAR(stage.after(3.0).y(), 1.4f, 1e-3f);
  box->setEnabled(false);
  EXPECT_NEAR(stage.after(3.0).y(), 3.0f, 1e-3f);
  box->setEnabled(true);
  box->node()->setActive(false);
  EXPECT_NEAR(stage.after(3.0).y(), 3.0f, 1e-3f);
}

TEST_F(PhParticleCollisionRender, TheNearestCountWhereThereAreMany) {
  Stage stage(single(1.0f));
  for (int i = 0; i < 60; ++i)
    stage.add(PhCollisionShapeType::Box, {float(20 + i), 0.0f, 0.0f});
  stage.add(PhCollisionShapeType::Box, {0.0f, 2.0f, 0.0f});
  EXPECT_NEAR(stage.after(3.0).y(), 1.4f, 1e-3f);
}
