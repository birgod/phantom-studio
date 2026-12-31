#include <PhEngine.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhDistanceField.hpp>
#include <render/PhParticleSystem.hpp>
#include <render/PhVolumeSolver.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhParticleForceComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <random>
#include <thread>
#include <utility>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// Meshes as particles and smoke meet them: the field itself on the CPU, then
// what comes of it on the GPU.
namespace {

using V = Eigen::Vector3f;
using Field = std::shared_ptr<const PhDistanceField>;
using Mesh = std::shared_ptr<PhMesh3d>;
using Particle = PhParticleSystem::Particle;
using Collider = PhParticleSystem::Collider;
using Force = PhParticleSystem::Force;
using Shape = Collider::Shape;
namespace Primitive = PhPrimitiveMesh3d;

// Between its corners, as the shader has it; 100 outside of the grid.
float valueAt(const PhDistanceField &field, const V &p) {
  const V place = (p - field.origin.toEigen()) / field.cell;
  float value = 0.0f;
  std::array<uint32_t, 3> low;
  for (size_t i = 0; i < 3; ++i) {
    if (place[int(i)] < 0.0f || place[int(i)] > float(field.corners[i] - 1))
      return 100.0f;
    low[i] = std::min(uint32_t(place[int(i)]), field.corners[i] - 2);
  }
  for (uint32_t corner = 0; corner < 8; ++corner) {
    float share = 1.0f;
    std::array<uint32_t, 3> at = low;
    for (size_t i = 0; i < 3; ++i) {
      const uint32_t far = corner >> i & 1;
      const float t = place[int(i)] - float(low[i]);
      share *= far ? t : 1.0f - t;
      at[i] += far;
    }
    value +=
        share *
        field.values[at[0] + field.corners[0] *
                                 (at[1] + size_t{field.corners[1]} * at[2])];
  }
  return value;
}

Mesh moved(const Mesh &mesh, const std::function<V(const V &)> &move) {
  std::vector<PhMesh3d::Vertex> vertices(mesh->vertices().begin(),
                                         mesh->vertices().end());
  for (auto &vertex : vertices)
    vertex.position = PhVector3f(move(vertex.position.toEigen()));
  auto made = std::make_shared<PhMesh3d>(*mesh);
  made->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      uint32_t(vertices.size()));
  return made;
}

// Without the triangles whose middle `drops` says.
Mesh without(const Mesh &mesh, const std::function<bool(const V &)> &drops) {
  const auto *all =
      reinterpret_cast<const uint32_t *>(mesh->indexData().data());
  std::vector<uint32_t> kept;
  for (uint32_t i = 0; i + 2 < mesh->indexCount(); i += 3) {
    V middle = V::Zero();
    for (uint32_t k = 0; k < 3; ++k)
      middle += mesh->vertices()[all[i + k]].position.toEigen() / 3.0f;
    if (!drops(middle))
      kept.insert(kept.end(), all + i, all + i + 3);
  }
  auto made = std::make_shared<PhMesh3d>(*mesh);
  made->clearSubMeshes();
  made->setIndexData(PhByteArray(reinterpret_cast<const uint8_t *>(kept.data()),
                                 kept.size() * sizeof(uint32_t)),
                     uint32_t(kept.size()));
  return made;
}

const Eigen::Quaternionf kTurned(
    Eigen::AngleAxisf(0.7f, Eigen::Vector3f(1.0f, 2.0f, 3.0f).normalized()));

} // namespace

