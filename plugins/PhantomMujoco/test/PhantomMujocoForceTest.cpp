#include "PhMujocoProvider.hpp"
#include "PhMujocoSettingsResource.hpp"
#if defined(PH_TEST_BULLET)
#include <PhBulletProvider.hpp>
#endif
#if defined(PH_TEST_JOLT)
#include <PhJoltProvider.hpp>
#endif
#include <physics/PhPhysicsWorld.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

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
  // A cloth of 5 by 5 vertices, 40 cm wide, flat.
  PhPhysicsDeformableDesc &cloth(const std::string &name,
                                 const PhVector3f &position) {
    PhPhysicsDeformableDesc &made = soft(name, position);
    for (int z = 0; z < 5; ++z)
      for (int x = 0; x < 5; ++x)
        made.vertices.push_back({0.1f * static_cast<float>(x) - 0.2f, 0.0f,
                                 0.1f * static_cast<float>(z) - 0.2f});
    for (uint32_t z = 0; z < 4; ++z)
      for (uint32_t x = 0; x < 4; ++x) {
        const uint32_t a = z * 5 + x;
        for (const uint32_t vertex : {a, a + 5, a + 1, a + 1, a + 5, a + 6})
          made.elements.push_back(vertex);
      }
    made.thickness = 0.01f;
    made.young = 1.0e4f;
    made.elasticDamping = 0.01f;
    made.elastic2d = PhPhysicsDeformableElastic2d::Both;
    return made;
  }
  // The surface of a cube, moved by a cage around it.
  PhPhysicsDeformableDesc &caged(const std::string &name,
                                 const PhVector3f &position) {
    PhPhysicsDeformableDesc &made = soft(name, position);
    for (int i = 0; i < 8; ++i)
      made.vertices.push_back(
          {i & 1 ? 0.2f : -0.2f, i & 2 ? 0.2f : -0.2f, i & 4 ? 0.2f : -0.2f});
    made.elements = {0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4,
                     2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5};
    made.dof = PhPhysicsDeformableDof::Trilinear;
    made.young = 1.0e4f;
    made.elasticDamping = 0.01f;
    return made;
  }
  PhPhysicsDeformableDesc &soft(const std::string &name,
                                const PhVector3f &position) {
    PhPhysicsDeformableDesc &made = snapshot.deformables.emplace_back();
    made.deformableId = made.nodeId = name;
    made.worldTransform.setPosition(position);
    made.mass = 0.5f;
    made.radius = 0.005f;
    return made;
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

std::vector<PhVector3f> verticesOf(PhPhysicsWorld &world,
                                   const std::string &deformable) {
  PhPhysicsWriteBack out;
  world.writeBack(out);
  for (const auto &one : out.deformables)
    if (one.deformableId == deformable && !one.worldVertices.empty())
      return one.worldVertices;
  ADD_FAILURE() << deformable << " is not there";
  return {PhVector3f(0.0f, 0.0f, 0.0f)};
}
PhVector3f middleOf(PhPhysicsWorld &world, const std::string &deformable) {
  PhVector3f sum(0.0f, 0.0f, 0.0f);
  const auto vertices = verticesOf(world, deformable);
  for (const PhVector3f &vertex : vertices)
    sum += vertex;
  return PhVector3f(sum / static_cast<float>(vertices.size()));
}

// Pulls all of it alike.
void pullAll(PhPhysicsDeformableDesc &deformable, const PhPhysicsPull &pull) {
  deformable.pulls.assign(deformable.vertices.size(), pull);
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

// The same of what turns it, round each of the world's axes and however heavy
// it is round its own.
TEST(PhantomForceTest, ItIsTurnedAsFastHoweverHeavyItIs) {
  inEach([](PhPhysicsProvider &provider) {
    for (const PhVector3f &turn :
         {PhVector3f(2.0f, 0.0f, 0.0f), PhVector3f(0.0f, 2.0f, 0.0f),
          PhVector3f(0.0f, 0.0f, 2.0f)}) {
      Stage stage;
      stage.box("light", {0.0f, 0.0f, 0.0f}).pull.turn = turn;
      PhPhysicsBodyDesc &heavy =
          stage.box("heavy", {5.0f, 0.0f, 0.0f}, {0.1f, 0.5f, 0.25f});
      heavy.mass = 40.0f;
      heavy.pull.turn = turn;
      auto world = provider.createWorld(stage.snapshot.world);
      world->rebuild(stage.snapshot);
      stepFor(*world, stage, 0.25);
      const PhVector3f wanted(turn * 0.25f);
      for (const char *name : {"light", "heavy"}) {
        SCOPED_TRACE(name);
        expectNear(stateOf(*world, name).angularVelocity, wanted, 0.01f);
        expectNear(velocityOf(*world, name), {0.0f, 0.0f, 0.0f}, 1e-3f);
      }
      // Some odd way round, where its own axes are not the world's.
      stage.snapshot.bodies[1].worldTransform.setRotation(
          PhQuaternionf(PhVector3f(1.0f, 2.0f, 0.5f).normalized(), 1.1f));
      auto turned = provider.createWorld(stage.snapshot.world);
      turned->rebuild(stage.snapshot);
      stepFor(*turned, stage, kFrame);
      const PhVector3f before = stateOf(*turned, "heavy").angularVelocity;
      stepFor(*turned, stage, kFrame);
      expectNear(PhVector3f(stateOf(*turned, "heavy").angularVelocity - before),
                 PhVector3f(turn * static_cast<float>(kFrame)), 1e-3f);
    }
  });
}

TEST(PhantomForceTest, AWindTurnsItAsFastAsTheAirTurns) {
  inEach([](PhPhysicsProvider &provider) {
    for (const float grip : {2.0f, 1e4f}) {
      SCOPED_TRACE(grip);
      Stage stage;
      PhPhysicsBodyDesc &body = stage.box("body", {0.0f, 0.0f, 0.0f});
      body.pull.grip = grip;
      body.pull.turn = {0.0f, 3.0f * grip, 0.0f};
      auto world = provider.createWorld(stage.snapshot.world);
      world->rebuild(stage.snapshot);
      stepFor(*world, stage, 0.5);
      expectNear(stateOf(*world, "body").angularVelocity,
                 {0.0f, 3.0f * (1.0f - std::exp(-grip * 0.5f)), 0.0f}, 0.05f);
    }
  });
}

// One whose mass lies beside its middle is taken by that: it turns round there,
// and slower and slower as the air stands still.
TEST(PhantomForceTest, ATurningOneIsHeldByItsCentreOfMass) {
  inEach([](PhPhysicsProvider &provider) {
    Stage stage;
    PhPhysicsBodyDesc &body = stage.box("body", {0.0f, 0.0f, 0.0f});
    body.centerOfMass = {0.2f, 0.0f, 0.0f};
    body.inertiaDiagonal = {0.1f, 0.1f, 0.1f};
    body.angularVelocity = {0.0f, 6.0f, 0.0f};
    // As a brake.
    body.pull.grip = 50.0f;
    // For it to go on turning.
    body.pull.turn = {0.0f, 6.0f * 50.0f, 0.0f};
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
    stage.snapshot.bodies.back().pull.turn = {0.0f, 0.0f, 0.0f};
    stepFor(*world, stage, 0.5);
    expectNear(centre(), before, 5e-3f);
    EXPECT_NEAR(stateOf(*world, "body").angularVelocity.y(), 0.0f, 0.01f);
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

TEST(PhantomForceTest, ASoftOneIsMovedAsFastAsAHardOne) {
  inEach([](PhPhysicsProvider &provider) {
    Stage stage;
    PhPhysicsPull pull;
    pull.push = {0.5f, 1.0f, -1.5f};
    stage.box("hard", {0.0f, 0.0f, 0.0f}).pull = pull;
    pullAll(stage.cloth("light", {5.0f, 0.0f, 0.0f}), pull);
    PhPhysicsDeformableDesc &heavy = stage.cloth("heavy", {10.0f, 0.0f, 0.0f});
    heavy.mass = 20.0f;
    // It goes the way the world has it, however it lies.
    heavy.worldTransform.setRotation(PhQuaternionf(
        Eigen::Quaternionf(Eigen::AngleAxisf(1.0f, Eigen::Vector3f::UnitZ()))));
    pullAll(heavy, pull);
    pullAll(stage.caged("caged", {15.0f, 0.0f, 0.0f}), pull);
    stage.cloth("other", {20.0f, 0.0f, 0.0f});
    auto world = provider.createWorld(stage.snapshot.world);
    world->rebuild(stage.snapshot);
    stepFor(*world, stage, 1.0);
    const PhVector3f went = stateOf(*world, "hard").worldTransform.position();
    expectNear(went, PhVector3f(pull.push * 0.5f), 0.03f);
    float x = 5.0f;
    for (const char *name : {"light", "heavy", "caged"}) {
      SCOPED_TRACE(name);
      expectNear(PhVector3f(middleOf(*world, name) - PhVector3f(x, 0.0f, 0.0f)),
                 went, 0.03f);
      x += 5.0f;
    }
    expectNear(middleOf(*world, "other"), {20.0f, 0.0f, 0.0f}, 1e-3f);

    // It ends when the scene says so, and what they had stays.
    for (PhPhysicsBodyDesc &body : stage.snapshot.bodies)
      body.pull = {};
    for (PhPhysicsDeformableDesc &deformable : stage.snapshot.deformables)
      deformable.pulls.clear();
    const PhVector3f before = middleOf(*world, "light");
    stepFor(*world, stage, 0.5);
    expectNear(PhVector3f(middleOf(*world, "light") - before),
               PhVector3f(pull.push * 0.5f), 0.03f);
  });
}

TEST(PhantomForceTest, AWindTakesASoftOneAlongUpToItsSpeed) {
  inEach([](PhPhysicsProvider &provider) {
    for (const float grip : {4.0f, 1e4f}) {
      SCOPED_TRACE(grip);
      Stage stage;
      const PhVector3f wind(1.0f, -0.5f, 0.5f);
      PhPhysicsPull pull;
      pull.grip = grip;
      pull.blow = PhVector3f(wind * grip);
      pullAll(stage.cloth("cloth", {0.0f, 0.0f, 0.0f}), pull);
      pullAll(stage.caged("caged", {5.0f, 0.0f, 0.0f}), pull);
      auto world = provider.createWorld(stage.snapshot.world);
      world->rebuild(stage.snapshot);
      stepFor(*world, stage, 2.0);
      const PhVector3f cloth = middleOf(*world, "cloth");
      const PhVector3f caged = middleOf(*world, "caged");
      stepFor(*world, stage, 0.5);
      expectNear(PhVector3f(middleOf(*world, "cloth") - cloth),
                 PhVector3f(wind * 0.5f), 0.02f);
      expectNear(PhVector3f(middleOf(*world, "caged") - caged),
                 PhVector3f(wind * 0.5f), 0.02f);
    }
  });
}

// What pulls one side of it only bends it, and what holds it still holds.
TEST(PhantomForceTest, ASoftOneIsPulledWhereTheForceIs) {
  inEach([](PhPhysicsProvider &provider) {
    Stage stage;
    PhPhysicsDeformableDesc &cloth = stage.cloth("cloth", {0.0f, 0.0f, 0.0f});
    cloth.pulls.resize(cloth.vertices.size());
    for (uint32_t i = 0; i < cloth.vertices.size(); ++i) {
      if (cloth.vertices[i].x() < -0.15f)
        cloth.fixedVertices.push_back(i);
      if (cloth.vertices[i].x() > 0.15f)
        cloth.pulls[i].push = {0.0f, 20.0f, 0.0f};
    }
    // Those that are held are not moved, however they are pulled.
    for (const uint32_t held : cloth.fixedVertices)
      cloth.pulls[held].push = {0.0f, -50.0f, 0.0f};
    auto world = provider.createWorld(stage.snapshot.world);
    world->rebuild(stage.snapshot);
    stepFor(*world, stage, 0.25);
    const auto now = verticesOf(*world, "cloth");
    ASSERT_EQ(now.size(), cloth.vertices.size());
    for (size_t row = 0; row < 25; row += 5) {
      expectNear(now[row], cloth.vertices[row], 0.01f);
      EXPECT_GT(now[row + 4].y(), 0.05f);
      EXPECT_GT(now[row + 4].y(), now[row + 2].y());
    }
  });
}

// The air of the world, too, takes a cloth along until it is as fast as that
// is, and no less.
TEST(PhantomForceTest, TheWorldsAirTakesASoftOneAlongUpToItsSpeed) {
  inEach([](PhPhysicsProvider &provider) {
    if (provider.name() == PhMujocoProvider().name())
      return; // its own, which is a drag on each vertex
    Stage stage;
    const PhVector3f wind(0.0f, 2.0f, 0.0f);
    stage.snapshot.world.fluidDensity = 10.0f;
    stage.snapshot.world.fluidVelocity = wind;
    stage.cloth("cloth", {0.0f, 0.0f, 0.0f}).mass = 0.05f;
    auto world = provider.createWorld(stage.snapshot.world);
    world->rebuild(stage.snapshot);
    // At once, though it was at rest.
    stepFor(*world, stage, kFrame);
    EXPECT_GT(middleOf(*world, "cloth").y(), 0.002f);
    stepFor(*world, stage, 3.0);
    const PhVector3f before = middleOf(*world, "cloth");
    stepFor(*world, stage, 0.5);
    const PhVector3f after = middleOf(*world, "cloth");
    EXPECT_NEAR((after.y() - before.y()) / 0.5f, wind.y(), 0.15f);

    // The wind turns.
    stage.snapshot.world.fluidVelocity = PhVector3f(-wind);
    stepFor(*world, stage, 3.0);
    const PhVector3f turned = middleOf(*world, "cloth");
    stepFor(*world, stage, 0.5);
    EXPECT_NEAR((middleOf(*world, "cloth").y() - turned.y()) / 0.5f, -wind.y(),
                0.15f);
  });
}

// What is told of a body that turns round beside its middle is how fast its
// mass goes.
TEST(PhantomForceTest, TheVelocityToldIsThatOfTheMass) {
  inEach([](PhPhysicsProvider &provider) {
    Stage stage;
    PhPhysicsBodyDesc &body = stage.box("body", {0.0f, 0.0f, 0.0f});
    body.centerOfMass = {0.2f, 0.0f, 0.0f};
    body.inertiaDiagonal = {0.1f, 0.1f, 0.1f};
    body.linearVelocity = {0.0f, 1.0f, 0.0f};
    body.angularVelocity = {0.0f, 0.0f, 5.0f};
    auto world = provider.createWorld(stage.snapshot.world);
    world->rebuild(stage.snapshot);
    for (int i = 0; i < 30; ++i) {
      stepFor(*world, stage, kFrame);
      expectNear(velocityOf(*world, "body"), {0.0f, 1.0f, 0.0f}, 0.02f);
    }
    const auto at = stateOf(*world, "body").worldTransform;
    expectNear(PhVector3f(at.position() +
                          at.rotation() * PhVector3f(0.2f, 0.0f, 0.0f)),
               {0.2f, 0.5f, 0.0f}, 0.03f);
  });
}

TEST(PhantomForceTest, ASoftOneMayStartOutOfShape) {
  Stage stage;
  PhPhysicsDeformableDesc &cloth = stage.cloth("cloth", {1.0f, 2.0f, 3.0f});
  cloth.restVertices = cloth.vertices;
  // Drawn out along x, and a little up at one end.
  for (PhVector3f &vertex : cloth.vertices)
    vertex = {vertex.x() * 1.25f, vertex.x() > 0.15f ? 0.03f : 0.0f,
              vertex.z()};
  const auto started = cloth.vertices;
  const auto rest = cloth.restVertices;
  PhMujocoProvider provider;
  auto world = provider.createWorld(stage.snapshot.world);
  world->rebuild(stage.snapshot);
  const auto told = verticesOf(*world, "cloth");
  ASSERT_EQ(told.size(), started.size());
  for (size_t i = 0; i < told.size(); ++i)
    expectNear(PhVector3f(told[i] - PhVector3f(1.0f, 2.0f, 3.0f)), started[i],
               1e-4f);
  // It draws together to how wide it is at rest.
  const auto width = [&] {
    const auto now = verticesOf(*world, "cloth");
    return (now[14] - now[10]).norm();
  };
  EXPECT_NEAR(width(), 0.5f, 1e-3f);
  float least = 1.0f;
  for (int i = 0; i < 60; ++i) {
    stepFor(*world, stage, kFrame);
    least = std::min(least, width());
  }
  EXPECT_LT(least, 0.45f);
  EXPECT_NEAR((rest[14] - rest[10]).norm(), 0.4f, 1e-4f);
}
