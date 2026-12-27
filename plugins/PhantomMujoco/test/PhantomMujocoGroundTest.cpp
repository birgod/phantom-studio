#include "PhMujocoProvider.hpp"
#include "PhMujocoSettingsResource.hpp"
#if defined(PH_TEST_BULLET)
#include <PhBulletProvider.hpp>
#endif
#if defined(PH_TEST_JOLT)
#include <PhJoltProvider.hpp>
#endif
#include <core/PhImage.hpp>
#include <physics/PhPhysicsWorld.hpp>
#include <render/PhHeightField.hpp>

#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <mujoco/mujoco.h>

// The ground a picture shows, and bodies on it, in each of the physics that
// are built.
namespace {

using Ground = std::shared_ptr<const PhHeightField>;

constexpr double kFrame = 1.0 / 60.0;

Ground read(int width, int height, const PhVector2f &half, float rise,
            const std::function<float(int, int)> &bright) {
  PhImage picture(width, height, PhImage::Format::RGBA32F);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const float level = bright(x, y);
      picture.setPixel(x, y, PhColor(level, level, level, 1.0f));
    }
  return PhHeightField::read(picture, half, rise, 0.5f, 513);
}

Ground level(float bright) {
  return read(8, 6, {2.0f, 2.0f}, 1.0f, [bright](int, int) { return bright; });
}

struct Stage {
  PhPhysicsSceneSnapshot snapshot;

  explicit Stage(const Ground &ground,
                 PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Static) {
    snapshot.world.sceneId = "ground";
    snapshot.world.gravity = {0.0f, -9.80665f, 0.0f};
    PhPhysicsMaterialDesc material;
    material.materialId = "material";
    snapshot.materials.push_back(material);
    PhCollisionShapeDesc shape;
    shape.type = PhCollisionShapeType::HeightField;
    shape.heights = ground;
    add("ground", shape, motion, {});
  }

  PhPhysicsColliderDesc &add(const std::string &name,
                             PhCollisionShapeDesc shape,
                             PhPhysicsBodyMotion motion,
                             const PhVector3f &position) {
    shape.shapeId = name + "-shape";
    snapshot.shapes.push_back(shape);
    PhPhysicsBodyDesc body;
    body.bodyId = name;
    body.nodeId = name + "-node";
    body.motion = motion;
    body.mass = 1.0f;
    body.worldTransform.setPosition(position);
    snapshot.bodies.push_back(body);
    PhPhysicsColliderDesc collider;
    collider.colliderId = name + "-collider";
    collider.nodeId = body.nodeId;
    collider.bodyId = name;
    collider.shapeId = shape.shapeId;
    collider.materialId = "material";
    snapshot.colliders.push_back(collider);
    return snapshot.colliders.back();
  }

  void ball(const std::string &name, float radius, const PhVector3f &position) {
    PhCollisionShapeDesc shape;
    shape.type = PhCollisionShapeType::Sphere;
    shape.radius = radius;
    add(name, shape, PhPhysicsBodyMotion::Dynamic, position);
  }

  void box(const std::string &name, float half, const PhVector3f &position) {
    PhCollisionShapeDesc shape;
    shape.type = PhCollisionShapeType::Box;
    shape.halfExtents = {half, half, half};
    add(name, shape, PhPhysicsBodyMotion::Dynamic, position);
  }
};

PhVector3f positionOf(PhPhysicsWorld &world, const std::string &body) {
  PhPhysicsWriteBack out;
  world.writeBack(out);
  for (const auto &one : out.bodies)
    if (one.bodyId == body)
      return one.worldTransform.position();
  ADD_FAILURE() << body << " is not there";
  return {};
}

void stepFor(PhPhysicsWorld &world, double seconds) {
  for (double at = 0.0; at < seconds - 1e-6; at += kFrame)
    world.step(kFrame);
}