TEST(PhDistanceFieldTest, IsHowFarItIsFromTheMesh) {
  struct Case {
    const char *name;
    Mesh mesh;
    std::function<float(const V &)> away;
    float mesh_ = 0.0f; // how far the triangles are from what is round
  };
  const std::vector<Case> cases = {
      {"box", Primitive::makeBoxGeometry(1.0f, 0.6f, 0.3f),
       [](const V &p) {
         const V q = p.cwiseAbs() - V(0.5f, 0.3f, 0.15f);
         return q.cwiseMax(0.0f).norm() + std::min(q.maxCoeff(), 0.0f);
       }},
      {"ball", Primitive::makeSphereGeometry(0.5f, 128, 64),
       [](const V &p) { return p.norm() - 0.5f; }, 1e-3f},
      {"ring", Primitive::makeTorusGeometry(0.5f, 0.15f, 128, 64),
       [](const V &p) {
         return std::hypot(std::hypot(p.x(), p.z()) - 0.5f, p.y()) - 0.15f;
       },
       1e-3f},
  };
  std::mt19937 random(7);
  std::uniform_real_distribution<float> spread(-0.7f, 0.7f);
  for (const Case &each : cases) {
    const Field field = PhDistanceField::bake(*each.mesh);
    ASSERT_TRUE(field) << each.name;
    EXPECT_TRUE(field->isSolid) << each.name;
    float worst = 0.0f, near = 0.0f;
    int looked = 0;
    for (int i = 0; i < 20000; ++i) {
      const V p(spread(random), spread(random), spread(random));
      const float found = valueAt(*field, p);
      if (found == 100.0f)
        continue;
      ++looked;
      const float off = std::abs(found - each.away(p)) - each.mesh_;
      worst = std::max(worst, off);
      if (std::abs(each.away(p)) < 0.5f * field->cell)
        near = std::max(near, off);
    }
    EXPECT_GT(looked, 1000) << each.name;
    // Edges and middles are as sharp as the cells are.
    EXPECT_LT(worst, 0.6f * field->cell) << each.name;
    EXPECT_LT(near, 0.45f * field->cell) << each.name;
  }
}

// None of what goes through a sheet or a thin wall does so unseen.
TEST(PhDistanceFieldTest, WhatIsThinnerThanACellIsThereToo) {
  for (const float thick : {0.0f, 0.002f, 0.012f})
    for (const bool turns : {false, true}) {
      const Mesh flat = thick > 0.0f
                            ? Primitive::makeBoxGeometry(1.0f, thick, 1.0f)
                            : Primitive::makePlaneGeometry(1.0f, 1.0f);
      const auto place = [&](const V &p) -> V {
        return turns ? V(kTurned * p) : p;
      };
      const Field field = PhDistanceField::bake(*moved(flat, place));
      ASSERT_TRUE(field);
      EXPECT_EQ(field->isSolid, thick > 0.0f);
      int missed = 0, wide = 0;
      for (int x = 0; x < 60; ++x)
        for (int z = 0; z < 60; ++z) {
          const V on(-0.45f + 0.015f * float(x), 0.0f,
                     -0.45f + 0.015f * float(z));
          float least = 100.0f;
          for (int y = -100; y <= 100; ++y) {
            const float up = float(y) * 0.02f * field->cell;
            least = std::min(least, valueAt(*field, place(on + V(0, up, 0))));
          }
          missed += least > 0.0f ? 1 : 0;
          for (const float up : {1.2f, -1.2f})
            wide +=
                valueAt(*field,
                        place(on + V(0, up * (field->cell + thick), 0))) <= 0.0f
                    ? 1
                    : 0;
        }
      EXPECT_EQ(missed, 0) << thick << " " << turns;
      EXPECT_EQ(wide, 0) << thick << " " << turns;
    }
}

TEST(PhDistanceFieldTest, ABowlIsHollowAndASmallHoleIsNotSeen) {
  const Mesh ball = Primitive::makeSphereGeometry(0.5f, 64, 32);
  const Field bowl = PhDistanceField::bake(
      *without(ball, [](const V &p) { return p.y() > 0.0f; }));
  ASSERT_TRUE(bowl);
  EXPECT_FALSE(bowl->isSolid);
  EXPECT_GT(valueAt(*bowl, {0.0f, -0.2f, 0.0f}), 0.2f);

  const Field holed = PhDistanceField::bake(*without(ball, [](const V &p) {
    return (p - V(0.5f, 0.02f, 0.02f)).norm() < 0.03f;
  }));
  ASSERT_TRUE(holed);
  EXPECT_TRUE(holed->isSolid);
  for (float x = -0.45f; x < 0.46f; x += 0.01f)
    EXPECT_LT(valueAt(*holed, {x, 0.02f, 0.02f}), 0.0f) << x;
  // Nor which way round its triangles are.
  const Field inOut =
      PhDistanceField::bake(*moved(ball, [](const V &p) { return V(-p); }));
  ASSERT_TRUE(inOut);
  EXPECT_NEAR(valueAt(*inOut, V::Zero()), -0.5f, 0.02f);
}

