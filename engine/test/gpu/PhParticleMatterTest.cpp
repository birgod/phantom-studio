#include <PhEngine.hpp>
#include <render/PhParticleSystem.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// Particles that are sand, snow, mud or jelly, read back from the GPU that
// works them out.
namespace {

using Particle = PhParticleSystem::Particle;
using Emitter = PhParticleSystem::Emitter;
using Collider = PhParticleSystem::Collider;
using Follower = PhParticleSystem::Follower;
using V = Eigen::Vector3f;

constexpr double kFrame = 1.0 / 60.0;
constexpr float kSpacing = 0.04f;
constexpr PhParticleMatter kAll[] = {
    PhParticleMatter::Sand, PhParticleMatter::Snow, PhParticleMatter::Mud,
    PhParticleMatter::Jelly};

class PhParticleMatterTest : public ::testing::Test {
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

bool PhParticleMatterTest::_engineReady = false;

V positionOf(const Particle &p) { return V(p.position); }
V velocityOf(const Particle &p) { return V(p.velocity); }

// As many as fill the box they all come in at once.
PhParticleSettings heaped(PhParticleMatter matter, const PhVector3f &box,
                          float spacing = kSpacing) {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = s.maxParticles = static_cast<int>(
      std::lround(box.x() * box.y() * box.z() / std::pow(spacing, 3.0f)));
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Box;
  s.shapeSize = box;
  s.speed = PhVector2f(0.0f, 0.0f);
  s.gravity = PhVector3f(0.0f, -9.8f, 0.0f);
  s.size = PhVector2f(spacing, spacing);
  s.collision = PhParticleCollision::Bounce;
  s.friction = 0.6f;
  s.matter = matter;
  s.liquidSpacing = spacing;
  return s;
}

PhMatrix4f placedAt(float x, float y, float z, float scale = 1.0f) {
  return PhMatrix4f(Eigen::Matrix4f(
      (Eigen::Translation3f(x, y, z) * Eigen::Scaling(scale)).matrix()));
}

// On a floor at 0, which the box they come in stands on.
Emitter onFloor(float tall, float above = 0.0f) {
  Emitter emitter;
  emitter.loop = false;
  emitter.matrix = placedAt(0.0f, 0.5f * tall + above, 0.0f);
  Collider floor;
  floor.id = 1;
  emitter.colliders = {floor};
  return emitter;
}

void runTo(PhParticleSystem &system, double seconds, const Emitter &emitter,
           const std::vector<Follower> &followers = {}) {
  system.moveTo(seconds, emitter, followers);
  do
    ASSERT_TRUE(system.prepare());
  while (system.isBehind());
}

std::vector<Particle> after(double seconds, const PhParticleSettings &settings,
                            const Emitter &emitter) {
  PhParticleSystem system;
  system.setSettings(std::make_shared<const PhParticleSettings>(settings));
  runTo(system, seconds, emitter);
  return system.read();
}

struct Shape {
  V middle = V::Zero();
  V pace = V::Zero();  // of the middle
  float speed = 0.0f;  // of each, on the average
  float top = 0.0f;    // but for a few
  float around = 0.0f; // how far out it reaches, but for a few
};

Shape shapeOf(const std::vector<Particle> &alive) {
  Shape shape;
  const float each = 1.0f / float(std::max<size_t>(alive.size(), 1));
  std::vector<float> heights, ways;
  for (const Particle &p : alive) {
    shape.middle += positionOf(p) * each;
    shape.pace += velocityOf(p) * each;
    shape.speed += velocityOf(p).norm() * each;
  }
  for (const Particle &p : alive) {
    heights.push_back(p.position[1]);
    ways.push_back(std::hypot(p.position[0] - shape.middle.x(),
                              p.position[2] - shape.middle.z()));
  }
  if (alive.empty())
    return shape;
  std::ranges::sort(heights);
  std::ranges::sort(ways);
  shape.top = heights[heights.size() * 99 / 100];
  shape.around = ways[ways.size() * 97 / 100];
  return shape;
}

} // namespace

// What they do to one another moves none of it as a whole, and what fell
// together is still together.
TEST_F(PhParticleMatterTest, FallsAsAnythingFalls) {
  for (const PhParticleMatter matter : kAll) {
    PhParticleSettings s = heaped(matter, {0.6f, 0.2f, 0.2f});
    s.collision = PhParticleCollision::None;
    s.speed = PhVector2f(1.0f, 1.0f);
    s.spread = 0.0f;
    const auto alive = after(1.0, s, Emitter{.loop = false});
    ASSERT_EQ(alive.size(), size_t(s.burst));
    const Shape shape = shapeOf(alive);
    EXPECT_NEAR(shape.pace.y(), 1.0f - 9.8f, 0.03f) << int(matter);
    EXPECT_NEAR(shape.pace.x(), 0.0f, 0.02f) << int(matter);
    EXPECT_NEAR(shape.middle.y(), 1.0f - 4.9f, 0.1f) << int(matter);
    EXPECT_LT(shape.around, 0.4f) << int(matter);
  }
}

// A column let go: sand runs out into a heap, the lower the less steep it lies;
// what holds together stands.
TEST_F(PhParticleMatterTest, EachLiesAsItDoes) {
  const PhVector3f box(0.4f, 0.8f, 0.4f);
  const Emitter emitter = onFloor(box.y());
  const auto lies = [&](PhParticleMatter matter, auto change) {
    PhParticleSettings s = heaped(matter, box);
    change(s);
    const auto alive = after(3.0, s, emitter);
    EXPECT_EQ(alive.size(), size_t(s.burst));
    for (const Particle &p : alive) {
      EXPECT_GT(p.position[1], 0.0f);
      EXPECT_LT(velocityOf(p).norm(), 1.0f);
    }
    return shapeOf(alive);
  };
  using S = PhParticleSettings;
  const Shape flat = lies(PhParticleMatter::Sand, [](S &s) {
    s.reposeAngle = 20.0f;
    s.friction = 1.0f;
  });
  const Shape steep = lies(PhParticleMatter::Sand, [](S &s) {
    s.reposeAngle = 45.0f;
    s.friction = 1.0f;
  });
  const Shape wet =
      lies(PhParticleMatter::Sand, [](S &s) { s.clumping = 1.0f; });
  const Shape soft =
      lies(PhParticleMatter::Mud, [](S &s) { s.firmness = 0.5f; });
  const Shape hard =
      lies(PhParticleMatter::Mud, [](S &s) { s.firmness = 20.0f; });
  const Shape snow =
      lies(PhParticleMatter::Snow, [](S &s) { s.firmness = 30.0f; });
  const Shape jelly =
      lies(PhParticleMatter::Jelly, [](S &s) { s.firmness = 150.0f; });
  EXPECT_LT(flat.top, 0.45f * box.y());
  EXPECT_GT(flat.around, 1.8f * 0.28f);
  EXPECT_LT(flat.top, 0.9f * steep.top);
  EXPECT_GT(flat.around, 1.2f * steep.around);
  EXPECT_GT(wet.top, 1.1f * steep.top);
  EXPECT_LT(soft.top, 0.5f * hard.top);
  for (const Shape &stands : {hard, snow, jelly}) {
    EXPECT_GT(stands.top, 0.8f * box.y());
    EXPECT_LT(stands.around, 0.36f);
  }
  for (const Shape &each : {flat, steep, wet, soft, hard, snow, jelly})
    EXPECT_LT(each.speed, 0.08f);
}

// As much of it as came: it is not drawn into what it lies on, wherever that
// is between two nodes.
TEST_F(PhParticleMatterTest, TakesItsRoom) {
  const PhVector3f box(0.6f, 0.3f, 0.6f);
  const PhParticleSettings s = heaped(PhParticleMatter::Sand, box);
  for (const float floor : {0.0f, 0.02f, 0.05f}) {
    Emitter emitter = onFloor(box.y(), floor);
    emitter.colliders[0].matrix = placedAt(0.0f, floor, 0.0f);
    // And four walls.
    for (int i = 0; i < 4; ++i) {
      Collider wall;
      wall.id = uint64_t(2 + i);
      const Eigen::AngleAxisf turn(float(i) * 1.5707963f, V::UnitY());
      Eigen::Affine3f place = turn * Eigen::Translation3f(-0.3f, 0.0f, 0.0f) *
                              Eigen::AngleAxisf(-1.5707963f, V::UnitZ());
      wall.matrix = PhMatrix4f(Eigen::Matrix4f(place.matrix()));
      emitter.colliders.push_back(wall);
    }
    const Shape shape = shapeOf(after(2.0, s, emitter));
    EXPECT_NEAR(shape.middle.y() - floor, 0.15f, 0.025f) << floor;
    EXPECT_NEAR(shape.top - floor, 0.3f, 0.05f) << floor;
  }
}

// Dropped, jelly is pressed flat, comes up again and is as it was.
TEST_F(PhParticleMatterTest, JellySpringsBack) {
  const PhVector3f box(0.4f, 0.4f, 0.4f);
  PhParticleSettings s = heaped(PhParticleMatter::Jelly, box);
  s.firmness = 20.0f;
  const Emitter emitter = onFloor(box.y(), 0.8f);
  PhParticleSystem system;
  system.setSettings(std::make_shared<const PhParticleSettings>(s));
  float lowest = 1.0f;
  for (int i = 1; i <= 240; ++i) {
    runTo(system, i * kFrame, emitter);
    if (i % 2 == 0 && i < 60)
      lowest = std::min(lowest, shapeOf(system.read()).top);
  }
  const Shape rests = shapeOf(system.read());
  EXPECT_LT(lowest, 0.75f * box.y());
  EXPECT_NEAR(rests.top, box.y(), 0.08f);
  EXPECT_LT(rests.around, 0.33f);
  EXPECT_LT(rests.speed, 0.15f);
}

// Snow under a block that comes down is packed, and stays so when that goes.
TEST_F(PhParticleMatterTest, SnowPacks) {
  const PhVector3f box(0.5f, 0.4f, 0.5f);
  PhParticleSettings s = heaped(PhParticleMatter::Snow, box);
  s.firmness = 10.0f;
  Emitter emitter = onFloor(box.y());
  Collider press;
  press.id = 2;
  press.shape = PhParticleSystem::Collider::Shape::Box;
  press.size = PhVector3f(0.5f, 0.1f, 0.5f);
  emitter.colliders.push_back(press);
  PhParticleSystem system;
  system.setSettings(std::make_shared<const PhParticleSettings>(s));
  const auto pressAt = [&](double t) {
    const auto down = float(std::clamp(t, 0.0, 1.0));
    const auto up = float(std::clamp(t - 1.0, 0.0, 1.0));
    return 0.6f - 0.3f * down + 0.5f * up;
  };
  for (int i = 1; i <= 150; ++i) {
    const double t = i * kFrame;
    emitter.colliders[1].matrix = placedAt(0.0f, pressAt(t), 0.0f);
    runTo(system, t, emitter);
  }
  const Shape packed = shapeOf(system.read());
  EXPECT_LT(packed.top, 0.27f);
  EXPECT_GT(packed.top, 0.12f);
}

TEST_F(PhParticleMatterTest, IsPushedByWhatMoves) {
  for (const PhParticleMatter matter : kAll) {
    PhParticleSettings s = heaped(matter, {0.3f, 0.2f, 0.3f});
    s.firmness = 10.0f;
    Emitter emitter = onFloor(0.2f);
    Collider push;
    push.id = 2;
    push.shape = PhParticleSystem::Collider::Shape::Box;
    push.size = PhVector3f(0.1f, 0.5f, 1.0f);
    emitter.colliders.push_back(push);
    PhParticleSystem system;
    system.setSettings(std::make_shared<const PhParticleSettings>(s));
    float at = 0.0f;
    for (int i = 1; i <= 90; ++i) {
      at = -0.6f + 0.6f * float(i * kFrame);
      emitter.colliders[1].matrix = placedAt(at, 0.0f, 0.0f);
      runTo(system, i * kFrame, emitter);
    }
    const auto alive = system.read();
    for (const Particle &p : alive)
      ASSERT_GT(p.position[0], at + 0.1f - 1e-3f) << int(matter);
    EXPECT_GT(shapeOf(alive).middle.x(), at + 0.15f) << int(matter);
  }
}

TEST_F(PhParticleMatterTest, ManyBornInOnePlaceComeApartWithoutABang) {
  for (const PhParticleMatter matter : kAll) {
    PhParticleSettings s = heaped(matter, {0.4f, 0.4f, 0.4f});
    s.gravity = PhVector3f(0.0f, 0.0f, 0.0f);
    s.collision = PhParticleCollision::None;
    s.shape = PhParticleShape::Point;
    const auto alive = after(0.5, s, Emitter{.loop = false});
    ASSERT_EQ(alive.size(), size_t(s.burst));
    for (const Particle &p : alive) {
      ASSERT_TRUE(positionOf(p).allFinite()) << int(matter);
      ASSERT_LT(velocityOf(p).norm(), 15.0f) << int(matter);
    }
    const Shape shape = shapeOf(alive);
    EXPECT_LT(shape.middle.norm(), 0.05f) << int(matter);
    EXPECT_LT(shape.speed, 6.0f) << int(matter);
  }
}

// Whatever a metre is where they are, and wherever that is.
TEST_F(PhParticleMatterTest, IsTheSameInAnyMeasureAndPlace) {
  const PhVector3f box(0.4f, 0.4f, 0.4f);
  for (const PhParticleMatter matter :
       {PhParticleMatter::Sand, PhParticleMatter::Mud}) {
    const PhParticleSettings s = heaped(matter, box);
    const Shape as = shapeOf(after(1.0, s, onFloor(box.y())));
    // 50 to the metre.
    PhParticleSettings large = s;
    large.shapeSize = s.shapeSize * 50.0f;
    large.gravity = s.gravity * 50.0f;
    large.size = s.size * 50.0f;
    large.liquidSpacing *= 50.0f;
    Emitter emitter = onFloor(box.y());
    emitter.metres = emitter.unit = 0.02f;
    emitter.matrix = placedAt(0.0f, 25.0f * box.y(), 0.0f);
    emitter.colliders[0].matrix = placedAt(0.0f, 0.0f, 0.0f, 50.0f);
    const Shape larger = shapeOf(after(1.0, large, emitter));
    EXPECT_NEAR(larger.top / 50.0f, as.top, 0.03f) << int(matter);
    EXPECT_NEAR(larger.around / 50.0f, as.around, 0.03f) << int(matter);
    // A long way off, where the same keys come again.
    Emitter off = onFloor(box.y());
    off.matrix = placedAt(400.0f, 0.5f * box.y() + 200.0f, -400.0f);
    off.colliders[0].matrix = placedAt(0.0f, 200.0f, 0.0f);
    const Shape there = shapeOf(after(1.0, s, off));
    EXPECT_NEAR(there.top - 200.0f, as.top, 0.04f) << int(matter);
    EXPECT_NEAR(there.around, as.around, 0.05f) << int(matter);
  }
}

// Whatever is born and dies meanwhile, and however the frames fall.
TEST_F(PhParticleMatterTest, AMomentSoughtIsTheMomentPlayedTo) {
  for (const PhParticleMatter matter : kAll) {
    PhParticleSettings s = heaped(matter, {0.2f, 0.2f, 0.2f});
    s.burst = 100;
    s.rate = 700.0f;
    s.maxParticles = 1500;
    s.lifetime = PhVector2f(0.5f, 2.5f);
    Emitter emitter = onFloor(0.2f, 0.4f);
    emitter.loop = true;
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
        << int(matter);
  }
}

// Of those that die of what they hit, and of those that only hit it, others
// are born there.
TEST_F(PhParticleMatterTest, OthersAreBornWhereItHits) {
  for (const bool dies : {true, false}) {
    PhParticleSettings s = heaped(PhParticleMatter::Sand, {0.2f, 0.2f, 0.2f});
    if (dies)
      s.collision = PhParticleCollision::Die;
    PhParticleSystem system, dust;
    system.setSettings(std::make_shared<const PhParticleSettings>(s));
    PhParticleSettings puff;
    puff.burst = 1;
    puff.maxParticles = 2000;
    puff.lifetime = PhVector2f(10.0f, 10.0f);
    puff.speed = PhVector2f(0.0f, 0.0f);
    dust.setSettings(std::make_shared<const PhParticleSettings>(puff));
    const Emitter emitter = onFloor(0.2f, 0.5f);
    Follower follower;
    follower.system = &dust;
    follower.event = dies ? PhParticleEvent::Death : PhParticleEvent::Hit;
    for (int i = 1; i <= 60; ++i)
      runTo(system, i * kFrame, emitter, {follower});
    const auto born = dust.read();
    EXPECT_GT(born.size(), dies ? size_t(s.burst) * 9 / 10 : size_t(5));
    for (const Particle &p : born)
      ASSERT_LT(p.position[1], dies ? 0.05f : 0.3f);
    if (dies) {
      EXPECT_TRUE(system.read().empty());
    }
  }
}

// What was one matter goes on as another from its beginning.
TEST_F(PhParticleMatterTest, AnotherMatterBeginsAgain) {
  PhParticleSettings s = heaped(PhParticleMatter::None, {0.4f, 0.4f, 0.4f});
  const Emitter emitter = onFloor(0.4f);
  PhParticleSystem system;
  system.setSettings(std::make_shared<const PhParticleSettings>(s));
  runTo(system, 1.0, emitter);
  EXPECT_LT(shapeOf(system.read()).top, 0.05f);
  for (const PhParticleMatter matter : kAll) {
    s.matter = matter;
    s.firmness = 20.0f;
    system.setSettings(std::make_shared<const PhParticleSettings>(s));
    runTo(system, 1.0, emitter);
    const Shape shape = shapeOf(system.read());
    EXPECT_GT(shape.top, 0.15f) << int(matter);
    EXPECT_LT(shape.top, 0.5f) << int(matter);
  }
}

// A file from when there was only the one matter.
TEST_F(PhParticleMatterTest, AnOldFilesLiquidIsOne) {
  PhArchive old = PhArchive::object();
  old["liquid"] = PhArchive(true);
  old["liquidSpacing"] = PhArchive(0.02);
  PhParticleResource kind;
  PhReflectionArchive::load(&kind, kind.typeInfo(), old);
  EXPECT_EQ(kind.settings()->matter, PhParticleMatter::Liquid);
  EXPECT_FLOAT_EQ(kind.settings()->liquidSpacing, 0.02f);

  PhParticleSettings s = *kind.settings();
  s.matter = PhParticleMatter::Snow;
  s.firmness = 7.0f;
  kind.setSettings(s);
  const PhArchive saved = PhReflectionArchive::save(&kind, kind.typeInfo());
  EXPECT_FALSE(saved.has("liquid"));
  PhParticleResource again;
  PhReflectionArchive::load(&again, again.typeInfo(), saved);
  EXPECT_EQ(again.settings()->matter, PhParticleMatter::Snow);
  EXPECT_FLOAT_EQ(again.settings()->firmness, 7.0f);
  // Nor does one that was none make it another.
  old["liquid"] = PhArchive(false);
  PhReflectionArchive::load(&again, again.typeInfo(), old);
  EXPECT_EQ(again.settings()->matter, PhParticleMatter::Snow);
}