void inEach(const std::function<void(PhPhysicsProvider &)> &check) {
  const auto of = [&](PhPhysicsProvider &provider) {
    SCOPED_TRACE(provider.name());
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

// Not mirrored, nor turned, nor stretched, nor cut off, and longer one way than
// the other.
TEST(PhantomPhysicsGroundTest, IsWhereThePictureHasIt) {
  const Ground ground = read(24, 10, {3.0f, 2.0f}, 1.5f, [](int x, int y) {
    return 0.2f + 0.02f * float(x) + 0.03f * float(y * y % 7) +
           (x == 5 && y == 2 ? 0.2f : 0.0f);
  });
  ASSERT_TRUE(ground);
  Stage stage(ground);
  PhTransformf where(PhVector3f(0.4f, 1.3f, -0.7f),
                     PhQuaternionf(std::cos(0.3f), 0.0f, std::sin(0.3f), 0.0f),
                     PhVector3f(1.0f, 1.0f, 1.0f));
  stage.snapshot.bodies.back().worldTransform = where;
  stage.snapshot.colliders.back().localTransform.setPosition(
      {0.2f, 0.1f, -0.3f});
  where = where * stage.snapshot.colliders.back().localTransform;
  inEach([&](PhPhysicsProvider &provider) {
    auto world = provider.createWorld(stage.snapshot.world);
    ASSERT_TRUE(world);
    world->rebuild(stage.snapshot);
    const auto below = [&](float x, float z) {
      PhPhysicsRaycastQuery ray;
      ray.origin = where.localToWorld({x, 5.0f, z});
      ray.direction = {0.0f, -1.0f, 0.0f};
      ray.distance = 20.0f;
      return world->raycast(ray);
    };
    // Along the lines between corners, where there is no diagonal to choose.
    const float cell = 6.0f / 24.0f;
    for (uint32_t column = 1; column + 1 < ground->columns; ++column)
      for (float z = -1.93f; z < 2.0f; z += 0.37f) {
        const float x = -3.0f + float(column) * cell;
        const auto hit = below(x, z);
        ASSERT_TRUE(hit.hit) << x << " " << z;
        EXPECT_EQ(hit.closest.colliderId, "ground-collider");
        EXPECT_NEAR(5.0f - hit.closest.distance, ground->at(x, z), 2e-3f)
            << x << " " << z;
        EXPECT_GT(hit.closest.normal.y(), 0.0f);
      }
    EXPECT_FALSE(below(3.1f, 0.0f).hit);
    EXPECT_FALSE(below(0.0f, -2.1f).hit);
  });
}

// Hills in a bowl, which nothing rolls out of.
TEST(PhantomPhysicsGroundTest, WhatFallsLiesOnIt) {
  const Ground ground = read(64, 48, {2.0f, 2.0f}, 1.0f, [](int x, int y) {
    const float u = std::abs(float(x) / 31.5f - 1.0f),
                v = std::abs(float(y) / 23.5f - 1.0f);
    return 0.3f + 0.1f * std::sin(float(x) * 0.4f) * std::cos(float(y) * 0.5f) +
           0.5f * std::pow(std::max(u, v), 4.0f);
  });
  ASSERT_TRUE(ground);
  Stage stage(ground);
  std::vector<std::string> balls, boxes;
  for (int i = 0; i < 12; ++i) {
    const PhVector3f from(-1.2f + 0.8f * float(i % 4), 1.0f,
                          -0.9f + 0.8f * float(i / 4));
    if (i % 2) {
      balls.push_back("ball" + std::to_string(i));
      stage.ball(balls.back(), 0.1f, from);
    } else {
      boxes.push_back("box" + std::to_string(i));
      stage.box(boxes.back(), 0.1f, from);
    }
  }
  // How far a ball gets into a plane that comes from as high above it: contact
  // gives way a little, in MuJoCo by design.
  Stage flat(nullptr);
  flat.snapshot.shapes.front().type = PhCollisionShapeType::Plane;
  flat.ball("ball", 0.1f, {0.0f, 1.5f, 0.0f});
  inEach([&](PhPhysicsProvider &provider) {
    auto world = provider.createWorld(flat.snapshot.world);
    ASSERT_TRUE(world);
    world->rebuild(flat.snapshot);
    float gives = 0.0f;
    for (double at = 0.0; at < 1.0; at += kFrame) {
      world->step(kFrame);
      gives = std::max(gives, 0.1f - positionOf(*world, "ball").y());
    }
    world = provider.createWorld(stage.snapshot.world);
    ASSERT_TRUE(world);
    world->rebuild(stage.snapshot);
    for (double at = 0.0; at < 3.0; at += kFrame) {
      world->step(kFrame);
      const bool settled = at > 1.0;
      for (const auto &names : {balls, boxes})
        for (const std::string &name : names) {
          const PhVector3f place = positionOf(*world, name);
          const float over = place.y() - ground->at(place.x(), place.z());
          ASSERT_LT(std::max(std::abs(place.x()), std::abs(place.z())), 2.0f)
              << name;
          // Its middle is never nearer than its side is.
          ASSERT_GT(over, 0.1f - (settled ? 0.0f : gives) - 0.01f)
              << name << " after " << at << ", a plane gives " << gives;
          if (settled)
            ASSERT_LT(over, 0.25f) << name << " after " << at;
        }
    }
  });
}

// A video as the ground: what lies on it goes up and down with it, and what is
// elsewhere does not start again.
TEST(PhantomPhysicsGroundTest, AnotherPictureTakesThePlaceOfTheFirst) {
  Stage stage(level(0.25f));
  stage.ball("ball", 0.1f, {0.3f, 0.0f, -0.4f});
  stage.ball("falling", 0.1f, {10.0f, 0.0f, 0.0f});
  const auto check = [&](PhPhysicsProvider &provider) {
    auto world = provider.createWorld(stage.snapshot.world);
    ASSERT_TRUE(world);
    world->rebuild(stage.snapshot);
    auto now = stage.snapshot;
    // Long enough for it to sleep, where bodies do.
    for (double at = 0.0; at < 4.0; at += kFrame) {
      world->syncFromScene(now);
      world->step(kFrame);
    }
    EXPECT_NEAR(positionOf(*world, "ball").y(), -0.25f + 0.1f, 0.01f);
    const float fallen = positionOf(*world, "falling").y();
    EXPECT_LT(fallen, -30.0f);
    for (int frame = 1; frame <= 60; ++frame) {
      now.shapes.front().heights = level(0.25f + 0.5f * float(frame) / 60.0f);
      world->syncFromScene(now);
      world->step(kFrame);
    }
    stepFor(*world, 4.0);
    EXPECT_NEAR(positionOf(*world, "ball").y(), 0.25f + 0.1f, 0.01f) << "up";
    // And from under it, all at once.
    now.shapes.front().heights = level(0.1f);
    world->syncFromScene(now);
    stepFor(*world, 2.0);
    const PhVector3f at = positionOf(*world, "ball");
    EXPECT_NEAR(at.y(), -0.4f + 0.1f, 0.01f) << "down";
    EXPECT_NEAR(at.x(), 0.3f, 0.02f);
    EXPECT_NEAR(at.z(), -0.4f, 0.02f);
    EXPECT_LT(positionOf(*world, "falling").y(), fallen) << "it went on";
    // A picture of another size is another world, begun from the scene.
    now.bodies[1].worldTransform.setPosition({0.3f, 0.5f, -0.4f});
    now.shapes.front().heights =
        read(5, 9, {2.0f, 2.0f}, 1.0f, [](int, int) { return 0.5f; });
    world->syncFromScene(now);
    stepFor(*world, 3.0);
    EXPECT_NEAR(positionOf(*world, "ball").y(), 0.1f, 0.01f) << "another size";
  };
  inEach(check);

  // MuJoCo's bodies sleep only where that is asked for.
  auto settings = std::make_shared<PhMujocoSettingsResource>();
  settings->setEnableFlags(settings->enableFlags() | mjENBL_SLEEP);
  stage.snapshot.world.settings = settings;
  SCOPED_TRACE("asleep");
  PhMujocoProvider mujoco;
  check(mujoco);
}

// It goes where its node goes, but not by itself, and one without a picture is
// nothing.
TEST(PhantomPhysicsGroundTest, IsNoBodyThatFalls) {
  inEach([](PhPhysicsProvider &provider) {
    for (const PhPhysicsBodyMotion motion :
         {PhPhysicsBodyMotion::Static, PhPhysicsBodyMotion::Kinematic,
          PhPhysicsBodyMotion::Dynamic})
      for (const bool given : {true, false}) {
        SCOPED_TRACE(int(motion));
        Stage stage(given ? level(0.5f) : nullptr, motion);
        stage.ball("ball", 0.1f, {0.0f, 0.5f, 0.0f});
        auto world = provider.createWorld(stage.snapshot.world);
        ASSERT_TRUE(world);
        world->rebuild(stage.snapshot);
        stepFor(*world, 1.5);
        const float height = positionOf(*world, "ball").y();
        if (given && motion != PhPhysicsBodyMotion::Dynamic)
          EXPECT_NEAR(height, 0.1f, 0.01f);
        else
          EXPECT_LT(height, -5.0f);
      }
  });
}