TEST(PhDistanceFieldTest, AHullFillsWhatIsHollow) {
  const Mesh ring = Primitive::makeTorusGeometry(0.5f, 0.15f, 64, 32);
  const Field round = PhDistanceField::bake(*ring, true);
  ASSERT_TRUE(round);
  EXPECT_TRUE(round->isSolid);
  EXPECT_NEAR(valueAt(*round, V::Zero()), -0.15f, 0.01f);
  EXPECT_NEAR(valueAt(*round, {0.6f, 0.0f, 0.0f}), -0.05f, 0.01f);
  EXPECT_NEAR(valueAt(*round, {0.0f, 0.16f, 0.0f}), 0.01f, 0.01f);

  const auto box = Primitive::makeBoxGeometry(1.0f, 0.6f, 0.3f);
  const Field boxed = PhDistanceField::bake(*box, true);
  const Field plain = PhDistanceField::bake(*box);
  ASSERT_TRUE(boxed && plain);
  ASSERT_EQ(boxed->values.size(), plain->values.size());
  for (size_t i = 0; i < plain->values.size(); ++i)
    ASSERT_NEAR(boxed->values[i], plain->values[i], 1e-4f);

  // One that is flat stays what it is.
  const Field sheet =
      PhDistanceField::bake(*Primitive::makePlaneGeometry(1.0f, 1.0f), true);
  ASSERT_TRUE(sheet);
  EXPECT_FALSE(sheet->isSolid);
}

TEST(PhDistanceFieldTest, AGridFillsWhatIsInside) {
  const auto boxOf = [](float x, float y, float z) {
    PhAABB box;
    box.expand({-0.5f * x, -0.5f * y, -0.5f * z});
    box.expand({0.5f * x, 0.5f * y, 0.5f * z});
    return box;
  };
  // Boxes fill a box, row by row, floor by floor.
  const auto block =
      PhDistanceField::bake(*Primitive::makeBoxGeometry(3.0f, 2.0f, 4.0f));
  ASSERT_TRUE(block);
  auto inside = block->fill({1.0f, 1.0f, 2.0f}, boxOf(3.0f, 2.0f, 4.0f), 100);
  EXPECT_EQ(inside.wider, 1.0f);
  ASSERT_EQ(inside.places.size(), 12u);
  for (int i = 0; i < 12; ++i)
    EXPECT_LT((inside.places[size_t(i)] -
               PhVector3f(float(i % 3) - 1.0f, float(i / 6) - 0.5f,
                          float(i / 3 % 2) * 2.0f - 1.0f))
                  .norm(),
              1e-4f)
        << i;
  // One that is wider than all of it stands in the middle.
  inside = block->fill({50.0f, 1e30f, 9.0f}, boxOf(3.0f, 2.0f, 4.0f), 100);
  ASSERT_EQ(inside.places.size(), 1u);
  EXPECT_LT(inside.places[0].norm(), 1e-4f);

  // No more than there may be, in all of it, however close they were to be.
  for (const float apart : {0.1f, 0.001f, 0.0f, std::nanf("")}) {
    inside = block->fill({apart, apart, apart}, boxOf(3.0f, 2.0f, 4.0f), 1000);
    EXPECT_LE(inside.places.size(), 1000u) << apart;
    EXPECT_GT(inside.places.size(), 600u) << apart;
    EXPECT_GT(inside.wider, 1.0f) << apart;
    PhAABB reached;
    for (const PhVector3f &place : inside.places)
      reached.expand(place);
    EXPECT_GT(reached.max.x() - reached.min.x(), 2.4f) << apart;
    EXPECT_GT(reached.max.y() - reached.min.y(), 1.4f) << apart;
  }

  // Round what is round, and not in the hole of a ring.
  const auto ball = PhDistanceField::bake(*Primitive::makeSphereGeometry(1.0f));
  inside = ball->fill({0.1f, 0.1f, 0.1f}, boxOf(2.0f, 2.0f, 2.0f), 100000);
  EXPECT_NEAR(double(inside.places.size()),
              4.0 / 3.0 * std::numbers::pi * 1000.0, 200.0);
  for (const PhVector3f &place : inside.places)
    ASSERT_LT(place.norm(), 1.02f);
  const auto ring =
      PhDistanceField::bake(*Primitive::makeTorusGeometry(1.0f, 0.25f));
  inside = ring->fill({0.1f, 0.1f, 0.1f}, boxOf(2.5f, 0.5f, 2.5f), 100000);
  EXPECT_GT(inside.places.size(), 500u);
  for (const PhVector3f &place : inside.places)
    ASSERT_GT(std::hypot(place.x(), place.z()), 0.7f);

  // The same grid for a mesh that is bent, by what it was before.
  const auto wide = PhDistanceField::bake(
      *moved(Primitive::makeBoxGeometry(3.0f, 2.0f, 4.0f),
             [](const V &p) { return V(p.x() * 1.4f + 0.3f, p.y(), p.z()); }));
  inside = wide->fill({1.0f, 1.0f, 2.0f}, boxOf(3.0f, 2.0f, 4.0f), 100);
  EXPECT_EQ(inside.places.size(), 16u); // -1, 0, 1 and 2 between -1.8 and 2.4
  for (const PhVector3f &place : inside.places)
    EXPECT_NEAR(place.x(), std::round(place.x()), 1e-4f);

  EXPECT_TRUE(ball->fill({1.0f, 1.0f, 1.0f}, PhAABB(), 10).places.empty());
  EXPECT_TRUE(PhDistanceField()
                  .fill({1.0f, 1.0f, 1.0f}, boxOf(1.0f, 1.0f, 1.0f), 10)
                  .places.empty());
}

