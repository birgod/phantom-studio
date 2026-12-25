#include <PhEngine.hpp>
#include <render/PhParticleSystem.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <numbers>
#include <set>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// Particles born of others, read back from the GPU that works it out.
namespace {

using Particle = PhParticleSystem::Particle;
using Emitter = PhParticleSystem::Emitter;
using Follower = PhParticleSystem::Follower;
using Event = PhParticleEvent;
using Vec = Eigen::Vector3f;

constexpr float kStep = 1.0f / 60.0f;

class PhParticleEventsRender : public ::testing::Test {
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

bool PhParticleEventsRender::_engineReady = false;

Vec positionOf(const Particle &p) { return Vec(p.position); }
Vec velocityOf(const Particle &p) { return Vec(p.velocity); }

// So many at once from one place, each its own way, that live on.
PhParticleSettings some(int count) {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = s.maxParticles = count;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Point;
  s.spread = 180.0f;
  s.speed = PhVector2f(2.0f, 2.0f);
  return s;
}
// That stay where they are born.
PhParticleSettings marks(int most) {
  PhParticleSettings s = some(1);
  s.maxParticles = most;
  s.speed = PhVector2f(0.0f, 0.0f);
  return s;
}

void use(PhParticleSystem &system, const PhParticleSettings &settings) {
  system.setSettings(std::make_shared<const PhParticleSettings>(settings));
}

Emitter once() {
  Emitter emitter;
  emitter.loop = false;
  return emitter;
}

void runTo(PhParticleSystem &system, double seconds, const Emitter &emitter,
           const std::vector<Follower> &followers) {
  do {
    system.moveTo(seconds, emitter, followers);
    ASSERT_TRUE(system.prepare());
  } while (system.isBehind());
}

// What comes of one, in a system of its own.
std::vector<Particle> bornOf(const PhParticleSettings &others,
                             const PhParticleSettings &settings, Follower as,
                             double seconds, const Emitter &emitter = once()) {
  PhParticleSystem leader, system;
  use(leader, others);
  use(system, settings);
  as.system = &system;
  runTo(leader, seconds, emitter, {as});
  return system.read();
}

bool same(const std::vector<Particle> &a, const std::vector<Particle> &b) {
  return a.size() == b.size() &&
         std::memcmp(a.data(), b.data(), a.size() * sizeof(Particle)) == 0;
}

} // namespace

TEST_F(PhParticleEventsRender, AsManyAsTheBurstComeWhereOneDies) {
  PhParticleSettings others = some(50);
  others.lifetime = PhVector2f(0.2f, 0.6f);
  PhParticleSettings settings = marks(1000);
  settings.burst = 7;
  Follower as;
  as.event = Event::Death;
  const auto born = bornOf(others, settings, as, 1.0);
  ASSERT_EQ(born.size(), 350u);
  std::map<std::vector<float>, int> places;
  std::set<uint32_t> numbers;
  for (const Particle &p : born) {
    ++places[{p.position[0], p.position[1], p.position[2]}];
    numbers.insert(p.number);
    // As far as they had come.
    EXPECT_GT(positionOf(p).norm(), 0.4f - 1e-3f);
    EXPECT_LT(positionOf(p).norm(), 1.2f + 2.0f * kStep + 1e-3f);
  }
  EXPECT_EQ(numbers.size(), 350u);
  EXPECT_EQ(places.size(), 50u);
  for (const auto &[place, count] : places)
    EXPECT_EQ(count, 7);
}

TEST_F(PhParticleEventsRender, AsManyASecondComeAlongTheWayOfEach) {
  const PhParticleSettings others = some(20);
  PhParticleSettings settings = marks(10000);
  // More and fewer than one a step.
  for (const float rate : {25.0f, 150.0f}) {
    settings.rate = rate;
    const auto born = bornOf(others, settings, {}, 2.0);
    EXPECT_NEAR(float(born.size()), 20 * 2 * rate, 20.0f);
    // By the way each lies in.
    std::map<std::vector<int>, std::vector<float>> ways;
    for (const Particle &p : born) {
      const float far = positionOf(p).norm();
      if (far < 0.1f)
        continue;
      const Vec way = positionOf(p) / far * 100.0f;
      ways[{int(std::lround(way.x())), int(std::lround(way.y())),
            int(std::lround(way.z()))}]
          .push_back(far);
    }
    size_t even = 0, all = 0;
    for (auto &[way, distances] : ways) {
      std::sort(distances.begin(), distances.end());
      for (size_t i = 1; i < distances.size(); ++i, ++all)
        even += std::abs(distances[i] - distances[i - 1] - 2.0f / rate) < 1e-3f;
    }
    // But for the few whose way rounds one way here and another there.
    EXPECT_GT(all, size_t(20 * 1.8f * rate) - 40);
    EXPECT_GT(float(even), 0.9f * float(all)) << rate;
  }
}

TEST_F(PhParticleEventsRender, TheyComeOffWhatOneHitsAndNotOffWhatItLiesOn) {
  PhParticleSettings others = some(30);
  others.shape = PhParticleShape::Box;
  others.shapeSize = PhVector3f(1.0f, 0.0f, 1.0f);
  others.speed = PhVector2f(0.0f, 0.0f);
  others.gravity = PhVector3f(0.0f, -10.0f, 0.0f);
  others.collision = PhParticleCollision::Bounce;
  others.friction = 100.0f;
  others.bounce = 0.0f;
  Emitter emitter = once();
  Eigen::Affine3f place(Eigen::Translation3f(0.0f, 1.0f, 0.0f));
  emitter.matrix = PhMatrix4f(Eigen::Matrix4f(place.matrix()));
  // A floor that leans a little: they stay where they land.
  const Eigen::AngleAxisf lean(0.2f, Vec::UnitZ());
  PhParticleSystem::Collider floor;
  floor.matrix = PhMatrix4f(Eigen::Matrix4f(Eigen::Affine3f(lean).matrix()));
  emitter.colliders = {floor};
  PhParticleSettings settings = marks(1000);
  settings.burst = 3;
  settings.speed = PhVector2f(1.0f, 1.0f);
  settings.spread = 0.0f;
  Follower as;
  as.event = Event::Hit;
  const auto born = bornOf(others, settings, as, 3.0, emitter);
  ASSERT_EQ(born.size(), 90u);
  const Vec up = lean * Vec::UnitY();
  for (const Particle &p : born)
    EXPECT_LT((velocityOf(p) - up).norm(), 1e-3f);
  // One that dies of it does both.
  others.collision = PhParticleCollision::Die;
  EXPECT_EQ(bornOf(others, settings, as, 3.0, emitter).size(), 90u);
  as.event = Event::Death;
  EXPECT_EQ(bornOf(others, settings, as, 3.0, emitter).size(), 90u);
}

// Turned, grown and moved, in the space of what bore them; and what they take
// from it.
TEST_F(PhParticleEventsRender, TheyComeIntoTheirOwnSpace) {
  PhParticleSettings others = some(10);
  others.lifetime = PhVector2f(0.5f, 0.5f);
  others.color = others.colorTo = PhColor(0.5f, 1.0f, 0.25f, 1.0f);
  PhParticleSettings settings = marks(100);
  settings.color = settings.colorTo = PhColor(1.0f, 0.5f, 1.0f, 1.0f);
  Follower as;
  as.event = Event::Death;
  as.inherit = 0.5f;
  const Eigen::Affine3f moved =
      Eigen::Translation3f(5.0f, 0.0f, 0.0f) *
      Eigen::AngleAxisf(0.5f * std::numbers::pi_v<float>, Vec::UnitZ()) *
      Eigen::Scaling(2.0f);
  as.emitter.sourceMatrix = PhMatrix4f(Eigen::Matrix4f(moved.matrix()));
  // Just as they come.
  const auto born = bornOf(others, settings, as, 0.55);
  ASSERT_EQ(born.size(), 10u);
  for (const Particle &p : born) {
    const Vec velocity = velocityOf(p);
    EXPECT_NEAR(velocity.norm(), 2.0f, 1e-2f);
    const Vec from = positionOf(p) - Vec(5.0f, 0.0f, 0.0f);
    EXPECT_GT(from.normalized().dot(velocity.normalized()), 0.999f);
    EXPECT_NEAR(from.norm(), 2.0f, 0.3f);
    const Eigen::half red = Eigen::numext::bit_cast<Eigen::half>(
        static_cast<uint16_t>(p.color[0] & 0xffff));
    const Eigen::half green = Eigen::numext::bit_cast<Eigen::half>(
        static_cast<uint16_t>(p.color[0] >> 16));
    EXPECT_NEAR(float(red), 0.5f, 1e-2f);
    EXPECT_NEAR(float(green), 0.5f, 1e-2f);
  }
}

TEST_F(PhParticleEventsRender, AScaleOnTheirRateIsOneOnTheBurst) {
  PhParticleSettings others = some(4000);
  others.lifetime = PhVector2f(0.2f, 0.6f);
  Follower as;
  as.event = Event::Death;
  as.emitter.rateScale = 0.25f;
  EXPECT_NEAR(double(bornOf(others, marks(8000), as, 1.0).size()), 1000.0,
              120.0);
  as.emitter.rateScale = 2.0f;
  EXPECT_EQ(bornOf(others, marks(8000), as, 1.0).size(), 8000u);
}

// Every one of many finds what bore it.
TEST_F(PhParticleEventsRender, ManyMayComeInOneStep) {
  PhParticleSettings others = some(70001);
  others.lifetime = PhVector2f(0.3f, 0.3f);
  PhParticleSettings settings = marks(150000);
  settings.burst = 2;
  Follower as;
  as.event = Event::Death;
  const auto born = bornOf(others, settings, as, 0.5);
  ASSERT_EQ(born.size(), 140002u);
  std::map<std::vector<float>, int> places;
  for (const Particle &p : born)
    ++places[{p.position[0], p.position[1], p.position[2]}];
  // But for two that set off the same way.
  EXPECT_GT(places.size(), 69900u);
  for (const auto &[place, count] : places)
    ASSERT_EQ(count % 2, 0);
}

TEST_F(PhParticleEventsRender, TheOldestGoWhereThereIsNoRoom) {
  PhParticleSettings others = some(100);
  others.lifetime = PhVector2f(0.2f, 1.0f);
  PhParticleSettings settings = marks(64);
  settings.burst = 3;
  Follower as;
  as.event = Event::Death;
  const auto born = bornOf(others, settings, as, 2.0);
  ASSERT_EQ(born.size(), 64u);
  // How far those that bore them had come says when it was.
  settings.maxParticles = 300;
  const auto all = bornOf(others, settings, as, 2.0);
  ASSERT_EQ(all.size(), 300u);
  const auto distances = [](const std::vector<Particle> &particles) {
    std::vector<float> far;
    for (const Particle &p : particles)
      far.push_back(positionOf(p).norm());
    std::ranges::sort(far, std::greater());
    return far;
  };
  const auto kept = distances(born), whole = distances(all);
  for (size_t i = 0; i < kept.size(); ++i)
    EXPECT_NEAR(kept[i], whole[i], 1e-4f);
}

// Sparks that leave smoke, and burst: whichever way a moment is come to.
TEST_F(PhParticleEventsRender, AMomentSoughtIsTheMomentPlayedTo) {
  PhParticleSettings rockets = some(0);
  rockets.rate = 8.0f;
  rockets.burst = 2;
  rockets.maxParticles = 100;
  rockets.lifetime = PhVector2f(0.4f, 0.9f);
  rockets.gravity = PhVector3f(0.0f, -5.0f, 0.0f);
  PhParticleSettings sparks = some(20);
  sparks.maxParticles = 600;
  sparks.lifetime = PhVector2f(0.3f, 0.7f);
  sparks.turbulence = 3.0f;
  PhParticleSettings smoke = marks(6000);
  smoke.rate = 40.0f;
  smoke.speed = PhVector2f(0.0f, 0.5f);
  smoke.lifetime = PhVector2f(0.2f, 0.5f);
  Emitter emitter;
  emitter.duration = 1.0;

  struct Show {
    PhParticleSystem rockets, sparks, smoke;
    std::vector<Follower> followers;
  };
  const auto make = [&](Show &show) {
    use(show.rockets, rockets);
    use(show.sparks, sparks);
    use(show.smoke, smoke);
    Follower trail;
    trail.system = &show.smoke;
    trail.inherit = 0.2f;
    Follower burst;
    burst.system = &show.sparks;
    burst.event = Event::Death;
    burst.emitter.seed = 4;
    burst.followers = {trail};
    show.followers = {burst};
  };
  Show played, sought;
  make(played);
  make(sought);
  for (int i = 1; i <= 125; ++i)
    runTo(played.rockets, i * 0.04, emitter, played.followers);
  runTo(sought.rockets, 5.0, emitter, sought.followers);
  EXPECT_TRUE(same(played.rockets.read(), sought.rockets.read()));
  const auto bySlot = [](std::vector<Particle> alive) {
    std::ranges::sort(alive, {}, [](const Particle &p) { return p.life; });
    return alive;
  };
  // They may lie in other slots.
  const auto sparksPlayed = bySlot(played.sparks.read());
  const auto smokePlayed = bySlot(played.smoke.read());
  EXPECT_GT(sparksPlayed.size(), 20u);
  EXPECT_GT(smokePlayed.size(), 100u);
  EXPECT_TRUE(same(sparksPlayed, bySlot(sought.sparks.read())));
  EXPECT_TRUE(same(smokePlayed, bySlot(sought.smoke.read())));
}

// One that comes to be meanwhile is born of what happens from there on, and
// what it follows goes on as it was.
TEST_F(PhParticleEventsRender, OneMayComeInLater) {
  PhParticleSettings others = some(40);
  others.lifetime = PhVector2f(0.5f, 1.5f);
  PhParticleSystem alone, leader, system;
  use(alone, others);
  use(leader, others);
  use(system, marks(1000));
  Follower as;
  as.system = &system;
  as.event = Event::Death;
  runTo(leader, 1.0, once(), {});
  const size_t left = leader.read().size();
  runTo(leader, 1.2, once(), {as});
  runTo(alone, 1.2, once(), {});
  EXPECT_TRUE(same(leader.read(), alone.read()));
  runTo(leader, 3.0, once(), {as});
  EXPECT_GT(left, 5u);
  EXPECT_LT(left, 35u);
  EXPECT_EQ(system.read().size(), left);
  // And is gone when it no longer has anything to come of, and has died.
  PhParticleSettings brief = marks(1000);
  brief.lifetime = PhVector2f(0.5f, 0.5f);
  use(system, brief);
  runTo(leader, 6.0, once(), {as});
  runTo(leader, 200.0, once(), {as});
  EXPECT_EQ(system.liveCount(), 0u);
}

// ── In a scene ───────────────────────────────────────────────────────────────

struct Stage {
  PhScene3d scene;
  double now = 0.0;

