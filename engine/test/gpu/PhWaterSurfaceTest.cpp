#include <PhEngine.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhGpuPoints.hpp>
#include <render/PhWaterMesh.hpp>
#include <render/PhWaterRipples.hpp>
#include <render/PhWaterWaves.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhWaterSurfaceComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// The water's own parts: what the GPU makes of waves and ripples, read back.
namespace {

using Cell = PhWaterRipples::Cell;
using Collider = PhParticleSystem::Collider;

class PhWaterSurfaceTest : public ::testing::Test {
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

bool PhWaterSurfaceTest::_engineReady = false;

bool onGpu(const std::function<bool(PhGpuCommandBuffer &)> &work) {
  auto *device = PhEngine::instance().findSubsystem<PhGpuServer>()->device();
  const auto commands = device->acquireCommandBuffer();
  return commands && work(*commands) && commands->submit(true);
}

// ── The wind's waves ─────────────────────────────────────────────────────────

PhWaterWaves::Settings sea() {
  PhWaterWaves::Settings sea;
  sea.wind = 10.0f;
  sea.reach = 100000.0f;
  sea.choppiness = 0.0f;
  return sea;
}

std::vector<PhMesh3d::Vertex> meshOf(PhWaterWaves &waves, double seconds,
                                     float side, uint32_t cells) {
  PhWaterMesh mesh;
  EXPECT_TRUE(onGpu([&](PhGpuCommandBuffer &commands) {
    // From so high that it is even.
    return waves.prepare(commands, seconds) &&
           mesh.make(commands, {side, side}, cells, {0.0f, 1e5f, 0.0f}, &waves,
                     nullptr);
  }));
  return mesh.read();
}

float deviationOf(const std::vector<PhMesh3d::Vertex> &mesh) {
  double sum = 0.0;
  for (const auto &vertex : mesh)
    sum += double(vertex.position.y()) * vertex.position.y();
  return float(std::sqrt(sum / double(mesh.size())));
}

} // namespace

// As high as JONSWAP has them: what a wind of 10 m/s makes over 100 km comes to
// 2.1 m, four times the deviation.
TEST_F(PhWaterSurfaceTest, WavesAreAsHighAsAtSea) {
  PhWaterWaves waves;
  waves.setSettings(sea());
  const auto mesh = meshOf(waves, 5.0, 300.0f, 512);
  ASSERT_EQ(mesh.size(), 513u * 513u);
  EXPECT_NEAR(4.0f * deviationOf(mesh), 2.1f, 0.35f);
  EXPECT_NEAR(deviationOf(mesh), waves.mostHeight() / 8.0f,
              0.2f * deviationOf(mesh));
}

// What floats goes by a few waves worked out here: they are the same ones.
TEST_F(PhWaterSurfaceTest, HeightAtFollowsTheMesh) {
  PhWaterWaves waves;
  waves.setSettings(sea());
  for (const double seconds : {0.0, 7.3}) {
    const auto mesh = meshOf(waves, seconds, 200.0f, 256);
    double off = 0.0, all = 0.0;
    for (size_t i = 0; i < mesh.size(); i += 97) {
      const auto &vertex = mesh[i];
      const float here =
          waves.heightAt({vertex.position.x(), vertex.position.z()}, seconds);
      off += std::pow(here - vertex.position.y(), 2.0);
      all += std::pow(vertex.position.y(), 2.0);
    }
    // Most of what there is, by its square.
    EXPECT_LT(off, 0.35 * all) << "after " << seconds;
  }
}

// They go where the wind blows, and are over again after the loop.
TEST_F(PhWaterSurfaceTest, WavesRepeatAfterTheLoop) {
  auto settings = sea();
  settings.loop = 8.0f;
  PhWaterWaves waves;
  waves.setSettings(settings);
  const auto first = meshOf(waves, 1.5, 100.0f, 64);
  const auto later = meshOf(waves, 4.0, 100.0f, 64);
  const auto again = meshOf(waves, 9.5, 100.0f, 64);
  float changed = 0.0f, off = 0.0f;
  for (size_t i = 0; i < first.size(); ++i) {
    changed = std::max(changed,
                       std::abs(later[i].position.y() - first[i].position.y()));
    off =
        std::max(off, std::abs(again[i].position.y() - first[i].position.y()));
  }
  EXPECT_GT(changed, 0.2f);
  EXPECT_LT(off, 0.01f);
}

// ── Ripples ──────────────────────────────────────────────────────────────────

namespace {

PhWaterRipples::Settings pool() {
  PhWaterRipples::Settings pool;
  pool.size = {8.0f, 8.0f};
  pool.cellSize = 0.0625f; // 128 along a side
  pool.speed = 1.5f;
  pool.settling = 0.0f;
  return pool;
}

// Goes on to so many seconds after the start, a sixtieth at a time.
void run(PhWaterRipples &ripples, int from, int to) {
  for (int i = from + 1; i <= to; ++i) {
    ripples.moveTo(i * PhWaterRipples::Step);
    ASSERT_TRUE(onGpu([&](PhGpuCommandBuffer &commands) {
      return ripples.prepare(commands, 8, nullptr);
    }));
  }
}

struct Seen {
  float most = 0.0f;  // away from still
  float sum = 0.0f;   // of the heights: more or less water
  float taken = 0.0f; // the deepest that something is in it
  bool isWhole = true;
};
Seen look(const PhWaterRipples &ripples) {
  Seen seen;
  double sum = 0.0;
  for (const Cell &cell : ripples.read()) {
    seen.isWhole = seen.isWhole && std::isfinite(cell.height);
    seen.most = std::max(seen.most, std::abs(cell.height));
    seen.taken = std::max(seen.taken, cell.taken);
    sum += cell.height;
  }
  seen.sum = float(sum);
  return seen;
}

float heightAt(const PhWaterRipples &ripples, float x, float z) {
  const auto cells = ripples.read();
  const auto &grid = ripples.grid();
  const auto &size = ripples.settings().size;
  const auto along = [](float at, float side, float cell, uint32_t count) {
    return std::min(uint32_t(std::max((at + 0.5f * side) / cell, 0.0f)),
                    count - 1);
  };
  return cells[along(z, size.y(), grid.cell.y(), grid.cells[1]) *
                   grid.cells[0] +
               along(x, size.x(), grid.cell.x(), grid.cells[0])]
      .height;
}

Collider ball(const PhVector3f &at, float radius) {
  Collider ball;
  ball.id = 1;
  ball.shape = Collider::Shape::Capsule;
  ball.size = {radius, 0.0f, 0.0f};
  ball.matrix = PhMatrix4f::Identity();
  ball.matrix(0, 3) = at.x();
  ball.matrix(1, 3) = at.y();
  ball.matrix(2, 3) = at.z();
  return ball;
}

} // namespace

// No more cells than there may be, and steps so short that no ripple passes
// over one.
TEST(PhWaterRipplesGridTest, HoldsWhatItCan) {
  auto settings = pool();
  auto grid = PhWaterRipples::gridOf(settings);
  EXPECT_EQ(grid.cells[0], 128u);
  EXPECT_FLOAT_EQ(grid.speed, settings.speed);
  settings.size = {5000.0f, 50.0f};
  grid = PhWaterRipples::gridOf(settings);
  EXPECT_EQ(grid.cells[0], PhWaterRipples::MostCells);
  EXPECT_LE(grid.cells[1], PhWaterRipples::MostCells);
  settings = pool();
  settings.cellSize = 0.01f;
  settings.speed = 50.0f;
  grid = PhWaterRipples::gridOf(settings);
  EXPECT_LT(grid.speed, settings.speed);
  EXPECT_LE(grid.speed * PhWaterRipples::Step / grid.parts,
            0.71f * grid.cell.x());
}

// A ripple comes by when it should, and no water is made or lost.
TEST_F(PhWaterSurfaceTest, RipplesGoAsFastAsSet) {
  PhWaterRipples ripples;
  ripples.setSettings(pool());
  ripples.add({{0.0f, 0.0f}, 0.25f, 0.1f});
  run(ripples, 0, 60); // 1.5 m by now
  EXPECT_LT(std::abs(heightAt(ripples, 2.4f, 0.0f)), 0.001f);
  float most = 0.0f;
  for (float x = 1.0f; x < 2.0f; x += 0.0625f)
    most = std::max(most, std::abs(heightAt(ripples, x, 0.0f)));
  EXPECT_GT(most, 0.004f);
  // All round alike.
  EXPECT_NEAR(heightAt(ripples, 1.4f, 0.0f), heightAt(ripples, 0.0f, 1.4f),
              0.002f);
  const Seen seen = look(ripples);
  EXPECT_TRUE(seen.isWhole);
  EXPECT_LT(std::abs(seen.sum), 1.0f); // of 16384 cells, metres
}

// It dies down, and is then no work.
TEST_F(PhWaterSurfaceTest, RipplesSettle) {
  auto settings = pool();
  settings.settling = 3.0f;
  PhWaterRipples ripples;
  ripples.setSettings(settings);
  EXPECT_TRUE(ripples.isCalm());
  EXPECT_EQ(ripples.shown(), nullptr);
  ripples.add({{0.0f, 0.0f}, 0.3f, 0.1f});
  run(ripples, 0, 10);
  EXPECT_FALSE(ripples.isCalm());
  EXPECT_NE(ripples.shown(), nullptr);
  const float before = look(ripples).most;
  run(ripples, 10, 120);
  EXPECT_LT(look(ripples).most, 0.1f * before);
  run(ripples, 120, 1800);
  EXPECT_TRUE(ripples.isCalm());
}

// Open edges let them out, closed ones keep them in.
TEST_F(PhWaterSurfaceTest, OpenEdgesLetRipplesOut) {
  float left[2] = {};
  for (const bool closed : {false, true}) {
    auto settings = pool();
    settings.closed = closed;
    PhWaterRipples ripples;
    ripples.setSettings(settings);
    ripples.add({{0.0f, 0.0f}, 0.4f, 0.1f});
    run(ripples, 0, 360); // 9 m: over the edge and well back
    left[closed] = look(ripples).most;
  }
  EXPECT_LT(left[0], 0.4f * left[1]);
}

// What lies in it stirs it as it comes, not while it stays.
TEST_F(PhWaterSurfaceTest, WhatGoesInStirsIt) {
  auto settings = pool();
  settings.settling = 3.0f;
  PhWaterRipples ripples;
  ripples.setSettings(settings);
  run(ripples, 0, 5);
  // Over the water it is nothing to it.
  ripples.setColliders({ball({0.0f, 0.6f, 0.0f}, 0.3f)});
  run(ripples, 5, 10);
  EXPECT_LT(look(ripples).most, 1e-4f);
  for (int i = 0; i < 20; ++i) {
    ripples.setColliders({ball({0.0f, 0.4f - 0.02f * float(i), 0.0f}, 0.3f)});
    run(ripples, 10 + i, 11 + i);
  }
  const Seen fell = look(ripples);
  EXPECT_TRUE(fell.isWhole);
  EXPECT_GT(fell.taken, 0.1f);
  EXPECT_GT(fell.most, 0.01f);
  run(ripples, 30, 600);
  EXPECT_LT(look(ripples).most, 0.15f * fell.most);
}

// Points do as well, in a space of their own.
TEST_F(PhWaterSurfaceTest, PointsStirIt) {
  auto *device = PhEngine::instance().findSubsystem<PhGpuServer>()->device();
  PhWaterRipples ripples;
  ripples.setSettings(pool());
  run(ripples, 0, 2);
  struct Packed {
    float position[3];
    uint32_t color;
    float unused = 0.0f;
  };
  static_assert(sizeof(Packed) == 20);
  std::vector<Packed> packed(64);
  for (size_t i = 0; i < packed.size(); ++i)
    packed[i] = {{0.02f * float(i % 8), 0.0f, 0.02f * float(i / 8)}, ~0u};
  const auto buffer = device->newBuffer();
  buffer->setType(PhGpuBufferType::Storage);
  buffer->setSize(uint32_t(packed.size() * sizeof(Packed)));
  ASSERT_TRUE(buffer->create());
  ASSERT_TRUE(buffer->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(packed.data()),
                  packed.size() * sizeof(Packed))));
  PhWaterRipples::Points points;
  points.buffer = buffer.get();
  points.count = uint32_t(packed.size());
  points.radius = 0.15f;
  points.toWater = PhMatrix4f::Identity();
  points.toWater(0, 3) = 1.0f;
  ripples.setPoints(points);
  run(ripples, 2, 12);
  // Those that were in it when it was first looked at stir nothing.
  EXPECT_LT(look(ripples).most, 1e-4f);
  points.toWater(0, 3) = 2.0f;
  ripples.setPoints(points);
  run(ripples, 12, 18);
  EXPECT_GT(std::abs(heightAt(ripples, 2.1f, 0.1f)), 0.003f);
  EXPECT_LT(std::abs(heightAt(ripples, -2.0f, 0.0f)), 1e-4f);
}

