#include <PhEngine.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhParticleSystem.hpp>
#include <render/PhWaterPlayback.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhWaterSurfaceComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// Spray, foam and bubbles: what comes where a liquid splashes, read back from
// the GPU that works it out.
namespace {

using Particle = PhParticleSystem::Particle;
using Emitter = PhParticleSystem::Emitter;
using Collider = PhParticleSystem::Collider;
using Follower = PhParticleSystem::Follower;
using Source = PhParticleSystem::Source;
using V = Eigen::Vector3f;

constexpr float kSpacing = 0.05f;

class PhParticleSplash : public ::testing::Test {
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

bool PhParticleSplash::_engineReady = false;

V positionOf(const Particle &p) { return V(p.position); }
V velocityOf(const Particle &p) { return V(p.velocity); }

// As many as fill the box they all come in at once.
PhParticleSettings poured(const PhVector3f &box) {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = s.maxParticles = static_cast<int>(
      std::lround(box.x() * box.y() * box.z() / std::pow(kSpacing, 3.0f)));
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Box;
  s.shapeSize = box;
  s.speed = PhVector2f(0.0f, 0.0f);
  s.gravity = PhVector3f(0.0f, -9.8f, 0.0f);
  s.size = PhVector2f(kSpacing, kSpacing);
  s.collision = PhParticleCollision::Bounce;
  s.bounce = 0.0f;
  s.friction = 0.0f;
  s.matter = PhParticleMatter::Liquid;
  s.liquidSpacing = kSpacing;
  return s;
}

PhParticleSettings foam(float rate) {
  PhParticleSettings s;
  s.rate = rate;
  s.maxParticles = 20000;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.speed = PhVector2f(0.0f, 0.0f);
  s.gravity = PhVector3f(0.0f, -9.8f, 0.0f);
  s.size = PhVector2f(0.01f, 0.01f);
  s.collision = PhParticleCollision::Bounce;
  s.bounce = 0.0f;
  return s;
}

Collider wall(uint64_t id, const V &at, const V &inwards) {
  Collider plane;
  plane.id = id;
  Eigen::Affine3f place = Eigen::Affine3f::Identity();
  place.translate(at);
  place.rotate(Eigen::Quaternionf::FromTwoVectors(V::UnitY(), inwards));
  plane.matrix = PhMatrix4f(Eigen::Matrix4f(place.matrix()));
  return plane;
}

// Open above, its floor at 0.
std::vector<Collider> tank(float wide, float deep) {
  return {wall(1, V::Zero(), V::UnitY()),
          wall(2, V(-0.5f * wide, 0, 0), V::UnitX()),
          wall(3, V(0.5f * wide, 0, 0), -V::UnitX()),
          wall(4, V(0, 0, -0.5f * deep), V::UnitZ()),
          wall(5, V(0, 0, 0.5f * deep), -V::UnitZ())};
}

// A column at one end of a tank that is let go, and a pool that fills it and
// has nothing to do.
struct Water {
  PhParticleSettings settings;
  Emitter emitter;
};
Water waterOf(const PhVector3f &box, float wide, float from) {
  Water water{poured(box), {}};
  water.emitter.loop = false;
  water.emitter.matrix = PhMatrix4f(Eigen::Matrix4f(
      Eigen::Affine3f(Eigen::Translation3f(from, 0.5f * box.y(), 0.0f))
          .matrix()));
  water.emitter.colliders = tank(wide, box.z());
  return water;
}
Water column() { return waterOf({0.5f, 1.0f, 0.5f}, 1.5f, -0.5f); }
Water pool() { return waterOf({0.8f, 0.5f, 0.8f}, 0.8f, 0.0f); }

struct Both {
  PhParticleSystem liquid, splashed;
  Water water;
  Follower as;