TEST(PhDistanceFieldTest, IsMadeAgainForAnotherMesh) {
  PhDistanceFieldBaker baker;
  const auto wait = [&](const std::shared_ptr<const PhMesh3d> &mesh,
                        const Field &last) {
    Field field;
    for (int i = 0; i < 1000; ++i) {
      field = baker.of(mesh);
      if (field != last)
        return field;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return Field{};
  };
  const Mesh ball = Primitive::makeSphereGeometry(0.5f);
  const Field first = wait(ball, nullptr);
  ASSERT_TRUE(first);
  EXPECT_EQ(baker.of(ball), first);
  // The last one until the next is there.
  const Mesh larger = Primitive::makeSphereGeometry(1.0f);
  EXPECT_EQ(baker.of(larger), first);
  const Field second = wait(larger, first);
  ASSERT_TRUE(second);
  EXPECT_NEAR(valueAt(*second, V::Zero()), -1.0f, 0.03f);
  EXPECT_FALSE(baker.of(nullptr));
  // One nobody waits for is let go of.
  baker.of(Primitive::makeSphereGeometry(2.0f, 512, 256));

  auto lines = std::make_shared<PhMesh3d>(*ball);
  lines->setTopology(PhMesh3d::Topology::Lines);
  EXPECT_FALSE(PhDistanceField::bake(*lines));
  EXPECT_FALSE(PhDistanceField::bake(PhMesh3d()));
}

namespace {

constexpr double kFrame = 1.0 / 60.0;

class PhMeshMeetingTest : public ::testing::Test {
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
bool PhMeshMeetingTest::_engineReady = false;

V positionOf(const Particle &p) {
  return {p.position[0], p.position[1], p.position[2]};
}

PhMatrix4f
placedAt(const V &position,
         const Eigen::Quaternionf &turn = Eigen::Quaternionf::Identity(),
         float scale = 1.0f) {
  Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
  m.topLeftCorner<3, 3>() = turn.toRotationMatrix() * scale;
  m.topRightCorner<3, 1>() = position;
  return PhMatrix4f(m);
}

Collider meeting(const Field &field, const PhMatrix4f &matrix) {
  Collider collider;
  collider.id = 1;
  collider.shape = Shape::Field;
  collider.field = field;
  collider.matrix = matrix;
  return collider;
}

// So many at once, from all over a ball round the emitter.
PhParticleSettings burst(int count) {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = count;
  s.maxParticles = count;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Sphere;
  s.shapeSize = PhVector3f(1.0f, 0.0f, 0.0f);
  s.speed = PhVector2f(0.0f, 0.0f);
  s.size = PhVector2f(0.02f, 0.02f);
  s.collision = PhParticleCollision::Bounce;
  s.collisionSize = 1.0f;
  s.friction = 0.0f;
  s.bounce = 0.0f;
  return s;
}

std::vector<Particle> play(PhParticleSystem &system,
                           const PhParticleSettings &settings, double seconds,
                           const PhParticleSystem::Emitter &emitter) {
  system.setSettings(std::make_shared<const PhParticleSettings>(settings));
  for (double at = kFrame; at < seconds + 1e-6; at += kFrame) {
    system.moveTo(at, emitter);
    do
      EXPECT_TRUE(system.prepare());
    while (system.isBehind());
  }
  return system.read();
}

} // namespace

// As the same shapes that are worked out.
TEST_F(PhMeshMeetingTest, ParticlesMeetAMeshAsTheyMeetItsShape) {
  Collider box;
  box.id = 1;
  box.shape = Shape::Box;
  box.size = PhVector3f(0.4f, 0.2f, 0.3f);
  box.matrix = placedAt({0.1f, -0.5f, 0.2f}, kTurned);
  const Collider mesh = meeting(
      PhDistanceField::bake(*Primitive::makeBoxGeometry(0.8f, 0.4f, 0.6f)),
      box.matrix);
  PhParticleSettings s = burst(2000);
  s.shapeSize = PhVector3f(0.5f, 0.0f, 0.0f);
  s.gravity = PhVector3f(0.0f, -10.0f, 0.0f);
  std::vector<std::vector<Particle>> left;
  for (const Collider &collider : {box, mesh}) {
    PhParticleSystem system;
    PhParticleSystem::Emitter emitter;
    emitter.matrix = placedAt({0.1f, 0.6f, 0.2f});
    emitter.colliders = {collider};
    left.push_back(play(system, s, 0.5, emitter));
    ASSERT_EQ(left.back().size(), 2000u);
  }
  // Slid along the same sides, but where an edge parts them.
  std::vector<float> apart;
  for (size_t i = 0; i < 2000; ++i)
    apart.push_back((positionOf(left[0][i]) - positionOf(left[1][i])).norm());
  std::ranges::sort(apart);
  EXPECT_LT(apart[1000], 2e-3f);
  EXPECT_LT(apart[1900], 0.05f);
}

TEST_F(PhMeshMeetingTest, NoneIsInARingNorThroughASheet) {
  const Field ring =
      PhDistanceField::bake(*Primitive::makeTorusGeometry(0.5f, 0.15f, 96, 48));
  PhParticleSettings s = burst(5000);
  s.attraction = 10.0f;
  s.turbulence = 5.0f;
  s.speed = PhVector2f(-8.0f, 1.0f);
  PhParticleSystem system;
  PhParticleSystem::Emitter emitter;
  emitter.colliders = {meeting(ring, placedAt(V::Zero(), kTurned))};
  for (const double seconds : {0.1, 0.5, 1.5}) {
    system.clear();
    for (const Particle &p : play(system, s, seconds, emitter)) {
      const V at = kTurned.inverse() * positionOf(p);
      ASSERT_GT(std::hypot(std::hypot(at.x(), at.z()) - 0.5f, at.y()),
                0.15f + 0.01f - 0.004f)
          << seconds;
    }
  }

  // Thrown at a sheet, from either side, at up to a third of a metre a step.
  const Field sheet =
      PhDistanceField::bake(*Primitive::makePlaneGeometry(8.0f, 8.0f));
  for (const float side : {1.0f, -1.0f})
    for (const float speed : {1.0f, 20.0f}) {
      PhParticleSettings thrown = burst(2000);
      thrown.shape = PhParticleShape::Box;
      thrown.shapeSize = PhVector3f(2.0f, 0.5f, 2.0f);
      thrown.spread = 0.3f;
      thrown.speed = PhVector2f(speed, speed);
      thrown.gravity = PhVector3f(0.0f, -10.0f * side, 0.0f);
      PhParticleSystem fast;
      PhParticleSystem::Emitter from;
      // Its up is towards the sheet.
      from.matrix = placedAt(
          {0.0f, side, 0.0f},
          Eigen::Quaternionf(Eigen::AngleAxisf(
              side > 0.0f ? std::numbers::pi_v<float> : 0.0f, V::UnitX())));
      from.colliders = {meeting(sheet, placedAt(V::Zero()))};
      int through = 0;
      for (const Particle &p : play(fast, thrown, 1.0, from))
        through += p.position[1] * side < 0.0f ? 1 : 0;
      EXPECT_EQ(through, 0) << side << " " << speed;
    }
}

TEST_F(PhMeshMeetingTest, AMovingMeshPushesThem) {
  const Field box =
      PhDistanceField::bake(*Primitive::makeBoxGeometry(1.0f, 2.0f, 2.0f));
  PhParticleSettings s = burst(500);
  s.shapeSize = PhVector3f(0.3f, 0.0f, 0.0f);
  s.friction = 1.0f;
  PhParticleSystem particles;
  particles.setSettings(std::make_shared<const PhParticleSettings>(s));
  PhParticleSystem::Emitter emitter;
  emitter.colliders = {meeting(box, placedAt({-1.5f, 0.0f, 0.0f}))};
  for (int i = 0; i <= 60; ++i) {
    emitter.colliders[0].matrix =
        placedAt({-1.5f + 3.0f * float(i) / 60.0f, 0.0f, 0.0f});
    particles.moveTo(i * kFrame, emitter);
    do
      ASSERT_TRUE(particles.prepare());
    while (particles.isBehind());
  }
  const auto alive = particles.read();
  ASSERT_EQ(alive.size(), 500u);
  for (const Particle &p : alive) {
    ASSERT_GE(p.position[0], 2.0f + 0.01f - 2e-3f);
    ASSERT_NEAR(p.velocity[0], 3.0f, 0.05f);
  }
}

TEST_F(PhMeshMeetingTest, ASurfaceDrawsThemToIt) {
  Force force;
  force.id = 1;
  force.force.kind = PhParticleForceKind::Surface;
  force.force.strength = 10.0f;
  force.force.grip = 6.0f;
  force.force.reach = 0.0f;
  force.field =
      PhDistanceField::bake(*Primitive::makeSphereGeometry(0.5f, 128, 64));
  // Half a metre round here.
  const V middle(0.2f, 0.3f, -0.1f);
  force.matrix = placedAt(middle, kTurned);
  PhParticleSettings s = burst(3000);
  s.shapeSize = PhVector3f(2.0f, 0.0f, 0.0f);
  s.collision = PhParticleCollision::None;
  PhParticleSystem::Emitter emitter;
  const auto distances = [&](double seconds) {
    PhParticleSystem system;
    std::vector<float> found;
    for (const Particle &p : play(system, s, seconds, emitter))
      found.push_back((positionOf(p) - middle).norm());
    std::ranges::sort(found);
    EXPECT_EQ(found.size(), 3000u);
    return found;
  };
  const auto before = distances(kFrame);
  emitter.forces = {force};
  auto found = distances(5.0);
  EXPECT_NEAR(found.front(), 0.5f, 5e-3f); // from within, too
  EXPECT_NEAR(found.back(), 0.5f, 5e-3f);

  // The mesh twice as large by its frame.
  emitter.forces[0].matrix = placedAt(middle, kTurned, 2.0f);
  found = distances(5.0);
  EXPECT_NEAR(found.front(), 1.0f, 1e-2f);
  EXPECT_NEAR(found.back(), 1.0f, 1e-2f);

  // Only so far from it: the rest stay.
  emitter.forces[0].matrix = placedAt(middle, kTurned);
  emitter.forces[0].force.reach = 0.3f;
  emitter.forces[0].force.falloff = 0.1f;
  found = distances(5.0);
  const auto beyond =
      std::ranges::count_if(before, [](float d) { return d > 0.81f; });
  EXPECT_GT(beyond, 1000);
  EXPECT_NEAR(
      double(std::ranges::count_if(found, [](float d) { return d > 0.75f; })),
      double(beyond), 60.0);
  EXPECT_NEAR(found[100], 0.5f, 0.31f);

  // And away from it.
  emitter.forces[0].force.strength = -1.0f;
  emitter.forces[0].force.reach = 0.0f;
  emitter.forces[0].force.grip = 0.0f;
  found = distances(1.0);
  EXPECT_GT(found.back(), before.back() + 0.4f);
  // Without its field it is not there.
  emitter.forces[0].field.reset();
  EXPECT_NEAR(distances(1.0).back(), before.back(), 1e-4f);
}

// The air is told of a mesh as of the shape it has.
TEST_F(PhMeshMeetingTest, SmokeGoesRoundAMesh) {
  Collider box;
  box.shape = Shape::Box;
  box.size = PhVector3f(0.375f, 0.25f, 0.375f);
  const Collider mesh = meeting(
      PhDistanceField::bake(*Primitive::makeBoxGeometry(0.75f, 0.5f, 0.75f)),
      PhMatrix4f::Identity());
  PhVolumeSolver::Source source;
  source.halfSize = {0.5f, 0.5f, 0.5f};
  source.velocity = {0.0f, 1.0f, 0.0f};
  source.grip = 5.0f;
  std::vector<std::vector<PhVolumeSolver::Cell>> flows;
  for (const Collider &collider : {box, mesh}) {
    PhVolumeSolver solver;
    PhVolumeSolver::Settings settings;
    settings.cellSize = 1.0f / 16.0f;
    solver.setSettings(settings);
    solver.setColliders({collider});
    solver.moveTo(1.0);
    while (solver.behind() > 0)
      if (!solver.prepare({{source}}, 16))
        GTEST_SKIP() << "no GPU that writes such 3D textures";
    flows.push_back(solver.readFlow());
  }
  ASSERT_EQ(flows[0].size(), flows[1].size());
  float fastest = 0.0f, apart = 0.0f;
  for (size_t i = 0; i < flows[0].size(); ++i)
    for (size_t k = 0; k < 3; ++k) {
      fastest = std::max(fastest, std::abs(flows[0][i][k]));
      apart = std::max(apart, std::abs(flows[0][i][k] - flows[1][i][k]));
    }
  EXPECT_GT(fastest, 0.5f);
  EXPECT_LT(apart, 0.05f * fastest);
}

namespace {

// One particle at (0, 0, 0), and what is about it in a scene.
struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhParticleComponent3d> emitter;
  PhNode3d *node = nullptr;

  explicit Stage(const PhParticleSettings &settings) {
    node = add("Emitter", V::Zero());
    auto asset = std::make_shared<PhParticleResource>();
    asset->setSettings(settings);
    emitter = std::make_shared<PhParticleComponent3d>();
    emitter->setParticles(PhRef<PhParticleResource>(asset));
    node->addComponent(emitter);
    scene.load();
  }

  PhNode3d *add(const char *name, const V &position) {
    auto *made = scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
    made->transform().setPosition(PhVector3f(position));
    return made;
  }

  V after(double seconds) {
    emitter->stop();
    scene.updateContent();
    emitter->seek(seconds);
    scene.updateContent();
    const auto alive = emitter->system().read();
    if (alive.size() != 1)
      return V::Constant(-1.0f);
    const V at = positionOf(alive[0]);
    return emitter->space() == PhParticleSpace::World
               ? at
               : V((node->worldMatrix().toEigen() * at.homogeneous())
                       .head<3>());
  }

  // Again until what is made in the background is there.
  V settled(double seconds, const std::function<bool(const V &)> &isThere) {
    V at = after(seconds);
    for (int i = 0; i < 400 && !isThere(at); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      at = after(seconds);
    }
    return at;
  }
};

PhParticleSettings single(float speed) {
  PhParticleSettings s = burst(1);
  s.shape = PhParticleShape::Point;
  s.spread = 0.0f;
  s.speed = PhVector2f(speed, speed);
  s.size = PhVector2f(0.2f, 0.2f);
  return s;
}

PhRef<PhMesh3dResource> resourceOf(const Mesh &mesh) {
  return PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(mesh));
}

} // namespace

