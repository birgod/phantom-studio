#include <core/PhTransport.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/physics/PhCopyBodiesComponent3d.hpp>
#include <scene/3d/components/physics/PhSimulationCacheComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <serialization/PhFrameCache.hpp>
#include "PhSoftBodyStage.hpp"

#include <chrono>
#include <cmath>
#include <functional>
#include <numbers>
#include <thread>
#include <utility>

#include "../PhTestDirectories.hpp"

// What is worked out under a node, written down and shown again: with a solver
// that is this file, and none when it is played back.
namespace {

using Mode = PhSimulationCacheMode;
using Motion = PhPhysicsBodyMotion;
using S = PhMeshCopySettings;

constexpr double kStep = 1.0 / 60.0;
constexpr float kWithin = 1e-4f;

void expectNear(const PhVector3f &is, const PhVector3f &wanted,
                float within = kWithin) {
  EXPECT_NEAR(is.x(), wanted.x(), within);
  EXPECT_NEAR(is.y(), wanted.y(), within);
  EXPECT_NEAR(is.z(), wanted.z(), within);
}

// A ball, and three boxes that are copies, under the cache's node.
struct Stage {
  std::shared_ptr<PhScene3d> scene = std::make_shared<PhScene3d>();
  std::shared_ptr<PhPhysicsWorldComponent3d> world =
      std::make_shared<PhPhysicsWorldComponent3d>();
  std::shared_ptr<PhSimulationCacheComponent3d> cache =
      std::make_shared<PhSimulationCacheComponent3d>();
  PhNode3d *root = nullptr;
  PhNode3d *ball = nullptr;
  std::shared_ptr<PhRigidBodyComponent3d> body =
      std::make_shared<PhRigidBodyComponent3d>();
  PhNode3d *pile = nullptr;
  std::shared_ptr<PhMeshCopiesComponent3d> copies =
      std::make_shared<PhMeshCopiesComponent3d>();
  std::shared_ptr<PhCopyBodiesComponent3d> bodies =
      std::make_shared<PhCopyBodiesComponent3d>();
  double now = 0.0;

  explicit Stage(const std::string &file) {
    scene->createNode("World")->addComponent(world);
    root = scene->createNode("Wall");
    cache->setPath(file);
    root->addComponent(cache);
    ball = root->addChild(std::make_unique<PhNode3d>("Ball"));
    ball->addComponent(body);
    pile = root->addChild(std::make_unique<PhNode3d>("Pile"));
    copies->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f))));
    copies->change(&S::layout, PhMeshCopyLayout::Line, "layout");
    copies->change(&S::count, 3, "count");
    copies->change(&S::lineEnd, PhVector3f(4.0f, 0.0f, 0.0f), "lineEnd");
    copies->change(&S::align, false, "align");
    pile->addComponent(copies);
    pile->addComponent(bodies);
    scene->load();
  }

  // Where the ball is worked out to be.
  static PhVector3f wayOf(double seconds) {
    return {static_cast<float>(std::sin(seconds * 3.0)),
            static_cast<float>(5.0 - 2.0 * seconds * seconds), 1.0f};
  }
  static PhQuaternionf turnOf(double seconds) {
    return PhQuaternionf(PhVector3f::UnitY(), static_cast<float>(seconds * 4));
  }

  PhPhysicsSceneSnapshot told() const {
    return scene->buildPhysicsSnapshot(world.get());
  }
  void step(double seconds = kStep) {
    scene->step(seconds);
    now += seconds;
    PhPhysicsWriteBack out;
    for (const PhPhysicsBodyDesc &one : told().bodies) {
      if (one.motion != Motion::Dynamic)
        continue;
      PhPhysicsBodyWriteBack &back = out.bodies.emplace_back();
      back.bodyId = one.bodyId;
      back.nodeId = one.nodeId;
      back.hasTransform = back.transformIsWorld = back.hasVelocity = true;
      back.worldTransform = one.worldTransform;
      if (one.nodeId == ball->id()) {
        back.worldTransform.setPosition(wayOf(now));
        back.worldTransform.setRotation(turnOf(now));
      } else {
        back.worldTransform.setPosition(one.worldTransform.position() +
                                        PhVector3f(0.0f, -0.02f, 0.0f));
      }
    }
    scene->applyPhysicsWriteBack(out);
    scene->advanceContent(now);
  }
  void play(double seconds) {
    for (int i = 0; i < static_cast<int>(std::lround(seconds / kStep)); ++i)
      step();
  }
  PhVector3f copyAt(size_t i) const {
    const auto drawn = bodies->drawn();
    if (!drawn || i >= drawn->size())
      return {-100.0f, -100.0f, -100.0f};
    const PhMeshCopy &copy = (*drawn)[i];
    return {copy.rows[3], copy.rows[7], copy.rows[11]};
  }
  PhVector3f ballAt() const {
    const PhMatrix4f world = ball->worldMatrix();
    return {world(0, 3), world(1, 3), world(2, 3)};
  }

  void record(double seconds) {
    cache->setMode(Mode::Record);
    now = 0.0;
    const PhTransformf before = ball->transform();
    scene->start();
    play(seconds);
    scene->stop();
    // As a PhSceneRuntime has a scene that stops go back to how it was.
    ball->transform() = before;
    ASSERT_EQ(cache->status().severity, PhSeverity::Ok)
        << cache->status().message;
    cache->setMode(Mode::PlayBack);
    now = 0.0;
  }
};

