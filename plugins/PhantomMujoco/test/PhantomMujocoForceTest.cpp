#include "PhMujocoProvider.hpp"
#include "PhMujocoSettingsResource.hpp"
#if defined(PH_TEST_BULLET)
#include <PhBulletProvider.hpp>
#endif
#if defined(PH_TEST_JOLT)
#include <PhJoltProvider.hpp>
#endif
#include <physics/PhPhysicsWorld.hpp>

#include <cmath>
#include <functional>
#include <memory>
#include <string>

#include <gtest/gtest.h>
#include <mujoco/mujoco.h>

// What the scene's forces do to bodies, in each of the physics that are built.
namespace {

constexpr double kFrame = 1.0 / 60.0;

struct Stage {
  PhPhysicsSceneSnapshot snapshot;

  explicit Stage(float gravity = 0.0f) {
    snapshot.world.sceneId = "forces";
    snapshot.world.gravity = {0.0f, gravity, 0.0f};
    PhPhysicsMaterialDesc material;
    material.materialId = "material";
    snapshot.materials.push_back(material);
  }

  PhPhysicsBodyDesc &
  box(const std::string &name, const PhVector3f &position,
      const PhVector3f &half = {0.25f, 0.25f, 0.25f},
      PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Dynamic) {
    PhCollisionShapeDesc shape;
    shape.type = PhCollisionShapeType::Box;
    shape.halfExtents = half;
    shape.shapeId = name + "-shape";
    snapshot.shapes.push_back(shape);
    PhPhysicsColliderDesc collider;
    collider.colliderId = name + "-collider";
    collider.nodeId = name + "-node";
    collider.bodyId = name;
    collider.shapeId = shape.shapeId;
    collider.materialId = "material";
    snapshot.colliders.push_back(collider);
    PhPhysicsBodyDesc &body = snapshot.bodies.emplace_back();
    body.bodyId = name;
    body.nodeId = collider.nodeId;
    body.motion = motion;
    body.mass = 1.0f;
    body.linearDamping = body.angularDamping = 0.0f;
    body.worldTransform.setPosition(position);
    return body;
  }
  void floor() {
    box("floor", {0.0f, -0.5f, 0.0f}, {20.0f, 0.5f, 20.0f},
        PhPhysicsBodyMotion::Static);
  }
};

PhPhysicsBodyWriteBack stateOf(PhPhysicsWorld &world, const std::string &body) {
  PhPhysicsWriteBack out;
  world.writeBack(out);
  for (const auto &one : out.bodies)
    if (one.bodyId == body)
      return one;
  ADD_FAILURE() << body << " is not there";
  return {};
}
PhVector3f velocityOf(PhPhysicsWorld &world, const std::string &body) {
  return stateOf(world, body).linearVelocity;
}

// As the scene does: told of it anew before each step.
void stepFor(PhPhysicsWorld &world, const Stage &stage, double seconds) {
  for (double at = 0.0; at < seconds - 1e-6; at += kFrame) {
    world.syncFromScene(stage.snapshot);
    world.step(kFrame);
  }
}

void expectNear(const PhVector3f &got, const PhVector3f &wanted, float by) {
  EXPECT_LT((got - wanted).norm(), by)
      << got.x() << " " << got.y() << " " << got.z();
}

void inEach(const std::function<void(PhPhysicsProvider &)> &check) {
  const auto of = [&](PhPhysicsProvider &provider) {
    SCOPED_TRACE(provider.name());
    EXPECT_TRUE(provider.capabilities().supports(PhPhysicsFeature::Forces));
    check(provider);
  };
  PhMujocoProvider mujoco;
  of(mujoco);
#if defined(PH_TEST_JOLT)
  PhJoltProvider jolt;
  of(jolt);
#endif
#if defined(PH_TEST_BULLET)
  PhBulletProvider bullet;
  of(bullet);
#endif
}

} // namespace