// Another moment before that one is as from the start.
TEST_F(PhWaterSurfaceTest, GoingBackBeginsAgain) {
  PhWaterRipples ripples;
  ripples.setSettings(pool());
  ripples.add({{0.0f, 0.0f}, 0.3f, 0.1f});
  run(ripples, 0, 20);
  EXPECT_GT(look(ripples).most, 0.001f);
  run(ripples, 0, 1);
  EXPECT_LT(look(ripples).most, 1e-5f);
}

// ── The mesh ─────────────────────────────────────────────────────────────────

// From side to side, and the closest by the camera.
TEST(PhWaterMeshTest, IsFineWhereItIsLookedAt) {
  for (const float at : {-600.0f, -100.0f, 0.0f, 333.0f, 500.0f}) {
    const auto along = PhWaterMesh::along(1000.0f, 256, at, 0.05f);
    EXPECT_NEAR(PhWaterMesh::placeOf(along, 0.0f), -500.0f, 0.5f);
    EXPECT_NEAR(PhWaterMesh::placeOf(along, 256.0f), 500.0f, 0.5f);
    float before = PhWaterMesh::placeOf(along, 0.0f), least = 1e9f;
    float where = 0.0f;
    for (int i = 1; i <= 256; ++i) {
      const float place = PhWaterMesh::placeOf(along, float(i));
      ASSERT_GT(place, before);
      if (place - before < least) {
        least = place - before;
        where = place;
      }
      before = place;
    }
    EXPECT_LT(least, 0.5f);
    EXPECT_NEAR(where, std::clamp(at, -500.0f, 500.0f), 5.0f);
  }
}