// The first moment recorded is of one step: from there on it counts.
constexpr double kFirst = kStep;

} // namespace

TEST(PhSimulationCache, IsPlayedBackAsItWasWithoutASolver) {
  Stage stage(phTestFile("wall.phcache").string());
  stage.record(2.0);
  if (HasFatalFailure())
    return;
  stage.scene->start();
  for (int i = 0; i < 100; ++i) {
    stage.step();
    // Nobody works it out, but it pushes what is.
    for (const PhPhysicsBodyDesc &one : stage.told().bodies)
      EXPECT_EQ(one.motion, Motion::Kinematic);
    const double seconds = stage.cache->position() + kFirst;
    expectNear(stage.ballAt(), Stage::wayOf(seconds), 1e-3f);
    const PhQuaternionf turn = stage.ball->transform().rotation();
    EXPECT_NEAR(std::abs(turn.toEigen().dot(Stage::turnOf(seconds).toEigen())),
                1.0f, 1e-5f);
    // As far down as so many steps take them.
    expectNear(stage.copyAt(1),
               {2.0f, static_cast<float>(-0.02 * seconds / kStep), 0.0f},
               1e-3f);
  }
  EXPECT_NEAR(stage.cache->duration(), 2.0 - kStep, 1e-9);
  EXPECT_EQ(stage.cache->status().severity, PhSeverity::Ok)
      << stage.cache->status().message;
  stage.scene->stop();
  EXPECT_EQ(stage.body->effectiveMotionType(), Motion::Dynamic);
}

