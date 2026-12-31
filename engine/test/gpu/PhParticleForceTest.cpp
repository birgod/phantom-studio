#include <PhEngine.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhDistanceField.hpp>
#include <render/PhForceSampler.hpp>
#include <render/PhParticleSystem.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhParticleForceComponent3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhParticleForceLayerComponent.hpp>
#include <scene/composite/components/PhParticleLayerComponent.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What the forces placed in a scene do to particles, read back from the GPU
// that works it out.
namespace {

using Particle = PhParticleSystem::Particle;
using Force = PhParticleSystem::Force;
using F = PhParticleForce;
using Kind = PhParticleForceKind;
using Area = PhFalloffArea;

constexpr double kFrame = 1.0 / 60.0;
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

class PhParticleForceRender : public ::testing::Test {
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

bool PhParticleForceRender::_engineReady = false;

Eigen::Vector3f positionOf(const Particle &p) {
  return Eigen::Vector3f(p.position);
}
Eigen::Vector3f velocityOf(const Particle &p) {
  return Eigen::Vector3f(p.velocity);
}

// Many at once, all over a box, standing still.
PhParticleSettings cloud(int count, float size = 4.0f) {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = count;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Box;
  s.shapeSize = PhVector3f(size, size, size);
  s.speed = PhVector2f(0.0f, 0.0f);
  return s;
}
// One at the emitter that goes up at `speed`.
PhParticleSettings single(float speed) {
  PhParticleSettings s = cloud(1);
  s.shape = PhParticleShape::Point;
  s.spread = 0.0f;
  s.speed = PhVector2f(speed, speed);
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

Force force(Kind kind, float strength, Area area = Area::Everywhere) {
  Force made;
  made.force.kind = kind;
  made.force.strength = strength;
  made.force.area = area;
  return made;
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

std::vector<Particle> after(double seconds, const PhParticleSettings &settings,
                            const PhParticleSystem::Emitter &emitter) {
  PhParticleSystem system;
  use(system, settings);
  runTo(system, seconds, emitter);
  return system.read();
}

// How much of a force's strength there is at `world`, worked out apart from
// the shader.
float outAt(const Force &f, const Eigen::Vector3f &world) {
  const Eigen::Vector3f p =
      (f.matrix.toEigen().inverse() * world.homogeneous()).head<3>();
  const Eigen::Vector3f q = p.cwiseQuotient(f.halfSize.toEigen());
  return f.force.area == Area::Sphere ? q.norm()
         : f.force.area == Area::Linear
             ? 0.5f - 0.5f * q[int(f.force.direction)]
             : q.cwiseAbs().maxCoeff();
}
float shareAt(const Force &f, const Eigen::Vector3f &world) {
  const float out = outAt(f, world);
  const float t = std::clamp((1.0f - out) / f.force.falloff, 0.0f, 1.0f);
  const float share =
      f.force.falloffCurve.empty() ? t * t * (3.0f - 2.0f * t)
      : out > 1.0f                 ? 0.0f
                   : static_cast<float>(f.force.falloffCurve.evaluate(t));
  return f.force.outside ? 1.0f - share : share;
}

} // namespace

// What an asset can do round its emitter, one in the scene does as well.
TEST_F(PhParticleForceRender, OneAtTheEmitterDoesWhatTheAssetsOwnDoes) {
  const PhMatrix4f place =
      placedAt({0.4f, 0.7f, -0.3f},
               Eigen::Quaternionf(Eigen::AngleAxisf(
                   0.8f, Eigen::Vector3f(1.0f, 0.4f, 0.2f).normalized())));
  struct Case {
    const char *name;
    PhParticleSettings settings;
    Force force;
  };
  std::vector<Case> cases;
  PhParticleSettings own = cloud(300);
  own.attraction = 3.0f;
  cases.push_back({"attract", own, force(Kind::Attract, 3.0f)});
  own = cloud(300);
  own.vortex = 2.0f;
  cases.push_back({"vortex", own, force(Kind::Vortex, 2.0f)});
  own = cloud(300);
  own.drag = 1.5f;
  own.wind = PhVector3f(place.toEigen().block<3, 1>(0, 1) * 4.0f);
  Force wind = force(Kind::Wind, 4.0f);
  wind.force.grip = 1.5f;
  cases.push_back({"wind", own, wind});
  for (Case &each : cases) {
    PhParticleSystem::Emitter emitter;
    emitter.matrix = place;
    const auto expected = after(0.7, each.settings, emitter);
    each.force.matrix = place;
    emitter.forces = {each.force};
    const auto got = after(0.7, cloud(300), emitter);
    const auto none = after(0.7, cloud(300), {.matrix = place});
    ASSERT_EQ(got.size(), 300u) << each.name;
    ASSERT_EQ(expected.size(), 300u) << each.name;
    for (size_t i = 0; i < got.size(); ++i) {
      ASSERT_LT((positionOf(got[i]) - positionOf(expected[i])).norm(), 2e-3f)
          << each.name;
      ASSERT_GT((positionOf(got[i]) - positionOf(none[i])).norm(), 0.02f)
          << each.name;
    }
  }

  // Swirls lie in the force's own frame: here the world's.
  own = cloud(300);
  own.turbulence = 2.0f;
  own.turbulenceSize = 1.7f;
  own.turbulenceSpeed = 0.6f;
  Force swirls = force(Kind::Turbulence, 2.0f);
  swirls.force.turbulenceSize = 1.7f;
  swirls.force.turbulenceSpeed = 0.6f;
  PhParticleSystem::Emitter emitter;
  const auto expected = after(0.7, own, emitter);
  emitter.forces = {swirls};
  const auto got = after(0.7, cloud(300), emitter);
  ASSERT_EQ(got.size(), expected.size());
  for (size_t i = 0; i < got.size(); ++i)
    ASSERT_LT((positionOf(got[i]) - positionOf(expected[i])).norm(), 2e-3f);
}

// Bodies are moved by what the CPU makes of the same forces: from one frame to
// the next that has to be what the shader does.
TEST_F(PhParticleForceRender, TheCpuFindsWhatTheShaderDoes) {
  const PhMatrix4f place =
      placedAt({0.4f, 0.7f, -0.3f},
               Eigen::Quaternionf(Eigen::AngleAxisf(
                   0.8f, Eigen::Vector3f(1.0f, 0.4f, 0.2f).normalized())));
  struct Case {
    std::string name;
    std::vector<Force> forces;
  };
  std::vector<Case> cases;
  const auto one = [&](const char *name, Kind kind, Area area) -> Force & {
    Force made = force(kind, 3.0f, area);
    made.id = 1;
    made.matrix = place;
    made.halfSize = {1.5f, 1.2f, 1.8f};
    cases.push_back({name, {made}});
    return cases.back().forces[0];
  };
  one("attract", Kind::Attract, Area::Everywhere);
  one("attract in a ball", Kind::Attract, Area::Sphere);
  one("away in a box", Kind::Attract, Area::Box).force.strength = -2.0f;
  Force &stretched = one("a vortex, stretched", Kind::Vortex, Area::Sphere);
  stretched.matrix.toEigen().block<3, 1>(0, 0) *= 2.0f;
  stretched.axis = PhVector3f(Eigen::Vector3f(1.0f, 2.0f, 0.5f).normalized());
  Force &along = one("a wind along an axis", Kind::Wind, Area::Linear);
  along.force.direction = PhFalloffAxis::Z;
  along.force.grip = 5.0f;
  one("a wind outside", Kind::Wind, Area::Box).force.outside = true;
  Force &swirls = one("swirls", Kind::Turbulence, Area::Everywhere);
  swirls.force.turbulenceSize = 0.8f;
  swirls.force.turbulenceSpeed = 0.4f;
  Force &large = one("large swirls", Kind::Turbulence, Area::Sphere);
  large.force.turbulenceSize = 3.0f;
  large.force.falloff = 1.0f;
  Force &surface = one("a surface", Kind::Surface, Area::Sphere);
  surface.field = PhDistanceField::bake(
      *PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 0.6f, 2.0f));
  ASSERT_TRUE(surface.field);
  surface.force.reach = 1.0f;
  surface.metre = 1.5f;
  cases.push_back({"all at once", {}});
  for (size_t i = 0; i + 1 < cases.size(); ++i) {
    cases.back().forces.push_back(cases[i].forces[0]);
    cases.back().forces.back().id = i + 1;
  }

  constexpr double kBefore = 30.0 * kFrame;
  for (const Case &each : cases) {
    SCOPED_TRACE(each.name);
    PhParticleSystem::Emitter emitter;
    emitter.forces = each.forces;
    PhParticleSystem system;
    use(system, cloud(500));
    runTo(system, kBefore, emitter);
    const auto before = system.read();
    runTo(system, kBefore + kFrame, emitter);
    auto after = system.read();
    ASSERT_EQ(before.size(), 500u);
    ASSERT_EQ(after.size(), 500u);
    std::ranges::sort(after, {}, &Particle::number);
    const PhForceSampler sampler(each.forces, kBefore);
    float most = 0.0f;
    std::vector<float> off;
    for (const Particle &p : before) {
      const Particle &then =
          *std::ranges::lower_bound(after, p.number, {}, &Particle::number);
      ASSERT_EQ(then.number, p.number);
      const PhForceSampler::Pull pull = sampler.at(PhVector3f(positionOf(p)));
      // As the particles take it: first the air, then the push.
      Eigen::Vector3f wanted = velocityOf(p);
      if (pull.grip > 0.0f) {
        const Eigen::Vector3f air = pull.blow.toEigen() / pull.grip;
        wanted = air + (wanted - air) * std::exp(-pull.grip * float(kFrame));
      }
      wanted += pull.push.toEigen() * float(kFrame);
      const Eigen::Vector3f pulled = (wanted - velocityOf(p)) / float(kFrame);
      const Eigen::Vector3f found =
          (velocityOf(then) - velocityOf(p)) / float(kFrame);
      most = std::max(most, found.norm());
      off.push_back((found - pulled).norm());
    }
    std::ranges::sort(off);
    EXPECT_GT(most, 0.5f);
    // But for a few at an edge or in the very middle, where a rounding counts.
    EXPECT_LT(off[off.size() * 95 / 100], 1e-3f * most);
  }
}

TEST_F(PhParticleForceRender, WindsShareTheAirByTheirGrip) {
  PhParticleSystem::Emitter emitter;
  Force up = force(Kind::Wind, 6.0f), right = force(Kind::Wind, 3.0f);
  up.id = 1;
  up.force.grip = 2.0f;
  right.id = 2;
  right.force.grip = 1.0f;
  right.matrix =
      placedAt({}, Eigen::Quaternionf(Eigen::AngleAxisf(
                       -float(EIGEN_PI) / 2.0f, Eigen::Vector3f::UnitZ())));
  emitter.forces = {up, right};
  // And the asset's own, standing still.
  PhParticleSettings s = single(0.0f);
  s.drag = 1.0f;
  const float share = 1.0f - std::exp(-4.0f * 0.5f);
  auto alive = after(0.5, s, emitter);
  ASSERT_EQ(alive.size(), 1u);
  EXPECT_NEAR(alive[0].velocity[0], 3.0f / 4.0f * share, 1e-3f);
  EXPECT_NEAR(alive[0].velocity[1], 12.0f / 4.0f * share, 1e-3f);

  // One that blows at nothing brakes, however firmly.
  Force brake = force(Kind::Wind, 0.0f);
  brake.force.grip = 3.0f;
  emitter.forces = {brake};
  alive = after(0.5, single(2.0f), emitter);
  EXPECT_NEAR(alive[0].velocity[1], 2.0f * std::exp(-1.5f), 1e-3f);
  brake.force.grip = 1e4f;
  emitter.forces = {brake};
  alive = after(0.5, single(2.0f), emitter);
  EXPECT_NEAR(alive[0].velocity[1], 0.0f, 1e-3f);
}

TEST_F(PhParticleForceRender, ReachesAsFarAsItsAreaAndFadesToItsEdge) {
  const Eigen::Quaternionf turned(
      Eigen::AngleAxisf(0.7f, Eigen::Vector3f(1.0f, 2.0f, 3.0f).normalized()));
  // Up and halfway down again; the bend is on one of the samples.
  PhAnimationChannel hill;
  hill.insertKey({0.0, 0.2, PhKeyInterp::Linear});
  hill.insertKey({1.0 / 3.0, 1.0, PhKeyInterp::Linear});
  hill.insertKey({1.0, 0.4, PhKeyInterp::Linear});
  struct Reach {
    Area area;
    PhFalloffAxis direction = PhFalloffAxis::X;
    bool curved = false;
  };
  for (const auto &[area, direction, curved] :
       {Reach{Area::Sphere}, Reach{Area::Box}, Reach{Area::Linear},
        Reach{Area::Linear, PhFalloffAxis::Y},
        Reach{Area::Linear, PhFalloffAxis::Z},
        Reach{Area::Sphere, PhFalloffAxis::X, true},
        Reach{Area::Linear, PhFalloffAxis::Z, true}})
    for (const float falloff : {0.001f, 0.4f, 1.0f})
      for (const bool outside : {false, true}) {
        if (curved && falloff < 0.01f)
          continue;
        const std::string what =
            std::to_string(int(area)) + " " + std::to_string(int(direction)) +
            " " + std::to_string(falloff) + (curved ? " curved" : "") +
            (outside ? " outside" : "");
        Force f = force(Kind::Wind, 1.0f, area);
        // As good as at once: what a step leaves is what there is of it.
        f.force.grip = 1.0f;
        f.force.falloff = falloff;
        f.force.outside = outside;
        f.force.direction = direction;
        if (curved)
          f.force.falloffCurve = hill;
        f.halfSize = PhVector3f(1.0f, 1.5f, 0.6f);
        f.matrix = placedAt({0.2f, -0.1f, 0.3f}, turned);
        PhParticleSystem::Emitter emitter;
        const auto before = after(0.0, cloud(2000), emitter);
        emitter.forces = {f};
        const auto alive = after(kFrame, cloud(2000), emitter);
        ASSERT_EQ(alive.size(), 2000u);
        const Eigen::Vector3f along =
            f.matrix.toEigen().topLeftCorner<3, 3>() * Eigen::Vector3f::UnitY();
        int reached = 0, spared = 0;
        for (const Particle &p : alive) {
          // It was this far along when the step began.
          const Eigen::Vector3f at =
              positionOf(p) - velocityOf(p) * float(kFrame);
          const float share = shareAt(f, at);
          const float expected = 1.0f - std::exp(-share * float(kFrame));
          // Right at a hard edge either may be.
          if (falloff < 0.01f && share > 0.0f && share < 1.0f)
            continue;
          if (curved && std::abs(outAt(f, at) - 1.0f) < 1e-4f)
            continue;
          ASSERT_NEAR(velocityOf(p).dot(along), expected, 2e-4f) << what;
          reached += share > 0.6f;
          spared += share < 0.4f;
        }
        EXPECT_GT(reached, 5) << what;
        EXPECT_GT(spared, 5) << what;
      }
}

TEST_F(PhParticleForceRender, OnesThatComeWhereTheyEndDoSoThere) {
  Force zone = force(Kind::Kill, 0.0f, Area::Box);
  zone.halfSize = PhVector3f(1.0f, 0.25f, 1.0f);
  zone.matrix = placedAt({0.0f, 1.25f, 0.0f});
  PhParticleSystem::Emitter emitter;
  emitter.forces = {zone};
  EXPECT_EQ(after(0.45, single(2.0f), emitter).size(), 1u);
  EXPECT_TRUE(after(0.6, single(2.0f), emitter).empty());

  // Round a box: all that is left is in it.
  zone.force.outside = true;
  zone.halfSize = PhVector3f(0.5f, 0.5f, 0.5f);
  zone.matrix = PhMatrix4f::Identity();
  emitter.forces = {zone};
  const auto kept = after(0.1, cloud(4000, 2.0f), emitter);
  // An eighth of them.
  EXPECT_NEAR(double(kept.size()), 500.0, 90.0);
  for (const Particle &p : kept)
    ASSERT_LE(positionOf(p).cwiseAbs().maxCoeff(), 0.5f + 1e-4f);

  zone.force.area = Area::Everywhere;
  emitter.forces = {zone};
  EXPECT_TRUE(after(0.1, cloud(100), emitter).empty());
}

TEST_F(PhParticleForceRender, TheSamplerEndsWhatTheGpuEnds) {
  const auto cloudy = cloud(2000);
  const auto all = after(0.1, cloudy, {});
  ASSERT_EQ(all.size(), 2000u);
  for (const Area area :
       {Area::Sphere, Area::Box, Area::Linear, Area::Everywhere})
    for (const bool outside : {false, true}) {
      SCOPED_TRACE(std::to_string(int(area)) + (outside ? " outside" : ""));
      Force zone = force(Kind::Kill, 0.0f, area);
      zone.force.outside = outside;
      zone.force.falloff = 0.7f; // it has none
      zone.halfSize = PhVector3f(1.0f, 1.5f, 0.8f);
      zone.matrix =
          placedAt({0.4f, -0.2f, 0.3f}, Eigen::Quaternionf(Eigen::AngleAxisf(
                                            0.6f, Eigen::Vector3f::UnitX())));
      PhParticleSystem::Emitter emitter;
      emitter.forces = {zone};
      std::vector<uint32_t> kept;
      for (const Particle &p : after(0.1, cloudy, emitter))
        kept.push_back(p.number);
      std::ranges::sort(kept);
      const PhForceSampler sampler(emitter.forces, 0.1);
      int other = 0;
      for (const Particle &p : all) {
        const auto pull = sampler.at(PhVector3f(positionOf(p)));
        EXPECT_EQ(pull.grip, 0.0f);
        other += pull.ends == std::ranges::binary_search(kept, p.number);
      }
      // One right at the edge may be either's.
      EXPECT_LE(other, 2);
    }
}

// The same whatever the picture's rate, and played to or sought.
TEST_F(PhParticleForceRender, WhatStandsStillDoesTheSameAtAnyFrameRate) {
  PhParticleSettings s;
  s.rate = 500.0f;
  s.lifetime = PhVector2f(1.0f, 2.0f);
  s.speed = PhVector2f(1.0f, 3.0f);
  s.spread = 60.0f;
  PhParticleSystem::Emitter emitter;
  int id = 0;
  for (const Kind kind : {Kind::Attract, Kind::Vortex, Kind::Wind,
                          Kind::Turbulence, Kind::Kill}) {
    Force each = force(kind, 3.0f, Area::Sphere);
    each.id = ++id;
    each.halfSize = PhVector3f(2.0f, 2.0f, 2.0f);
    each.matrix = placedAt({0.4f * float(id), 1.0f, 0.0f});
    if (kind == Kind::Kill)
      each.halfSize = PhVector3f(0.5f, 0.5f, 0.5f);
    emitter.forces.push_back(each);
  }
  const auto play = [&](double frame) {
    PhParticleSystem system;
    use(system, s);
    for (int i = 1; i * frame < 2.5; ++i)
      runTo(system, i * frame, emitter);
    runTo(system, 2.5, emitter);
    return system.read();
  };
  const auto expected = after(2.5, s, emitter);
  ASSERT_GT(expected.size(), 200u);
  for (const double rate : {24.0, 60.0, 144.0}) {
    const auto got = play(1.0 / rate);
    ASSERT_EQ(got.size(), expected.size()) << rate;
    EXPECT_EQ(
        std::memcmp(got.data(), expected.data(), got.size() * sizeof(Particle)),
        0)
        << rate;
  }
}

// A few pictures a second are as good as many: in between it is on its way.
TEST_F(PhParticleForceRender, OneThatMovesIsOnItsWayBetweenPictures) {
  const auto play = [&](double rate) {
    PhParticleSystem system;
    use(system, cloud(300));
    PhParticleSystem::Emitter emitter;
    emitter.forces = {force(Kind::Attract, 6.0f, Area::Sphere)};
    emitter.forces[0].halfSize = PhVector3f(2.0f, 2.0f, 2.0f);
    for (int i = 0; i <= int(rate); ++i) {
      const double t = double(i) / rate;
      emitter.forces[0].matrix = placedAt({-2.0f + 4.0f * float(t), 0, 0});
      runTo(system, t, emitter);
    }
    return system.read();
  };
  const auto fine = play(60.0), coarse = play(10.0);
  ASSERT_EQ(fine.size(), 300u);
  ASSERT_EQ(coarse.size(), 300u);
  float moved = 0.0f, apart = 0.0f;
  for (size_t i = 0; i < fine.size(); ++i) {
    moved = std::max(moved, velocityOf(fine[i]).norm());
    apart += (positionOf(fine[i]) - positionOf(coarse[i])).norm() / 300.0f;
  }
  EXPECT_GT(moved, 1.0f);
  EXPECT_LT(apart, 0.01f);
}

TEST_F(PhParticleForceRender, OneSquashedToNothingLeavesThemBe) {
  PhParticleSystem system;
  use(system, single(1.0f));
  PhParticleSystem::Emitter emitter;
  Force flat = force(Kind::Attract, 5.0f);
  flat.matrix.toEigen().topLeftCorner<3, 3>().setZero();
  Force broken = force(Kind::Attract, 5.0f);
  broken.id = 1;
  broken.matrix = placedAt({kNaN, 0.0f, 0.0f});
  emitter.forces = {flat, broken};
  runTo(system, 1.0, emitter);
  const auto alive = system.read();
  ASSERT_EQ(alive.size(), 1u);
  EXPECT_NEAR(alive[0].position[1], 1.0f, 1e-4f);
}

namespace {

struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhParticleComponent3d> emitter;
  std::shared_ptr<PhParticleForceComponent3d> force;
  PhNode3d *node = nullptr;
  PhNode3d *holder = nullptr;

