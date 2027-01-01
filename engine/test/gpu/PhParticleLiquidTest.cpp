#include <PhEngine.hpp>
#include <render/PhParticleSystem.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// Particles that are a liquid, read back from the GPU that works it out.
namespace {

using Particle = PhParticleSystem::Particle;
using Emitter = PhParticleSystem::Emitter;
using Collider = PhParticleSystem::Collider;

constexpr double kFrame = 1.0 / 60.0;
constexpr float kSpacing = 0.05f;

class PhParticleLiquid : public ::testing::Test {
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

bool PhParticleLiquid::_engineReady = false;

Eigen::Vector3f positionOf(const Particle &p) {
  return Eigen::Vector3f(p.position);
}
Eigen::Vector3f velocityOf(const Particle &p) {
  return Eigen::Vector3f(p.velocity);
}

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

Collider wall(uint64_t id, const Eigen::Vector3f &at,
              const Eigen::Vector3f &inwards) {
  Collider plane;
  plane.id = id;
  Eigen::Affine3f place = Eigen::Affine3f::Identity();
  place.translate(at);
  place.rotate(
      Eigen::Quaternionf::FromTwoVectors(Eigen::Vector3f::UnitY(), inwards));
  plane.matrix = PhMatrix4f(Eigen::Matrix4f(place.matrix()));
  return plane;
}

// Open above, its floor at 0.
std::vector<Collider> tank(float wide, float deep) {
  using V = Eigen::Vector3f;
  return {wall(1, V::Zero(), V::UnitY()),
          wall(2, V(-0.5f * wide, 0, 0), V::UnitX()),
          wall(3, V(0.5f * wide, 0, 0), -V::UnitX()),
          wall(4, V(0, 0, -0.5f * deep), V::UnitZ()),
          wall(5, V(0, 0, 0.5f * deep), -V::UnitZ())};
}

PhMatrix4f placedAt(float x, float y, float z) {
  return PhMatrix4f(
      Eigen::Matrix4f(Eigen::Affine3f(Eigen::Translation3f(x, y, z)).matrix()));
}

void runTo(PhParticleSystem &system, double seconds, const Emitter &emitter) {
  system.moveTo(seconds, emitter);
  do
    ASSERT_TRUE(system.prepare());
  while (system.isBehind());
}

std::vector<Particle> after(double seconds, const PhParticleSettings &settings,
                            const Emitter &emitter = {}) {
  PhParticleSystem system;
  system.setSettings(std::make_shared<const PhParticleSettings>(settings));
  runTo(system, seconds, emitter);
  return system.read();
}

struct Shape {
  Eigen::Vector3f middle = Eigen::Vector3f::Zero();
  Eigen::Vector3f pace = Eigen::Vector3f::Zero(); // of the middle
  float speed = 0.0f; // of each beside that, on the average
};

Shape shapeOf(const std::vector<Particle> &alive) {
  Shape shape;
  const float each = 1.0f / float(std::max<size_t>(alive.size(), 1));
  for (const Particle &p : alive) {
    shape.middle += positionOf(p) * each;
    shape.pace += velocityOf(p) * each;
  }
  for (const Particle &p : alive)
    shape.speed += (velocityOf(p) - shape.pace).norm() * each;
  return shape;
}

float nearestOf(const std::vector<Particle> &alive) {
  float nearest = std::numeric_limits<float>::max();
  for (size_t i = 0; i < alive.size(); ++i)
    for (size_t j = 0; j < i; ++j)
      nearest = std::min(nearest,
                         (positionOf(alive[i]) - positionOf(alive[j])).norm());
  return nearest;
}

// How high it stands where x is from `from` to `to`, but for a few drops.
float levelOf(const std::vector<Particle> &alive, float from, float to) {
  std::vector<float> heights;
  for (const Particle &p : alive)
    if (p.position[0] >= from && p.position[0] < to)
      heights.push_back(p.position[1]);
  if (heights.empty())
    return 0.0f;
  std::sort(heights.begin(), heights.end());
  return heights[heights.size() * 95 / 100];
}

} // namespace

// A column let go at one end of a tank comes to lie level in all of it, as
// deep as that many have to be, whatever a metre is where they are.
TEST_F(PhParticleLiquid, FindsItsLevel) {
  for (const float metres : {1.0f, 2.0f}) {
    PhParticleSettings s = poured({0.5f, 1.0f, 0.5f});
    s.size = s.size * (1.0f / metres);
    s.shapeSize = s.shapeSize * (1.0f / metres);
    s.gravity = s.gravity * (1.0f / metres);
    s.liquidSpacing /= metres;
    s.viscosity = 5.0f;
    Emitter emitter;
    emitter.loop = false;
    emitter.metres = emitter.unit = metres;
    emitter.matrix = placedAt(-0.5f / metres, 0.5f / metres, 0.0f);
    emitter.colliders = tank(1.5f, 0.5f);
    for (Collider &each : emitter.colliders)
      each.matrix = PhMatrix4f(Eigen::Matrix4f(
          Eigen::Affine3f(Eigen::Scaling(1.0f / metres)).matrix() *
          each.matrix.toEigen()));
    auto alive = after(14.0, s, emitter);
    ASSERT_EQ(alive.size(), size_t(s.burst));
    for (Particle &p : alive)
      for (float &x : p.position)
        x *= metres;
    const float left = levelOf(alive, -0.75f, -0.25f);
    const float right = levelOf(alive, 0.25f, 0.75f);
    EXPECT_NEAR(left, right, 0.03f) << metres;
    // A third of a metre.
    const Shape shape = shapeOf(alive);
    EXPECT_NEAR(shape.middle.y(), 1.0f / 6.0f, 0.015f) << metres;
    EXPECT_NEAR(shape.middle.x(), 0.0f, 0.02f) << metres;
    EXPECT_LT(shape.speed, 0.1f) << metres;
    EXPECT_GT(nearestOf(alive), 0.3f * kSpacing) << metres;
    for (const Particle &p : alive) {
      ASSERT_GT(p.position[1], 0.0f);
      ASSERT_LT(std::abs(p.position[0]), 0.75f);
      ASSERT_LT(std::abs(p.position[2]), 0.25f);
    }
    // Without being one they all lie on the floor.
    s.matter = PhParticleMatter::None;
    EXPECT_LT(shapeOf(after(14.0, s, emitter)).middle.y() * metres, 0.05f);
  }
}

// Forty deep, which falls in one of the usual steps a fifth of what is between
// two: it must not fall into itself.
TEST_F(PhParticleLiquid, AFineOneIsNoLessDeep) {
  const float spacing = 0.0125f;
  PhParticleSettings s = poured({0.1875f, 0.5f, 0.1875f});
  s.liquidSpacing = spacing;
  s.size = PhVector2f(spacing, spacing);
  s.burst = s.maxParticles = 15 * 15 * 40;
  Emitter emitter;
  emitter.loop = false;
  emitter.matrix = placedAt(0.0f, 0.25f, 0.0f);
  emitter.colliders = tank(0.1875f, 0.1875f);
  const Shape shape = shapeOf(after(2.0, s, emitter));
  EXPECT_GT(shape.middle.y(), 0.8f * 0.25f);
  EXPECT_LT(shape.middle.y(), 1.05f * 0.25f);
  EXPECT_LT(shape.speed, 0.1f);
}

// What they do to one another moves none of it as a whole.
TEST_F(PhParticleLiquid, FallsAsAnythingFalls) {
  PhParticleSettings s = poured({0.6f, 0.2f, 0.2f});
  s.collision = PhParticleCollision::None;
  s.viscosity = 5.0f;
  s.surfaceTension = 10.0f;
  s.speed = PhVector2f(1.0f, 1.0f);
  const Shape shape = shapeOf(after(1.0, s));
  EXPECT_NEAR(shape.pace.y(), 1.0f - 9.8f, 0.02f);
  EXPECT_NEAR(shape.pace.x(), 0.0f, 0.02f);
  EXPECT_NEAR(shape.middle.y(), 1.0f - 4.9f, 0.1f);
}

TEST_F(PhParticleLiquid, ManyBornInOnePlaceComeApartWithoutABang) {
  PhParticleSettings s = poured({0.4f, 0.4f, 0.4f});
  s.gravity = PhVector3f(0.0f, 0.0f, 0.0f);
  s.shape = PhParticleShape::Point;
  const auto alive = after(0.5, s);
  EXPECT_GT(nearestOf(alive), 0.4f * kSpacing);
  for (const Particle &p : alive)
    ASSERT_LT(velocityOf(p).norm(), 3.0f);
  // Nor are far more than can be looked at one by one thrown to one side.
  s.shape = PhParticleShape::Line;
  s.shapeSize = PhVector3f(1e-4f, 0.0f, 0.0f);
  s.burst = s.maxParticles = 5000;
  const Shape shape = shapeOf(after(0.5, s));
  EXPECT_LT(shape.middle.norm(), 0.05f);
  EXPECT_LT(shape.pace.norm(), 0.1f);
}

TEST_F(PhParticleLiquid, IsAsThickAsItsViscosity) {
  PhParticleSettings s = poured({0.4f, 0.4f, 0.4f});
  s.gravity = PhVector3f(0.0f, 0.0f, 0.0f);
  s.spread = 180.0f;
  s.speed = PhVector2f(0.5f, 1.0f);
  s.viscosity = 0.0f;
  const float thin = shapeOf(after(0.3, s)).speed;
  s.viscosity = 5.0f;
  const float thicker = shapeOf(after(0.3, s)).speed;
  s.viscosity = 50.0f;
  const float thick = shapeOf(after(0.3, s)).speed;
  EXPECT_LT(thicker, 0.9f * thin);
  EXPECT_LT(thick, 0.7f * thicker);
}

TEST_F(PhParticleLiquid, SurfaceTensionGathersIt) {
  PhParticleSettings s = poured({1.0f, 0.2f, 0.2f});
  s.gravity = PhVector3f(0.0f, 0.0f, 0.0f);
  const auto length = [](const std::vector<Particle> &alive) {
    float sum = 0.0f;
    for (const Particle &p : alive)
      sum += std::abs(p.position[0]);
    return sum / float(alive.size());
  };
  const float loose = length(after(1.5, s));
  s.surfaceTension = 20.0f;
  s.viscosity = 5.0f;
  EXPECT_LT(length(after(1.5, s)), 0.9f * loose);
}

// A wall that comes in drives it before it, and it stands the higher.
TEST_F(PhParticleLiquid, IsPushedByWhatMoves) {
  const PhParticleSettings s = poured({1.0f, 0.2f, 0.5f});
  Emitter emitter;
  emitter.loop = false;
  emitter.matrix = placedAt(0.0f, 0.1f, 0.0f);
  emitter.colliders = tank(1.0f, 0.5f);
  PhParticleSystem system;
  system.setSettings(std::make_shared<const PhParticleSettings>(s));
  for (int i = 1; i <= 300; ++i) {
    const double t = i * kFrame;
    const float at = 0.5f - 0.5f * float(std::clamp((t - 1.0) / 2.0, 0.0, 1.0));
    emitter.colliders[2] = wall(3, {at, 0.0f, 0.0f}, -Eigen::Vector3f::UnitX());
    runTo(system, t, emitter);
    if (i % 60 == 0)
      for (const Particle &p : system.read())
        ASSERT_LT(p.position[0], at) << t;
  }
  // Half as wide.
  EXPECT_NEAR(shapeOf(system.read()).middle.y(), 0.2f, 0.02f);
}

// Whatever is born and dies meanwhile, and however the frames fall.
TEST_F(PhParticleLiquid, AMomentSoughtIsTheMomentPlayedTo) {
  for (const float spacing : {0.1f, 0.03f}) {
    PhParticleSettings s = poured({0.3f, 0.3f, 0.3f});
    s.liquidSpacing = spacing;
    s.burst = 100;
    s.rate = 700.0f;
    s.maxParticles = 1500;
    // None that dies has moved another before the moment sought began.
    s.lifetime = PhVector2f(0.5f, 2.5f);
    s.surfaceTension = 5.0f;
    Emitter emitter;
    emitter.matrix = placedAt(0.0f, 0.5f, 0.0f);
    emitter.colliders = tank(0.8f, 0.5f);
    const auto sought = after(2.0, s, emitter);
    PhParticleSystem played;
    played.setSettings(std::make_shared<const PhParticleSettings>(s));
    for (int i = 1; i <= 50; ++i)
      runTo(played, i * 0.04, emitter);
    const auto alive = played.read();
    ASSERT_FALSE(alive.empty());
    ASSERT_EQ(alive.size(), sought.size());
    EXPECT_EQ(std::memcmp(alive.data(), sought.data(),
                          alive.size() * sizeof(Particle)),
              0)
        << spacing;
  }
}