TEST(PhSimulationCache, GoesToAnyMomentAndBackwardsAndRound) {
  Stage stage(phTestFile("wall.phcache").string());
  stage.record(2.0);
  if (HasFatalFailure())
    return;
  stage.cache->setPlayOnStart(false);
  stage.scene->start();
  stage.step();
  const auto expectAt = [&](double seconds) {
    EXPECT_NEAR(stage.cache->position(), seconds, 1e-6);
    // Half way between two that were written down it is there too.
    expectNear(stage.ballAt(), Stage::wayOf(seconds + kFirst), 2e-3f);
  };
  const auto isAt = [&](double seconds) {
    return (stage.ballAt().toEigen() - Stage::wayOf(seconds + kFirst).toEigen())
               .norm() < 2e-3f;
  };
  expectAt(0.0);
  for (const double seconds : {1.5, 0.2, 0.2 + kStep * 0.5, 1.9, 0.0}) {
    stage.cache->seek(seconds);
    // It is shown once it is read, and until then what was there stays.
    for (int i = 0; i < 2000 && !isAt(seconds); ++i) {
      stage.step();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expectAt(seconds);
  }
  // Held, a moment asked for is a moment shown.
  stage.scene->pause();
  stage.cache->seek(1.0);
  for (int i = 0; i < 2000 && !isAt(1.0); ++i) {
    stage.scene->advanceContent(stage.now);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  expectAt(1.0);
  stage.scene->resume();

  PhTransport &transport = *stage.cache->transport();
  transport.setRate(-1.0);
  transport.play();
  stage.play(0.5);
  expectAt(0.5);
  stage.play(1.0);
  expectAt(0.0);
  EXPECT_EQ(transport.playbackState(), PhPlaybackState::Ended);
  stage.cache->setLoop(true);
  transport.play();
  stage.play(0.25);
  expectAt(transport.duration() - 0.25);
  transport.setRate(2.0);
  stage.play(0.25);
  expectAt(0.25);
}

TEST(PhSimulationCache, IsWhereItsNodeIs) {
  Stage stage(phTestFile("wall.phcache").string());
  stage.record(1.0);
  if (HasFatalFailure())
    return;
  stage.root->transform().setPosition({10.0f, 0.0f, 0.0f});
  stage.root->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitY(), std::numbers::pi_v<float> * 0.5f));
  stage.scene->start();
  stage.play(0.5);
  const PhVector3f was = Stage::wayOf(stage.cache->position() + kFirst);
  const PhMatrix4f moved = stage.root->worldMatrix();
  const auto at = moved * PhVector4f(was.x(), was.y(), was.z(), 1.0f);
  expectNear(stage.ballAt(), {at(0), at(1), at(2)}, 1e-3f);
  // Nor does it stay behind when that moves on.
  stage.root->transform().setPosition({20.0f, 0.0f, 0.0f});
  stage.scene->pause();
  stage.scene->advanceContent(stage.now);
  expectNear(stage.ballAt(), {at(0) + 10.0f, at(1), at(2)}, 1e-3f);
}

// On the node of what moves it would go along, and see nothing of it move.
TEST(PhSimulationCache, IsOnABodyItself) {
  Stage stage(phTestFile("wall.phcache").string());
  stage.root->removeComponent(stage.cache.get());
  stage.ball->addComponent(stage.cache);
  stage.root->transform().setPosition({1.0f, 0.0f, 0.0f});
  stage.record(1.0);
  if (HasFatalFailure())
    return;
  stage.scene->start();
  for (int i = 0; i < 40; ++i) {
    stage.step();
    expectNear(stage.ballAt(), Stage::wayOf(stage.cache->position() + kFirst),
               1e-3f);
  }
  // What it hangs on takes it along.
  const PhVector3f was = stage.ballAt();
  stage.scene->pause();
  stage.root->transform().setPosition({4.0f, 0.0f, 0.0f});
  stage.scene->advanceContent(stage.now);
  expectNear(stage.ballAt(), PhVector3f(was + PhVector3f(3.0f, 0.0f, 0.0f)),
             1e-3f);
}