  explicit Stage(const PhParticleSettings &settings) {
    node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Emitter"));
    auto asset = std::make_shared<PhParticleResource>();
    asset->setSettings(settings);
    emitter = std::make_shared<PhParticleComponent3d>();
    emitter->setParticles(PhRef<PhParticleResource>(asset));
    node->addComponent(emitter);
    holder = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Force"));
    force = std::make_shared<PhParticleForceComponent3d>();
    holder->addComponent(force);
    scene.load();
  }

  // Where the one particle is, in the world.
  Eigen::Vector3f after(double seconds) {
    emitter->stop();
    scene.updateContent();
    emitter->seek(seconds);
    scene.updateContent();
    const auto alive = emitter->system().read();
    if (alive.size() != 1)
      return {-9.0f, -9.0f, -9.0f};
    const Eigen::Vector3f at = positionOf(alive[0]);
    return emitter->space() == PhParticleSpace::World
               ? at
               : Eigen::Vector3f(
                     (node->worldMatrix().toEigen() * at.homogeneous())
                         .head<3>());
  }
};

} // namespace

TEST_F(PhParticleForceRender, TheScenesForcesMoveTheEmittersOfTheirGroup) {
  Stage stage(single(0.0f));
  stage.force->change(&F::kind, Kind::Wind, "kind");
  stage.force->change(&F::strength, 1.0f, "strength");
  stage.force->change(&F::grip, 1000.0f, "grip");
  stage.force->change(&F::falloff, 0.0f, "falloff");
  stage.force->change(&F::area, Area::Everywhere, "area");
  EXPECT_NEAR(stage.after(1.0).y(), 1.0f, 0.02f);

  // Along the node's own up, whatever its scale.
  stage.holder->transform().setRotation(PhQuaternionf(Eigen::Quaternionf(
      Eigen::AngleAxisf(float(EIGEN_PI) / 2.0f, Eigen::Vector3f::UnitX()))));
  stage.holder->transform().setScale(PhVector3f(3.0f, 3.0f, 3.0f));
  EXPECT_NEAR(stage.after(1.0).z(), 1.0f, 0.02f);
  EXPECT_NEAR(stage.after(1.0).y(), 0.0f, 0.02f);
  stage.holder->transform().setRotation(PhQuaternionf::Identity());
  stage.holder->transform().setScale(PhVector3f(1.0f, 1.0f, 1.0f));

  stage.force->setGroup(2);
  EXPECT_NEAR(stage.after(1.0).y(), 1.0f, 0.02f);
  stage.emitter->setForceMask(~2u);
  EXPECT_NEAR(stage.after(1.0).y(), 0.0f, 1e-4f);
  stage.emitter->setForceMask(2u);
  EXPECT_NEAR(stage.after(1.0).y(), 1.0f, 0.02f);
  stage.force->setEnabled(false);
  EXPECT_NEAR(stage.after(1.0).y(), 0.0f, 1e-4f);
  stage.force->setEnabled(true);
  stage.holder->setActive(false);
  EXPECT_NEAR(stage.after(1.0).y(), 0.0f, 1e-4f);
  stage.holder->setActive(true);

  // Out of a sphere of 2 m it blows no more; the scale stretches that.
  stage.force->change(&F::area, Area::Sphere, "area");
  stage.force->setRadius(2.0f);
  stage.holder->transform().setPosition({0.0f, 0.0f, 3.0f});
  EXPECT_NEAR(stage.after(1.0).y(), 0.0f, 1e-4f);
  stage.holder->transform().setScale(PhVector3f(1.0f, 1.0f, 2.0f));
  EXPECT_NEAR(stage.after(1.0).y(), 1.0f, 0.02f);
  stage.force->change(&F::area, Area::Box, "area");
  stage.force->setBoxSize(PhVector3f(4.0f, 4.0f, 2.0f));
  EXPECT_NEAR(stage.after(1.0).y(), 0.0f, 1e-4f);
  stage.force->setBoxSize(PhVector3f(4.0f, 4.0f, 4.0f));
  EXPECT_NEAR(stage.after(1.0).y(), 1.0f, 0.02f);

  // From half its length before the node on, stretched as well.
  stage.force->change(&F::area, Area::Linear, "area");
  stage.force->change(&F::direction, PhFalloffAxis::Z, "direction");
  stage.force->setLength(2.0f);
  EXPECT_NEAR(stage.after(1.0).y(), 0.0f, 1e-4f);
  stage.force->setLength(4.0f);
  EXPECT_NEAR(stage.after(1.0).y(), 1.0f, 0.02f);
  stage.holder->transform().setPosition({0.0f, 0.0f, -300.0f});
  EXPECT_NEAR(stage.after(1.0).y(), 1.0f, 0.02f);
}

TEST_F(PhParticleForceRender, ItsFalloffIsSavedAsItIsSet) {
  PhAnimationChannel curve;
  curve.insertKey({0.0, 0.25, PhKeyInterp::Linear});
  curve.insertKey({0.75, 1.0});
  PhParticleForceComponent3d force, read;
  force.change(&F::area, Area::Linear, "area");
  force.change(&F::direction, PhFalloffAxis::Z, "direction");
  force.setLength(7.0f);
  force.setFalloffCurve(curve);
  EXPECT_TRUE(force.falloff().hasCurve(curve));
  auto *type = force.typeInfo();
  PhReflectionArchive::load(&read, type,
                            PhReflectionArchive::save(&force, type));
  EXPECT_EQ(read.force().area, Area::Linear);
  EXPECT_EQ(read.force().direction, PhFalloffAxis::Z);
  EXPECT_EQ(read.length(), 7.0f);
  EXPECT_TRUE(read.falloff().hasCurve(curve));
  read.setFalloffCurve({});
  EXPECT_FALSE(read.falloff().hasCurve(curve));
}

TEST_F(PhParticleForceRender, OnlyThoseInTheSceneCount) {
  Stage stage(single(0.0f)), other(single(0.0f));
  for (Stage *each : {&stage, &other}) {
    each->force->change(&F::kind, Kind::Wind, "kind");
    each->force->change(&F::area, Area::Everywhere, "area");
    each->force->change(&F::grip, 1000.0f, "grip");
    each->force->change(&F::strength, 1.0f, "strength");
  }
  EXPECT_NEAR(stage.after(1.0).y(), 1.0f, 0.02f);
  // Taken out, and into the other's.
  auto taken = stage.scene.rootNode()->takeChild(stage.holder);
  EXPECT_NEAR(stage.after(1.0).y(), 0.0f, 1e-4f);
  EXPECT_NEAR(other.after(1.0).y(), 1.0f, 0.02f);
  auto *moved = other.scene.rootNode()->addChild(std::move(taken));
  other.force->setEnabled(false);
  EXPECT_NEAR(other.after(1.0).y(), 1.0f, 0.02f);
  EXPECT_NEAR(stage.after(1.0).y(), 0.0f, 1e-4f);
  // The component by itself, and one added while the scene is there.
  const auto held = moved->detachComponent(stage.force.get());
  EXPECT_NEAR(other.after(1.0).y(), 0.0f, 1e-4f);
  stage.node->addComponent(held);
  EXPECT_NEAR(stage.after(1.0).y(), 1.0f, 0.02f);
}

TEST_F(PhParticleForceRender, IsAsStrongForThoseThatMoveWithTheirNode) {
  Stage stage(single(0.0f));
  stage.force->change(&F::area, Area::Everywhere, "area");
  stage.force->change(&F::strength, 2.0f, "strength");
  stage.holder->transform().setPosition({10.0f, 1.0f, -4.0f});
  stage.node->transform().setPosition({1.0f, 0.5f, 0.0f});
  stage.node->transform().setRotation(
      PhQuaternionf::fromEulerYXZ(PhVector3f(0.4f, 1.0f, -0.3f)));
  stage.node->transform().setScale(PhVector3f(0.5f, 2.0f, 3.0f));
  const Eigen::Vector3f world = stage.after(1.0);
  // Half of 2 m/s² for a second, and a step's half more.
  EXPECT_NEAR((world - Eigen::Vector3f(1.0f, 0.5f, 0.0f)).norm(), 1.0f, 0.03f);
  stage.emitter->setSpace(PhParticleSpace::Local);
  EXPECT_LT((stage.after(1.0) - world).norm(), 2e-3f);

  // From a node squashed flat there is no way back out: once it is not, they
  // go on.
  stage.node->transform().setScale(PhVector3f(0.0f, 0.0f, 0.0f));
  stage.after(1.0);
  stage.node->transform().setScale(PhVector3f(1.0f, 1.0f, 1.0f));
  stage.scene.updateContent();
  for (const Particle &p : stage.emitter->system().read())
    EXPECT_TRUE(positionOf(p).allFinite());
}

namespace {

// An emitter in the middle of a canvas, a metre of it 16 pixels.
struct CanvasStage {
  PhSceneComposite scene;
  PhCanvasLayerComponent *canvas = nullptr;
  std::shared_ptr<PhParticleLayerComponent> emitter;
  std::shared_ptr<PhParticleForceLayerComponent> force;
  PhLayer *canvasLayer = nullptr;
  PhLayer *layer = nullptr;
  PhLayer *holder = nullptr;