  Both(Water of, const PhParticleSettings &settings, float from)
      : water(std::move(of)) {
    liquid.setSettings(
        std::make_shared<const PhParticleSettings>(water.settings));
    splashed.setSettings(std::make_shared<const PhParticleSettings>(settings));
    as.system = &splashed;
    as.event = PhParticleEvent::Splash;
    as.splashFrom = from;
    as.emitter.colliders = water.emitter.colliders;
  }
  void to(double seconds) {
    do {
      liquid.moveTo(seconds, water.emitter, {as});
      ASSERT_TRUE(liquid.prepare());
    } while (liquid.isBehind());
  }
};

// How near the nearest of the liquid is.
float nearestTo(const V &at, const std::vector<Particle> &liquid) {
  float nearest = 1e9f;
  for (const Particle &p : liquid)
    nearest = std::min(nearest, (positionOf(p) - at).norm());
  return nearest;
}

} // namespace

TEST_F(PhParticleSplash, ComesWhereALiquidIsWhippedUpAndNotWhereItLies) {
  Both still(pool(), foam(100.0f), 0.5f);
  still.to(3.0);
  const size_t atFirst = still.splashed.read().size();
  still.to(6.0);
  EXPECT_EQ(still.splashed.read().size(), atFirst) << "it lies still by then";

  Both falls(column(), foam(100.0f), 0.5f);
  falls.to(0.1);
  EXPECT_LT(falls.splashed.read().size(), 100u) << "all of it falls as one";
  falls.to(1.5);
  const auto born = falls.splashed.read();
  EXPECT_GT(born.size(), 500u);
  EXPECT_LT(born.size(), 20000u);

  // The harder it is to whip up, the fewer come.
  Both heavy(column(), foam(100.0f), 1.5f);
  heavy.to(1.5);
  const size_t few = heavy.splashed.read().size();
  EXPECT_GT(few, 0u);
  EXPECT_LT(few, born.size() / 2);
}

TEST_F(PhParticleSplash, ComesToLieOnTheLiquidAndGoesWithIt) {
  Both falls(column(), foam(100.0f), 0.5f);
  falls.to(8.0);
  const auto liquid = falls.liquid.read();
  const auto born = falls.splashed.read();
  ASSERT_GT(born.size(), 500u);
  float top = 0.0f;
  {
    std::vector<float> heights;
    for (const Particle &p : liquid)
      heights.push_back(p.position[1]);
    std::ranges::sort(heights);
    top = heights[heights.size() * 95 / 100];
  }
  size_t on = 0, fast = 0;
  std::set<std::pair<int, int>> places;
  for (const Particle &p : born) {
    on += std::abs(p.position[1] - top) < 2.0f * kSpacing;
    fast += velocityOf(p).norm() > 1.0f;
    places.emplace(int(std::floor(p.position[0] / kSpacing)),
                   int(std::floor(p.position[2] / kSpacing)));
  }
  EXPECT_GT(float(on), 0.9f * float(born.size()))
      << "neither sunk nor above it, which ends at " << top;
  EXPECT_LT(float(fast), 0.02f * float(born.size()));
  EXPECT_GT(places.size(), 100u) << "of 300: not washed into the corners";
}

TEST_F(PhParticleSplash, FliesAsAnythingDoesInTheAir) {
  PhParticleSettings settings = foam(1500.0f);
  settings.speed = PhVector2f(3.0f, 4.0f);
  settings.spread = 30.0f;
  Both falls(column(), settings, 0.5f);
  falls.to(0.7);
  std::map<uint32_t, Particle> before;
  for (const Particle &p : falls.splashed.read())
    before[p.number] = p;
  const auto liquid = falls.liquid.read();
  falls.to(0.7 + 1.0 / 60.0);
  const auto next = falls.liquid.read();
  // Neither near the liquid nor at a wall.
  const auto flies = [](const Particle &p, const std::vector<Particle> &all) {
    return nearestTo(positionOf(p), all) > 4.0f * kSpacing &&
           std::abs(p.position[0]) < 0.7f && std::abs(p.position[2]) < 0.2f;
  };
  size_t flying = 0;
  for (const Particle &p : falls.splashed.read()) {
    const auto was = before.find(p.number);
    if (was == before.end() || !flies(was->second, liquid) || !flies(p, next))
      continue;
    ++flying;
    EXPECT_NEAR(p.velocity[1] - was->second.velocity[1], -9.8f / 60.0f, 1e-3f);
  }
  EXPECT_GT(flying, 50u);
}

TEST_F(PhParticleSplash, IsTheSamePlayedToAndSought) {
  Both played(column(), foam(100.0f), 0.5f),
      sought(column(), foam(100.0f), 0.5f);
  for (int frame = 1; frame <= 36; ++frame)
    played.to(frame / 30.0);
  sought.to(1.2);
  const auto a = played.splashed.read(), b = sought.splashed.read();
  ASSERT_GT(a.size(), 100u);
  ASSERT_EQ(a.size(), b.size());
  EXPECT_EQ(std::memcmp(a.data(), b.data(), a.size() * sizeof(Particle)), 0);
}

// The space they move in may be another than the liquid's.
TEST_F(PhParticleSplash, FloatsInASpaceOfItsOwn) {
  Both falls(column(), foam(100.0f), 0.5f);
  const Eigen::Affine3f moved = Eigen::Translation3f(3.0f, 1.0f, 0.0f) *
                                Eigen::AngleAxisf(0.7f, V::UnitY()) *
                                Eigen::Scaling(1.0f);
  falls.as.emitter.sourceMatrix = PhMatrix4f(Eigen::Matrix4f(moved.matrix()));
  for (Collider &each : falls.as.emitter.colliders)
    each.matrix =
        PhMatrix4f(Eigen::Matrix4f(moved.matrix() * each.matrix.toEigen()));
  falls.to(6.0);
  const auto liquid = falls.liquid.read();
  const auto born = falls.splashed.read();
  ASSERT_GT(born.size(), 500u);
  size_t near = 0;
  for (const Particle &p : born)
    near +=
        nearestTo(moved.inverse() * positionOf(p), liquid) < 2.0f * kSpacing;
  EXPECT_GT(float(near), 0.95f * float(born.size()));
}

// ── Off a water surface ──────────────────────────────────────────────────────

namespace {

struct Lake {
  PhWaterPlayback water;
  PhWaterRipples::Settings ripples;
  PhParticleSystem splashed;
  Emitter emitter;
  Source source;
  int frame = 0;