TEST_F(PhMeshMeetingTest, TheMeshShapesOfASceneAreMet) {
  // Up at a metre a second, through the middle of a ring.
  Stage stage(single(1.0f));
  auto shape = std::make_shared<PhCollisionShapeResource>();
  shape->setMesh(resourceOf(Primitive::makeTorusGeometry(0.5f, 0.15f)));
  shape->setShapeType(PhCollisionShapeType::TriangleMesh);
  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setShape(PhRef<PhCollisionShapeResource>(shape));
  auto *ring = stage.add("Ring", {0.0f, 2.0f, 0.0f});
  ring->addComponent(collider);
  while (!shape->distanceField())
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  EXPECT_NEAR(stage.after(3.0).y(), 3.0f, 1e-3f);
  // Its hull has no hole.
  shape->setShapeType(PhCollisionShapeType::ConvexHull);
  const V at = stage.settled(3.0, [](const V &p) { return p.y() < 2.5f; });
  EXPECT_NEAR(at.y(), 2.0f - 0.15f - 0.1f, 0.01f);
  // As large as its node makes it, any way.
  ring->transform().setScale({1.0f, 4.0f, 1.5f});
  const V low = stage.settled(3.0, [](const V &p) { return p.y() < 1.5f; });
  EXPECT_NEAR(low.y(), 2.0f - 0.6f - 0.1f, 0.02f);
  ring->transform().setScale({1.0f, 1.0f, 1.0f});
  EXPECT_NEAR(stage.after(3.0).y(), 2.0f - 0.15f - 0.1f, 0.01f);
}