  explicit CanvasStage(const PhParticleSettings &settings) {
    canvasLayer = addCanvas(scene.rootLayer());
    canvas = canvasLayer->getComponent<PhCanvasLayerComponent>();
    layer = canvasLayer->addChild(std::make_unique<PhLayer>("Emitter"));
    auto asset = std::make_shared<PhParticleResource>();
    asset->setSettings(settings);
    emitter = std::make_shared<PhParticleLayerComponent>();
    emitter->setParticles(PhRef<PhParticleResource>(asset));
    emitter->setPixelsPerUnit(16.0f);
    layer->addComponent(emitter);
    holder = canvasLayer->addChild(std::make_unique<PhLayer>("Force"));
    force = std::make_shared<PhParticleForceLayerComponent>();
    holder->addComponent(force);
    scene.load();
  }

  static PhLayer *addCanvas(PhLayer *parent) {
    auto *made = parent->addChild(std::make_unique<PhLayer>("Canvas"));
    made->setSize({128.0f, 128.0f});
    made->addComponent(std::make_shared<PhCanvasLayerComponent>());
    return made;
  }

  // Where the one particle is on the canvas, in metres.
  Eigen::Vector3f after(double seconds) {
    emitter->stop();
    draw();
    emitter->seek(seconds);
    draw();
    const auto alive = emitter->system().read();
    return alive.size() == 1 ? positionOf(alive[0])
                             : Eigen::Vector3f(-9.0f, -9.0f, -9.0f);
  }
  void draw() {
    scene.updateContent();
    scene.beginRenderEpoch();
    int width = 0, height = 0;
    ASSERT_TRUE(canvas->renderToTexture(width, height));
  }
};

} // namespace

TEST_F(PhParticleForceRender, OnACanvasTheLayersRectIsItsArea) {
  CanvasStage stage(single(0.0f));
  // As large as it asks to be.
  EXPECT_EQ(stage.holder->size(), PhVector2f(400.0f, 400.0f));
  stage.force->change(&F::kind, Kind::Wind, "kind");
  stage.force->change(&F::strength, 1.0f, "strength");
  stage.force->change(&F::grip, 1000.0f, "grip");
  stage.force->change(&F::falloff, 0.0f, "falloff");
  stage.force->change(&F::area, Area::Box, "area");
  stage.holder->setSize({40.0f, 20.0f});
  // Where the canvas lies in the scene is nothing to what is on it.
  stage.canvasLayer->setPosition({300.0f, -200.0f});
  stage.canvasLayer->setRotation(30.0f);
  stage.canvasLayer->setScale({2.0f, 2.0f});

  // Out of the top of it, 10 pixels up, and no further than that wind took it.
  EXPECT_NEAR(stage.after(0.5).y(), 0.5f, 0.02f);
  stage.holder->setPosition({0.0f, 11.0f});
  EXPECT_NEAR(stage.after(0.5).y(), 0.0f, 1e-4f);
  stage.holder->setPosition({19.0f, 9.0f});
  EXPECT_NEAR(stage.after(0.5).y(), 0.5f, 0.02f);
  // From its left edge on.
  stage.force->change(&F::area, Area::Linear, "area");
  stage.holder->setPosition({21.0f, 0.0f});
  EXPECT_NEAR(stage.after(0.5).y(), 0.0f, 1e-4f);
  stage.holder->setPosition({19.0f, 9.0f});
  EXPECT_NEAR(stage.after(0.5).y(), 0.5f, 0.02f);
  // As far as an ellipse reaches there is none.
  stage.force->change(&F::area, Area::Sphere, "area");
  EXPECT_NEAR(stage.after(0.5).y(), 0.0f, 1e-4f);

  // Turned, it blows the way the layer's top points: to the left.
  stage.force->change(&F::area, Area::Box, "area");
  stage.holder->setPosition({0.0f, 0.0f});
  stage.holder->setRotation(90.0f);
  EXPECT_NEAR(stage.after(0.5).x(), -0.5f, 0.02f);
  EXPECT_NEAR(stage.after(0.5).y(), 0.0f, 1e-3f);
  stage.holder->setRotation(0.0f);

  // About its pivot, wherever that is.
  stage.holder->setPivot({0.0f, 0.0f});
  stage.holder->setPosition({1.0f, 1.0f});
  EXPECT_NEAR(stage.after(0.5).y(), 0.0f, 1e-4f);
  stage.holder->setPosition({-1.0f, -1.0f});
  EXPECT_NEAR(stage.after(0.5).y(), 0.5f, 0.02f);

  stage.emitter->setForceMask(0);
  EXPECT_NEAR(stage.after(0.5).y(), 0.0f, 1e-4f);
}

TEST_F(PhParticleForceRender, OnACanvasTheyAreDrawnInAndWhirledFlat) {
  CanvasStage stage(single(0.0f));
  stage.force->change(&F::area, Area::Everywhere, "area");
  stage.force->change(&F::strength, 2.0f, "strength");
  stage.holder->setPosition({48.0f, 0.0f});
  // A metre in a second, of the three there are.
  for (const auto space : {PhParticleSpace::World, PhParticleSpace::Local}) {
    stage.emitter->setSpace(space);
    const Eigen::Vector3f at = stage.after(1.0);
    EXPECT_NEAR(at.x(), 1.0f, 0.03f);
    EXPECT_NEAR(at.y(), 0.0f, 1e-3f);
  }
  // Against the clock: left of the middle that is down.
  stage.force->change(&F::kind, Kind::Vortex, "kind");
  EXPECT_LT(stage.after(0.2).y(), -0.03f);

  // One canvas has nothing to do with another.
  stage.force->change(&F::kind, Kind::Attract, "kind");
  auto *other = CanvasStage::addCanvas(stage.scene.rootLayer());
  auto *inner = CanvasStage::addCanvas(stage.canvasLayer);
  for (PhLayer *elsewhere : {other, inner}) {
    auto moved = std::make_shared<PhParticleForceLayerComponent>();
    moved->change(&F::area, Area::Everywhere, "area");
    moved->change(&F::strength, 100.0f, "strength");
    elsewhere->addChild(std::make_unique<PhLayer>("Force"))
        ->addComponent(moved);
  }
  EXPECT_NEAR(stage.after(1.0).x(), 1.0f, 0.03f);
}