// ── In a scene ───────────────────────────────────────────────────────────────

namespace {

struct Poured {
  PhScene3d scene;
  PhNode3d *node = scene.createNode("Water");
  std::shared_ptr<PhWaterSurfaceComponent3d> water =
      std::make_shared<PhWaterSurfaceComponent3d>();

  Poured() {
    node->addComponent(water);
    water->change(&PhWaterRipples::Settings::size, PhVector2f(6.0f, 6.0f),
                  "size");
    water->change(&PhWaterWaves::Settings::wind, 0.0f, "wind");
    scene.load();
  }
  void play(int steps) {
    for (int i = 0; i < steps; ++i) {
      scene.step(1.0 / 60.0);
      scene.updateContent();
    }
  }
  const PhWaterRipples &ripples() const { return water->playback().ripples(); }
};

} // namespace

// Still until the scene runs, and again once it stops.
TEST_F(PhWaterSurfaceTest, PlaysWithTheScene) {
  Poured pool;
  pool.play(3);
  EXPECT_FALSE(pool.water->isPlaying());
  pool.water->splash({0.0f, 0.0f, 0.0f}, 0.3f, 0.1f);
  pool.play(3);
  EXPECT_TRUE(pool.ripples().isCalm()) << "nothing while it is stopped";

  pool.scene.start();
  pool.play(3);
  EXPECT_TRUE(pool.water->isPlaying());
  // On a node that is moved, turned and larger it goes by places of the world.
  pool.node->transform().setPosition({10.0f, 2.0f, 0.0f});
  pool.node->transform().setScale({2.0f, 2.0f, 2.0f});
  pool.water->splash({12.0f, 2.0f, 0.0f}, 0.3f, 0.1f);
  pool.play(2);
  EXPECT_FALSE(pool.ripples().isCalm());
  EXPECT_GT(std::abs(heightAt(pool.ripples(), 1.0f, 0.0f)), 0.01f);
  EXPECT_LT(std::abs(heightAt(pool.ripples(), -1.0f, 0.0f)), 1e-4f);
  EXPECT_NE(pool.water->status().severity, PhSeverity::Error)
      << pool.water->status().message;

  pool.scene.stop();
  EXPECT_FALSE(pool.water->isPlaying());
  EXPECT_EQ(pool.water->position(), 0.0);
}