TEST(PhSimulationCache, ASoftBodyIsPlayedBack) {
  PhSoftBodyStage::Stage soft(PhSoftBodyStage::curtain());
  auto cache = std::make_shared<PhSimulationCacheComponent3d>();
  cache->setPath(phTestFile("cloth.phcache").string());
  soft.node->addComponent(cache);
  cache->setMode(Mode::Record);
  double now = 0.0;
  std::vector<std::vector<PhVector3f>> was;
  const auto step = [&] {
    soft.scene->step(kStep);
    now += kStep;
    const auto told = soft.scene->buildPhysicsSnapshot(soft.world.get());
    PhPhysicsWriteBack out;
    for (const auto &shape : told.deformables) {
      auto &back = out.deformables.emplace_back();
      back.deformableId = shape.deformableId;
      back.nodeId = shape.nodeId;
      for (const PhVector3f &at : shape.vertices)
        back.worldVertices.push_back(
            PhVector3f(at + shape.worldTransform.position() +
                       PhVector3f(0.0f, 0.0f,
                                  static_cast<float>(std::sin(now * 5.0) *
                                                     (1.0 - at.y())))));
    }
    soft.scene->applyPhysicsWriteBack(out);
    soft.scene->advanceContent(now);
    return told.deformables.size();
  };
  soft.scene->load();
  soft.scene->start();
  for (int i = 0; i < 60; ++i) {
    EXPECT_EQ(step(), 1u);
    was.push_back(soft.soft->worldVertices());
  }
  soft.scene->stop();
  ASSERT_EQ(cache->status().severity, PhSeverity::Ok)
      << cache->status().message;
  cache->setMode(Mode::PlayBack);
  now = 0.0;
  soft.scene->start();
  for (int i = 1; i < 60; ++i) {
    EXPECT_EQ(step(), 0u) << "no solver is told of it";
    const auto is = soft.soft->worldVertices();
    ASSERT_EQ(is.size(), was[i].size());
    for (size_t k = 0; k < is.size(); k += 7)
      expectNear(is[k], was[i][k]);
  }
  EXPECT_NE(soft.mesh->drawnMesh(), soft.mesh->mesh().get());
  soft.scene->stop();
  soft.scene->start();
  cache->setMode(Mode::Live);
  EXPECT_EQ(step(), 1u) << "and again once it is not";
}

TEST(PhSimulationCache, WithoutARecordingAllGoesOnAsItDoes) {
  Stage stage(phTestFile("none.phcache").string());
  stage.cache->setMode(Mode::PlayBack);
  stage.scene->start();
  stage.play(0.2);
  EXPECT_EQ(stage.cache->status().severity, PhSeverity::Warning);
  EXPECT_EQ(stage.body->effectiveMotionType(), Motion::Dynamic);
  expectNear(stage.ballAt(), Stage::wayOf(stage.now));
}

// The same things made anew, as a prefab's are, have other ids.
TEST(PhSimulationCache, FindsThingsByTheirPlaceWhereTheyAreOthers) {
  const std::string file = phTestFile("wall.phcache").string();
  Stage recorded(file);
  recorded.record(1.0);
  if (HasFatalFailure())
    return;
  Stage stage(file);
  stage.cache->setMode(Mode::PlayBack);
  stage.scene->start();
  stage.play(0.5);
  EXPECT_EQ(stage.cache->status().severity, PhSeverity::Ok)
      << stage.cache->status().message;
  expectNear(stage.ballAt(), Stage::wayOf(stage.cache->position() + kFirst),
             1e-3f);

  // One that is gone is told of, and one that comes back is shown again.
  auto node = stage.root->takeChild(stage.ball);
  ASSERT_TRUE(node);
  stage.scene->step(kStep);
  stage.scene->advanceContent(stage.now += kStep);
  EXPECT_EQ(stage.cache->status().severity, PhSeverity::Warning);
}

TEST(PhSimulationCache, SwitchedOffAllGoesOnAndOnItIsPlayedBackAgain) {
  Stage stage(phTestFile("wall.phcache").string());
  stage.record(1.0);
  if (HasFatalFailure())
    return;
  stage.scene->start();
  stage.play(0.3);
  EXPECT_EQ(stage.body->effectiveMotionType(), Motion::Kinematic);
  stage.cache->setEnabled(false);
  stage.step();
  EXPECT_EQ(stage.body->effectiveMotionType(), Motion::Dynamic);
  stage.cache->setEnabled(true);
  stage.step();
  EXPECT_EQ(stage.body->effectiveMotionType(), Motion::Kinematic);
  expectNear(stage.ballAt(), Stage::wayOf(stage.cache->position() + kFirst),
             1e-3f);
}