  explicit Lake(const PhVector2f &size, float rate = 3000.0f) {
    ripples.size = size;
    ripples.cellSize = 0.05f;
    splashed.setSettings(
        std::make_shared<const PhParticleSettings>(foam(rate)));
    source.kind = Source::Kind::Water;
    source.water.size = size;
    source.water.splashFrom = 0.5f;
    source.water.waves = &water.waves();
    source.water.ripples = &water.ripples();
    const auto cells = PhWaterChurn::cellsOf(size);
    emitter.places = source.water.count = cells[0] * cells[1];
    water.play();
  }
  // A frame, with a ball that large in it there.
  void step(float height = 100.0f, float radius = 0.3f) {
    ++frame;
    PhWaterPlayback::Around around;
    Collider ball;
    ball.id = 1;
    ball.shape = Collider::Shape::Capsule;
    ball.size = {radius, 0.0f, 0.0f};
    ball.matrix(1, 3) = height;
    around.colliders = {ball};
    water.churn();
    water.advance(1.0 / 60.0);
    water.prepare(ripples, std::move(around));
    source.water.places = water.churn().places();
    source.water.stirred = water.churn().stirred();
    splashed.moveTo(frame / 60.0, emitter);
    ASSERT_TRUE(splashed.prepare(source));
    // A frame at a time, as where they are shown: hundreds that wait for a GPU
    // in software take all the memory there is to bind things with.
    auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
    ASSERT_TRUE(gpu && gpu->device());
    const auto commands = gpu->device()->acquireCommandBuffer();
    ASSERT_TRUE(commands && commands->submit(true));
  }
};

} // namespace

TEST_F(PhParticleSplash, ComesWhereSomethingFallsInTheWater) {
  Lake lake({4.0f, 4.0f});
  for (int i = 0; i < 10; ++i)
    lake.step(1.0f);
  EXPECT_EQ(lake.splashed.read().size(), 0u) << "nothing is in it yet";
  // At 4 metres a second, down to where it is all under.
  for (float y = 0.4f; y > -0.4f; y -= 4.0f / 60.0f)
    lake.step(y);
  const auto born = lake.splashed.read();
  EXPECT_GT(born.size(), 50u);
  for (const Particle &p : born)
    EXPECT_LT(std::hypot(p.position[0], p.position[2]), 0.8f);
  for (int i = 0; i < 180; ++i)
    lake.step(-0.4f);
  const auto later = lake.splashed.read();
  ASSERT_GE(later.size(), born.size());
  size_t on = 0;
  for (const Particle &p : later)
    on += std::abs(p.position[1]) < 0.06f;
  EXPECT_GT(float(on), 0.95f * float(later.size())) << "it lies on the water";
}

TEST_F(PhParticleSplash, DoesNotComeOfWhatIsLoweredIn) {
  Lake lake({4.0f, 4.0f});
  for (float y = 0.4f; y > -0.4f; y -= 0.2f / 60.0f)
    lake.step(y);
  EXPECT_EQ(lake.splashed.read().size(), 0u);
}

TEST_F(PhParticleSplash, ComesOfWavesThatBreak) {
  const auto bornAt = [](float wind) {
    Lake lake({30.0f, 30.0f}, 100.0f);
    PhWaterWaves::Settings waves;
    waves.wind = wind;
    lake.water.setWaves(waves);
    for (int i = 0; i < 60; ++i)
      lake.step();
    return lake.splashed.read();
  };
  EXPECT_EQ(bornAt(2.0f).size(), 0u);
  const auto gale = bornAt(16.0f);
  EXPECT_GT(gale.size(), 100u);
  for (const Particle &p : gale)
    EXPECT_LT(std::abs(p.position[1]), 8.0f);
}

TEST_F(PhParticleSplash, IsTheSameOffTheSameWater) {
  const auto played = [] {
    Lake lake({3.0f, 2.0f});
    for (float y = 0.4f; y > -0.3f; y -= 3.0f / 60.0f)
      lake.step(y);
    for (int i = 0; i < 20; ++i)
      lake.step(-0.3f);
    return lake.splashed.read();
  };
  const auto a = played(), b = played();
  ASSERT_GT(a.size(), 50u);
  ASSERT_EQ(a.size(), b.size());
  EXPECT_EQ(std::memcmp(a.data(), b.data(), a.size() * sizeof(Particle)), 0);
}

// In a scene, wherever the two nodes are, and it says why none come.
TEST_F(PhParticleSplash, ASceneHasThemComeOfItsWater) {
  PhScene3d scene;
  const auto add = [&](const char *name, const PhVector3f &at, auto component) {
    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
    node->transform().setPosition(at);
    node->addComponent(component);
    return component;
  };
  auto asset = std::make_shared<PhParticleResource>();
  asset->setSettings(foam(20000.0f));
  // Before the water in the scene as after it.
  auto spray = add("Spray", {0.0f, 9.0f, 0.0f},
                   std::make_shared<PhParticleComponent3d>());
  auto water = add("Water", {2.0f, 1.0f, 0.0f},
                   std::make_shared<PhWaterSurfaceComponent3d>());
  water->change(&PhWaterSurfaceComponent3d::Ripples::size,
                PhVector2f(4.0f, 4.0f), "size");
  water->change(&PhWaterSurfaceComponent3d::Waves::wind, 0.0f, "wind");
  spray->setParticles(PhRef<PhParticleResource>(asset));
  spray->setSource(PhRef<PhNode3d>(water->node()));
  scene.load();
  double now = 0.0;
  const auto run = [&](double seconds) {
    for (const double end = now + seconds; now < end - 1e-6;)
      scene.advanceContent(now += 1.0 / 60.0);
  };
  scene.advanceContent(0.0);
  spray->play();
  run(0.1);
  EXPECT_EQ(spray->system().read().size(), 0u);
  EXPECT_EQ(spray->status().severity, PhSeverity::Info)
      << spray->status().message;

  water->play();
  run(0.2);
  EXPECT_EQ(spray->system().read().size(), 0u);
  EXPECT_EQ(spray->status().severity, PhSeverity::Ok)
      << spray->status().message;
  water->splash({2.5f, 1.0f, 0.5f}, 0.3f, 0.2f);
  run(1.0);
  const auto born = spray->system().read();
  EXPECT_GT(born.size(), 100u);
  for (const Particle &p : born) {
    EXPECT_LT(std::hypot(p.position[0] - 2.5f, p.position[2] - 0.5f), 1.0f);
    EXPECT_NEAR(p.position[1], 1.0f, 0.3f);
  }

  PhParticleSettings none = foam(0.0f);
  asset->setSettings(none);
  run(0.1);
  EXPECT_EQ(spray->status().severity, PhSeverity::Warning);
}