// A finger on the picture stirs it where it is, from the side as from above.
TEST_F(PhWaterSurfaceTest, IsTouched) {
  Poured pool;
  pool.scene.start();
  pool.play(1);
  PhPictureRay3d ray;
  ray.origin = {1.0f, 5.0f, 1.0f};
  ray.direction = {0.0f, -1.0f, 0.0f};
  ray.length = 100.0f;
  const PhTouch3d touch = pool.water->touch(ray);
  EXPECT_NEAR(touch.t, 5.0f, 1e-3f);
  EXPECT_NEAR(touch.normal.y(), 1.0f, 1e-3f);
  EXPECT_NEAR(touch.uv.x(), 0.5f + 1.0f / 6.0f, 1e-3f);
  ray.origin = {4.0f, 5.0f, 1.0f};
  EXPECT_LT(pool.water->touch(ray).t, 0.0f) << "beside it";
  pool.water->setTouchable(false);
  ray.origin = {1.0f, 5.0f, 1.0f};
  EXPECT_LT(pool.water->touch(ray).t, 0.0f);
}

// The scene's own colliders go in, and those of other layers do not.
TEST_F(PhWaterSurfaceTest, CollidersOfItsLayersStirIt) {
  Poured pool;
  PhNode3d *ball = pool.scene.createNode("Ball");
  auto shape = std::make_shared<PhCollisionShapeResource>();
  shape->setShapeType(PhCollisionShapeType::Sphere);
  shape->setRadius(0.4f);
  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setShape(PhRef<PhCollisionShapeResource>(shape));
  ball->addComponent(collider);
  const auto fall = [&] {
    for (int i = 0; i < 20; ++i) {
      ball->transform().setPosition({0.0f, 0.8f - 0.05f * float(i), 0.0f});
      pool.play(1);
    }
    return look(pool.ripples()).most;
  };
  pool.scene.start();
  pool.water->setCollisionMask(2);
  EXPECT_LT(fall(), 1e-4f);
  pool.water->setCollisionMask(1);
  EXPECT_GT(fall(), 0.01f);
}
