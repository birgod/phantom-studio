#include <scene/3d/components/physics/PhSimulationCacheComponent3d.hpp>
#include "PhJoltProvider.hpp"
#include <PhBreakStage.hpp>
#include <PhRagdollStage.hpp>

#include <../PhTestDirectories.hpp>

// A wall that Jolt breaks, played back without it, and met by what it still
// works out.
namespace {

using Mode = PhSimulationCacheMode;
constexpr double kStep = 1.0 / 60.0;

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhJoltProvider().createWorld(desc);
}

using Copies = std::vector<PhMeshCopy>;

struct Wall : PhBreakStage::Whole {
  std::shared_ptr<PhSimulationCacheComponent3d> cache =
      std::make_shared<PhSimulationCacheComponent3d>();
  double now = 0.0;
  double spent = 0.0; // milliseconds, of the solver

  explicit Wall(int pieces = 60)
      : Whole({2, 1, 0.1f}, {0, 0.5f, 0}, PhBreakKind::Even, pieces, 0.5f) {
    bodies->setHold(PhCopyBodyHold::Bottom);
    bodies->setStrength(8.0f);
    cache->setPath(phTestFile("wall.phcache").string());
    node->addComponent(cache);
  }
  template <typename Each>
  void run(PhPhysicsWorld &solver, double seconds, const Each &each) {
    if (!scene->isRunning())
      scene->start();
    for (int i = 0; i < static_cast<int>(seconds / kStep + 0.5); ++i) {
      now += kStep;
      scene->step(kStep);
      const auto told = scene->buildPhysicsSnapshot(world.get());
      const auto from = std::chrono::steady_clock::now();
      solver.syncFromScene(told);
      solver.step(kStep);
      last.clear();
      solver.writeBack(last);
      spent += std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now() - from)
                   .count();
      scene->applyPhysicsWriteBack(last);
      scene->advanceContent(now);
      each();
    }
  }
  Copies shown() const {
    const auto drawn = bodies->drawn();
    return drawn ? *drawn : Copies{};
  }
};

float farthest(const Copies &a, const Copies &b) {
  float most = a.size() == b.size() ? 0.0f : 1e9f;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
    for (size_t k = 0; k < std::size(a[i].rows); ++k)
      most = std::max(most, std::abs(a[i].rows[k] - b[i].rows[k]));
  return most;
}

} // namespace

TEST(PhantomJoltCacheTest, AWallBreaksTheSameWithoutBeingWorkedOut) {
  Wall stage;
  stage.ground();
  const auto ball =
      stage.add(PhCollisionShapeType::Sphere, {0.3f, 0.3f, 0.3f},
                {0, 0.6f, 1.5f}, PhBreakStage::Motion::Dynamic, 4.0f);
  ball.body->setLinearVelocity({0.0f, 0.0f, -12.0f});
  stage.cache->setMode(Mode::Record);
  std::vector<Copies> was;
  {
    const auto world = solver();
    stage.run(*world, 1.5, [&] { was.push_back(stage.shown()); });
    EXPECT_GT(stage.bodies->lumpCount(), 5);
    stage.scene->stop();
  }
  ASSERT_EQ(stage.cache->status().severity, PhSeverity::Ok)
      << stage.cache->status().message;
  std::printf("  %s, %.2f ms a step\n", stage.cache->status().message.c_str(),
              stage.spent / double(was.size()));
  stage.spent = 0.0;

  // The ball is not shot this time: the wall breaks all the same.
  ball.node->transform().setPosition({10.0f, 5.0f, 0.0f});
  ball.body->setLinearVelocity(PhVector3f::Zero());
  stage.cache->setMode(Mode::PlayBack);
  const auto world = solver();
  size_t at = 1;
  int compared = 0;
  float most = 0.0f;
  stage.run(*world, 1.4, [&] {
    // None are shown to be anywhere until the first of them moves.
    if (at < was.size() && !was[at].empty()) {
      most = std::max(most, farthest(stage.shown(), was[at]));
      ++compared;
    }
    ++at;
  });
  EXPECT_LT(most, 0.001f);
  EXPECT_GT(compared, 50);
  std::printf("  %.5f off at most, %.2f ms a step\n", double(most),
              stage.spent / double(at));
}