TEST_F(PhMeshMeetingTest, ASurfaceInASceneIsItsTargetsMesh) {
  Stage stage(single(0.0f));
  auto *ball = stage.add("Ball", {2.0f, 0.0f, 0.0f});
  ball->transform().setScale(PhVector3f(2.0f, 2.0f, 2.0f));
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(resourceOf(Primitive::makeSphereGeometry(0.5f, 64, 32)));
  ball->addComponent(mesh);
  auto force = std::make_shared<PhParticleForceComponent3d>();
  using F = PhParticleForce;
  force->change(&F::kind, PhParticleForceKind::Surface, "kind");
  force->change(&F::strength, 10.0f, "strength");
  force->change(&F::grip, 6.0f, "grip");
  force->setReach(0.0f);
  auto *holder = stage.add("Force", {0.0f, 5.0f, 0.0f});
  holder->addComponent(force);
  // Without a mesh of its own nor a target there is nothing.
  EXPECT_LT(stage.after(4.0).norm(), 1e-4f);
  force->setTarget(PhRef<PhNode3d>(ball));
  const auto isMoved = [](const V &p) { return p.x() > 0.5f; };
  V at = stage.settled(4.0, isMoved);
  EXPECT_LT((at - V(1.0f, 0.0f, 0.0f)).norm(), 0.02f) << at.transpose();

  // In the emitter's own space, as large as that is, it is the same.
  stage.node->transform().setScale(PhVector3f(2.0f, 2.0f, 2.0f));
  stage.emitter->setSpace(PhParticleSpace::Local);
  at = stage.after(4.0);
  EXPECT_LT((at - V(1.0f, 0.0f, 0.0f)).norm(), 0.02f) << at.transpose();
  const V early = stage.after(0.3);
  stage.emitter->setSpace(PhParticleSpace::World);
  EXPECT_LT((stage.after(0.3) - early).norm(), 2e-3f);

  ball->setActive(false);
  EXPECT_LT(stage.after(4.0).norm(), 1e-4f);
}