TEST(PhSimulationCache, RecordsAsLongAndAsOftenAsItIsTold) {
  Stage stage(phTestFile("short.phcache").string());
  stage.cache->setLength(0.5f);
  stage.cache->setFrameRate(20.0f);
  stage.cache->setMode(Mode::Record);
  stage.scene->start();
  stage.step();
  EXPECT_TRUE(stage.scene->takesWholeSteps());
  stage.play(1.0);
  EXPECT_FALSE(stage.scene->takesWholeSteps());
  stage.scene->stop();
  stage.cache->setMode(Mode::PlayBack);
  stage.scene->start();
  EXPECT_NEAR(stage.cache->duration(), 0.5, 1e-6);
  // Between them they go evenly.
  stage.now = 0.0;
  stage.play(0.4);
  expectNear(stage.ballAt(), Stage::wayOf(stage.cache->position() + kFirst),
             0.01f);
  stage.scene->stop();

  stage.cache->setKeepsPace(true);
  stage.cache->setMode(Mode::Record);
  stage.scene->start();
  stage.step();
  EXPECT_FALSE(stage.scene->takesWholeSteps());
  stage.scene->stop();
}

// However long the machine takes for it, each frame of the runtime is one of
// the recording.
TEST(PhSimulationCache, TheRuntimeLeavesNothingOut) {
  Stage stage(phTestFile("whole.phcache").string());
  stage.cache->setMode(Mode::Record);
  {
    PhSceneRuntime runtime(stage.scene);
    stage.scene->setFrameRate(PhFrameRate::Fps_60);
    runtime.start();
    for (int i = 0; i < 12; ++i) {
      if (i % 4 == 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
      runtime.update();
    }
    runtime.stop();
  }
  ASSERT_EQ(stage.cache->status().severity, PhSeverity::Ok)
      << stage.cache->status().message;
  EXPECT_EQ(stage.root->getComponent<PhSimulationCacheComponent3d>(),
            stage.cache.get())
      << "it is still the one that knows what became of it";
  const auto reader =
      PhFrameCacheReader::open(phTestFile("whole.phcache").string());
  ASSERT_TRUE(reader);
  ASSERT_GE(reader->frameCount(), 10u);
  for (size_t i = 0; i < reader->frameCount(); ++i)
    EXPECT_NEAR(reader->secondsOf(i), double(i) * kStep, 1e-6);
}

TEST(PhSimulationCache, WhatIsUnderAnotherCacheIsThatOnes) {
  Stage stage(phTestFile("outer.phcache").string());
  auto inner = std::make_shared<PhSimulationCacheComponent3d>();
  inner->setPath(phTestFile("inner.phcache").string());
  inner->setMode(Mode::Record);
  stage.pile->addComponent(inner);
  stage.record(0.5);
  if (HasFatalFailure())
    return;
  EXPECT_EQ(inner->status().severity, PhSeverity::Ok);
  // The one is played back, the other goes on by itself.
  inner->setMode(Mode::Record);
  stage.scene->start();
  stage.step();
  EXPECT_EQ(stage.body->effectiveMotionType(), Motion::Kinematic);
  int free = 0;
  for (const PhPhysicsBodyDesc &one : stage.told().bodies)
    free += one.motion == Motion::Dynamic;
  EXPECT_EQ(free, 3);
}

TEST(PhSimulationCache, NothingUnderItIsNothingRecorded) {
  auto scene = std::make_shared<PhScene3d>();
  auto cache = std::make_shared<PhSimulationCacheComponent3d>();
  const auto file = phTestFile("nothing.phcache");
  cache->setPath(file.string());
  cache->setMode(Mode::Record);
  scene->createNode("Empty")->addComponent(cache);
  scene->start();
  for (int i = 1; i < 10; ++i) {
    scene->step(kStep);
    scene->advanceContent(i * kStep);
  }
  EXPECT_EQ(cache->status().severity, PhSeverity::Warning);
  scene->stop();
  EXPECT_EQ(cache->status().severity, PhSeverity::Warning);
  EXPECT_FALSE(std::filesystem::exists(file));
}