  std::shared_ptr<PhParticleComponent3d>
  add(const char *name, const PhVector3f &at,
      const PhParticleSettings &settings) {
    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
    node->transform().setPosition(at);
    auto asset = std::make_shared<PhParticleResource>();
    asset->setSettings(settings);
    auto emitter = std::make_shared<PhParticleComponent3d>();
    emitter->setParticles(PhRef<PhParticleResource>(asset));
    emitter->setLoop(false);
    node->addComponent(emitter);
    return emitter;
  }
  void run(double seconds) {
    for (const double end = now + seconds; now < end - 1e-6;)
      scene.advanceContent(now += 1.0 / 60.0);
  }
};
void follow(PhParticleComponent3d &emitter, PhParticleComponent3d &leader,
            Event event) {
  emitter.setSource(PhRef<PhNode3d>(leader.node()));
  emitter.setSourceEvent(event);
}
// Ten that go up two metres in a second and die.
PhParticleSettings rockets() {
  PhParticleSettings s = some(10);
  s.lifetime = PhVector2f(1.0f, 1.0f);
  s.spread = 0.0f;
  return s;
}

// Each is born where the one before it in a row of three dies, whichever of
// them comes first in the scene, and in the world wherever its own node is.
TEST_F(PhParticleEventsRender, ASceneHasOneFollowAnother) {
  PhParticleSettings brief = marks(1000);
  brief.burst = 3;
  brief.lifetime = PhVector2f(0.5f, 0.5f);
  PhParticleSettings last = marks(1000);
  last.burst = 2;
  Stage stage;
  auto third = stage.add("Third", {0.0f, 7.0f, 0.0f}, last);
  auto first = stage.add("First", {1.0f, 0.0f, 0.0f}, rockets());
  auto second = stage.add("Second", {0.0f, 0.0f, 4.0f}, brief);
  follow(*second, *first, Event::Death);
  follow(*third, *second, Event::Death);
  stage.scene.load();
  stage.scene.advanceContent(0.0);
  // Theirs is the time of the first.
  second->play();
  stage.run(0.5);
  EXPECT_EQ(second->liveCount(), 0);
  first->play();
  stage.run(0.8);
  EXPECT_EQ(first->system().read().size(), 10u);
  EXPECT_EQ(second->system().read().size(), 0u);
  stage.run(0.4);
  EXPECT_EQ(first->system().read().size(), 0u);
  const auto born = second->system().read();
  ASSERT_EQ(born.size(), 30u);
  for (const Particle &p : born)
    ASSERT_LT((positionOf(p) - Vec(1.0f, 2.0f, 0.0f)).norm(), 0.05f)
        << positionOf(p).transpose();
  EXPECT_EQ(third->system().read().size(), 0u);
  stage.run(0.6);
  EXPECT_EQ(second->system().read().size(), 0u);
  const auto grown = third->system().read();
  ASSERT_EQ(grown.size(), 60u);
  for (const Particle &p : grown)
    ASSERT_LT((positionOf(p) - Vec(1.0f, 2.0f, 0.0f)).norm(), 0.05f);
  for (const auto &each : {first, second, third})
    EXPECT_EQ(each->status().severity, PhSeverity::Ok)
        << each->status().message;

  // It lasts until the last of all is gone: 5 s, and lives of 1, 0.5 and 100.
  first->setEmitDuration(5.0);
  stage.run(0.1);
  EXPECT_NEAR(first->transport()->duration(), 106.5, 1e-6);

  // In a space of its own, that moves with its node.
  third->setSpace(PhParticleSpace::Local);
  first->seek(0.0);
  first->pause();
  stage.run(0.1);
  first->seek(1.8);
  stage.run(0.1);
  const auto own = third->system().read();
  ASSERT_EQ(own.size(), 60u);
  for (const Particle &p : own)
    ASSERT_LT((positionOf(p) - Vec(1.0f, -5.0f, 0.0f)).norm(), 0.05f)
        << positionOf(p).transpose();
}

// Held still, what is edited is seen at once.
TEST_F(PhParticleEventsRender, AnEditIsSeenWhileTheSceneIsHeldStill) {
  Stage stage;
  auto first = stage.add("First", {0.0f, 0.0f, 0.0f}, rockets());
  PhParticleSettings settings = marks(1000);
  settings.burst = 3;
  auto second = stage.add("Second", {0.0f, 0.0f, 0.0f}, settings);
  follow(*second, *first, Event::Death);
  stage.scene.load();
  stage.scene.advanceContent(0.0);
  first->play();
  first->pause();
  first->seek(1.5);
  stage.run(0.05);
  EXPECT_EQ(second->system().read().size(), 30u);
  settings.burst = 7;
  second->particles()->setSettings(settings);
  stage.run(0.05);
  EXPECT_EQ(second->system().read().size(), 70u);
  settings.burst = 0;
  second->particles()->setSettings(settings);
  stage.run(0.05);
  EXPECT_EQ(second->system().read().size(), 0u);
  EXPECT_EQ(second->status().severity, PhSeverity::Warning);
  settings.rate = 60.0f;
  second->particles()->setSettings(settings);
  second->setSourceEvent(Event::Alive);
  stage.run(0.05);
  EXPECT_NEAR(double(second->system().read().size()), 600.0, 10.0);
  EXPECT_NE(second->status().severity, PhSeverity::Warning)
      << second->status().message;
}

// Without what they are born of there are none, and that is said.
TEST_F(PhParticleEventsRender, NoneComeOfWhatIsNotShown) {
  Stage stage;
  auto first = stage.add("First", {0.0f, 0.0f, 0.0f}, rockets());
  PhParticleSettings settings = marks(1000);
  settings.rate = 60.0f;
  auto second = stage.add("Second", {0.0f, 0.0f, 0.0f}, settings);
  follow(*second, *first, Event::Alive);
  stage.scene.load();
  stage.scene.advanceContent(0.0);
  first->play();
  stage.run(0.5);
  EXPECT_GT(second->system().read().size(), 200u);
  first->node()->setActive(false);
  stage.run(0.1);
  EXPECT_EQ(second->liveCount(), 0);
  EXPECT_EQ(second->status().severity, PhSeverity::Warning);
  first->node()->setActive(true);
  stage.run(0.2);
  EXPECT_GT(second->system().read().size(), 50u);
  EXPECT_EQ(second->status().severity, PhSeverity::Ok)
      << second->status().message;

  // Round in a circle nobody is the first.
  follow(*first, *second, Event::Alive);
  stage.run(0.1);
  EXPECT_EQ(first->liveCount(), 0);
  EXPECT_EQ(second->liveCount(), 0);
  EXPECT_EQ(first->status().severity, PhSeverity::Warning);
  EXPECT_EQ(second->status().severity, PhSeverity::Warning);

  // On its own again it goes by its own time.
  first->setSource({});
  second->setSource({});
  stage.run(0.05);
  second->play();
  stage.run(0.5);
  EXPECT_EQ(second->status().severity, PhSeverity::Ok);
  EXPECT_NEAR(double(second->system().read().size()), 31.0, 3.0);

  // One that is taken away while others still follow it.
  follow(*second, *first, Event::Alive);
  first->play();
  stage.run(0.1);
  first->node()->removeComponent(first.get());
  first.reset();
  stage.run(0.1);
  EXPECT_EQ(stage.scene.rootNode()->children().size(), 2u);
}