TEST(PhantomForceTest, AHeavyOneIsMovedAsFastAsALightOne) {
  inEach([](PhPhysicsProvider &provider) {
    Stage stage;
    const PhVector3f push(1.0f, 2.0f, -3.0f);
    stage.box("light", {0.0f, 0.0f, 0.0f}).pull.push = push;
    PhPhysicsBodyDesc &heavy = stage.box("heavy", {5.0f, 0.0f, 0.0f});
    heavy.mass = 40.0f;
    heavy.pull.push = push;
    stage.box("other", {10.0f, 0.0f, 0.0f});
    auto world = provider.createWorld(stage.snapshot.world);
    world->rebuild(stage.snapshot);
    stepFor(*world, stage, 1.0);
    expectNear(velocityOf(*world, "light"), push, 0.02f);
    expectNear(velocityOf(*world, "heavy"), push, 0.02f);
    expectNear(velocityOf(*world, "other"), {0.0f, 0.0f, 0.0f}, 1e-4f);
    // At its centre of mass: it is not turned.
    expectNear(stateOf(*world, "heavy").angularVelocity, {0.0f, 0.0f, 0.0f},
               1e-3f);

    // It ends when the scene says so, and what it had stays.
    for (PhPhysicsBodyDesc &body : stage.snapshot.bodies)
      body.pull = {};
    stepFor(*world, stage, 0.5);
    expectNear(velocityOf(*world, "light"), push, 0.02f);
    expectNear(velocityOf(*world, "heavy"), push, 0.02f);
  });
}

// However strong the wind is, it neither overshoots nor swings.
TEST(PhantomForceTest, AWindTakesItAlongUpToItsSpeed) {
  inEach([](PhPhysicsProvider &provider) {
    for (const float grip : {2.0f, 400.0f, 1e5f}) {
      SCOPED_TRACE(grip);
      Stage stage;
      const PhVector3f wind(3.0f, -1.0f, 2.0f);
      PhPhysicsBodyDesc &body = stage.box("body", {0.0f, 0.0f, 0.0f});
      body.pull.grip = grip;
      body.pull.blow = PhVector3f(wind * grip);
      auto world = provider.createWorld(stage.snapshot.world);
      world->rebuild(stage.snapshot);
      for (int i = 1; i <= 30; ++i) {
        stepFor(*world, stage, kFrame);
        const float share = 1.0f - std::exp(-grip * float(i * kFrame));
        expectNear(velocityOf(*world, "body"), PhVector3f(wind * share), 0.03f);
      }
    }
  });
}

// One whose mass lies beside its middle is taken by that: while it turns, the
// wind has nothing to do with how fast its sides go by.
TEST(PhantomForceTest, ATurningOneIsHeldByItsCentreOfMass) {
  inEach([](PhPhysicsProvider &provider) {
    Stage stage;
    PhPhysicsBodyDesc &body = stage.box("body", {0.0f, 0.0f, 0.0f});
    body.centerOfMass = {0.2f, 0.0f, 0.0f};
    body.inertiaDiagonal = {0.1f, 0.1f, 0.1f};
    body.angularVelocity = {0.0f, 6.0f, 0.0f};
    // As a brake.
    body.pull.grip = 50.0f;
    auto world = provider.createWorld(stage.snapshot.world);
    world->rebuild(stage.snapshot);
    stepFor(*world, stage, 0.5);
    const auto centre = [&] {
      const auto at = stateOf(*world, "body").worldTransform;
      return PhVector3f(at.position() +
                        at.rotation() * PhVector3f(0.2f, 0.0f, 0.0f));
    };
    const PhVector3f before = centre();
    for (int i = 0; i < 20; ++i) {
      stepFor(*world, stage, kFrame);
      expectNear(centre(), before, 5e-3f);
    }
    EXPECT_NEAR(stateOf(*world, "body").angularVelocity.y(), 6.0f, 0.1f);
  });
}

TEST(PhantomForceTest, WakesWhatSleeps) {
  inEach([](PhPhysicsProvider &provider) {
    Stage stage(-9.80665f);
    stage.floor();
    stage.box("body", {0.0f, 0.25f, 0.0f}).sleepEnabled = true;
    if (provider.name() == PhMujocoProvider().name()) {
      auto settings = std::make_shared<PhMujocoSettingsResource>();
      settings->setEnableFlags(settings->enableFlags() | mjENBL_SLEEP);
      stage.snapshot.world.settings = settings;
    }
    auto world = provider.createWorld(stage.snapshot.world);
    world->rebuild(stage.snapshot);
    stepFor(*world, stage, 5.0);
    const float before = stateOf(*world, "body").worldTransform.position().x();
    // Too little to wake it for.
    stage.snapshot.bodies.back().pull.push = {1e-4f, 0.0f, 0.0f};
    stepFor(*world, stage, 0.5);
    EXPECT_NEAR(stateOf(*world, "body").worldTransform.position().x(), before,
                1e-4f);
    stage.snapshot.bodies.back().pull.push = {15.0f, 0.0f, 0.0f};
    stepFor(*world, stage, 0.5);
    EXPECT_GT(stateOf(*world, "body").worldTransform.position().x(),
              before + 0.3f);
  });
}