// What is above a lift that is played back is taken up by it.
TEST(PhantomJoltCacheTest, WhatIsPlayedBackPushesWhatIsNot) {
  using namespace PhBreakStage;
  Stage stage;
  stage.ground();
  const Thing lift = stage.add(PhCollisionShapeType::Box, {1, 0.2f, 1},
                               {0, 0.5f, 0}, Motion::Dynamic);
  auto cache = std::make_shared<PhSimulationCacheComponent3d>();
  cache->setPath(phTestFile("lift.phcache").string());
  lift.node->addComponent(cache);
  cache->setMode(Mode::Record);
  double now = 0.0;
  const auto run = [&](PhPhysicsWorld &world, double seconds) {
    for (int i = 0; i < static_cast<int>(seconds / kStep + 0.5); ++i) {
      stage.play(world, kStep);
      stage.scene->advanceContent(now += kStep);
    }
  };
  lift.body->setLinearVelocity({0.0f, 8.0f, 0.0f});
  stage.scene->start();
  {
    const auto world = solver();
    run(*world, 0.6);
    EXPECT_GT(lift.at().y(), 2.0f);
    stage.scene->stop();
    // As a PhSceneRuntime has a scene that stops go back to how it was.
    lift.node->transform().setPosition({0, 0.5f, 0});
    lift.node->transform().setRotation(PhQuaternionf::Identity());
  }
  cache->setMode(Mode::PlayBack);
  const Thing box =
      stage.add(PhCollisionShapeType::Box, {0.3f, 0.3f, 0.3f}, {0, 1.3f, 0});
  const auto world = solver();
  stage.scene->start();
  run(*world, 0.5);
  EXPECT_GT(lift.at().y(), 2.0f);
  EXPECT_GT(box.at().y(), 2.0f) << "it was carried up";
}

// Someone who fell falls the same again, without Jolt.
TEST(PhantomJoltCacheTest, APersonFallsTheSameAgain) {
  using namespace PhRagdollStage;
  Stage stage;
  stage.ground();
  Person person(*stage.scene);
  auto cache = std::make_shared<PhSimulationCacheComponent3d>();
  cache->setPath(phTestFile("person.phcache").string());
  person.root->addComponent(cache);
  cache->setMode(Mode::Record);
  double now = 0.0;
  using Places = std::array<Vec3, 3>;
  const auto run = [&](PhPhysicsWorld &world, double seconds,
                       std::vector<Places> &places) {
    for (int i = 0; i < static_cast<int>(seconds / kStep + 0.5); ++i) {
      stage.play(world, kStep);
      stage.scene->advanceContent(now += kStep);
      places.push_back(
          {person.at("Head"), person.at("LeftHand"), person.at("RightFoot")});
    }
  };
  std::vector<Places> was, is;
  {
    const auto world = solver();
    run(*world, 0.2, was);
    person.ragdoll->fall();
    run(*world, 1.5, was);
    EXPECT_LT(person.at("Head").y(), 1.0f);
    stage.scene->stop();
  }
  ASSERT_EQ(cache->status().severity, PhSeverity::Ok)
      << cache->status().message;
  person.ragdoll->standUp();
  cache->setMode(Mode::PlayBack);
  const auto world = solver();
  run(*world, 1.6, is);
  // It may be a step early or late.
  float most = 0.0f;
  for (size_t i = 1; i + 1 < is.size(); ++i) {
    float near = 1e9f;
    for (size_t k = i - 1; k <= i + 1; ++k) {
      float far = 0.0f;
      for (size_t part = 0; part < 3; ++part)
        far = std::max(far, (is[i][part] - was[k][part]).norm());
      near = std::min(near, far);
    }
    most = std::max(most, near);
  }
  EXPECT_LT(most, 0.01f);
  EXPECT_LT(is.back()[0].y(), 1.0f) << "it is down, though no one felled it";
}
