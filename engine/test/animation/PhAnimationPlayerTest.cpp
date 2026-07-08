#include <PhAnimationClip.hpp>
#include <PhAnimationComponent3d.hpp>
#include <PhKeyframe.hpp>
#include <PhNode3d.hpp>
#include <PhReflectionArchive.hpp>
#include <PhScene3d.hpp>
#include <PhSequence.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVector.hpp>
#include <gtest/gtest.h>

namespace {

// A clip with one "position" track moving x from 0 to 10 over 1 second.
PhAnimationClip makePositionClip() {
  PhAnimationClip clip;
  auto &track = clip.track("position", "PhVector3f");
  track.ensureChannels(3);
  track.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Linear});
  track.channel(0).insertKey({1.0, 10.0, PhKeyInterp::Linear});
  track.channel(1).insertKey({0.0, 0.0});
  track.channel(2).insertKey({0.0, 0.0});
  return clip;
}

PhAnimationComponent3d *addPlayer(PhNode3d *node) {
  return static_cast<PhAnimationComponent3d *>(
      node->createComponent("PhAnimationComponent3d"));
}

// position.x ramps from -> to over 1 second.
PhAnimationClip clipX(double from, double to) {
  PhAnimationClip clip;
  auto &track = clip.track("position", "PhVector3f");
  track.ensureChannels(3);
  track.channel(0).insertKey({0.0, from, PhKeyInterp::Linear});
  track.channel(0).insertKey({1.0, to, PhKeyInterp::Linear});
  track.channel(1).insertKey({0.0, 0.0});
  track.channel(2).insertKey({0.0, 0.0});
  return clip;
}

} // namespace

TEST(PhAnimationPlayerTest, ComponentTypeIsRegistered) {
  EXPECT_NE(PhTypeRegistry::getType<PhAnimationComponent3d>(), nullptr);
}

TEST(PhAnimationPlayerTest, EvaluateDrivesBoundNodeProperty) {
  PhScene3d scene;
  auto *target = scene.createNode("Cube");
  target->setId("cube");
  auto *host = scene.createNode("Anim");
  auto *player = addPlayer(host);
  ASSERT_NE(player, nullptr);

  player->setClip(makePositionClip());
  player->setTargetId("cube");

  player->setTime(0.5);
  player->evaluateNow();
  EXPECT_NEAR(target->transform().position().x(), 5.0f, 1e-4);

  player->setTime(1.0);
  player->evaluateNow();
  EXPECT_NEAR(target->transform().position().x(), 10.0f, 1e-4);
}

TEST(PhAnimationPlayerTest, AutoPlaysAndAdvancesOnUpdate) {
  PhScene3d scene;
  auto *target = scene.createNode("Cube");
  target->setId("cube");
  auto *host = scene.createNode("Anim");
  auto *player = addPlayer(host);
  player->setClip(makePositionClip());
  player->setTargetId("cube");
  player->setAutoPlay(true);

  scene.start(); // onStart -> resolve + play
  EXPECT_TRUE(player->playing());

  scene.update(0.5);
  EXPECT_NEAR(target->transform().position().x(), 5.0f, 1e-4);

  scene.update(0.5);
  EXPECT_NEAR(target->transform().position().x(), 10.0f, 1e-4);
  // Non-looping clip auto-stops at the end.
  EXPECT_FALSE(player->playing());
}

TEST(PhAnimationPlayerTest, UnresolvedTargetIsNoOp) {
  PhScene3d scene;
  auto *host = scene.createNode("Anim");
  auto *player = addPlayer(host);
  player->setClip(makePositionClip());
  player->setTargetId("does-not-exist");

  player->setTime(0.5);
  EXPECT_NO_THROW(player->evaluateNow()); // must not crash
}

TEST(PhAnimationPlayerTest, StopRewinds) {
  PhScene3d scene;
  auto *host = scene.createNode("Anim");
  auto *player = addPlayer(host);
  player->setClip(makePositionClip());
  player->player().play();
  player->setTime(0.7);
  player->stop();
  EXPECT_FALSE(player->playing());
  EXPECT_DOUBLE_EQ(player->time(), 0.0);
}

TEST(PhAnimationPlayerTest, ComponentSerializesClipAndBinding) {
  PhScene3d scene;
  auto *host = scene.createNode("Anim");
  auto *player = addPlayer(host);
  player->setClip(makePositionClip());
  player->setTargetId("cube");
  player->setAutoPlay(false);
  player->setSpeed(2.0);

  auto *ti = PhTypeRegistry::getType<PhAnimationComponent3d>();
  ASSERT_NE(ti, nullptr);
  PhArchive node = PhReflectionArchive::save(player, ti);

  PhAnimationComponent3d restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, ti, node));

  EXPECT_EQ(restored.targetId(), "cube");
  EXPECT_EQ(restored.autoPlay(), false);
  EXPECT_DOUBLE_EQ(restored.speed(), 2.0);
  ASSERT_EQ(restored.player().clip().tracks().size(), 1u);
  EXPECT_EQ(restored.player().clip().tracks()[0].path(), "position");
  ASSERT_EQ(restored.player().bindings().size(), 1u);
  EXPECT_EQ(restored.player().bindings()[0].objectId(), "cube");
}

TEST(PhAnimationPlayerTest, SequenceDrivesTargetAcrossTimeline) {
  PhScene3d scene;
  auto *target = scene.createNode("Cube");
  target->setId("cube");
  auto *host = scene.createNode("Anim");
  auto *player = addPlayer(host);

  // Two clips placed back to back on the sequence timeline.
  PhSequence seq;
  seq.addItem(clipX(0.0, 10.0), 0.0);  // t in [0,1): x 0 -> 10
  seq.addItem(clipX(10.0, 0.0), 1.0);  // t in [1,2): x 10 -> 0
  player->setSequence(seq);
  player->setUseSequence(true);
  player->setTargetId("cube");

  player->setTime(0.5);
  player->evaluateNow();
  EXPECT_NEAR(target->transform().position().x(), 5.0f, 1e-4);

  player->setTime(1.5);
  player->evaluateNow();
  EXPECT_NEAR(target->transform().position().x(), 5.0f, 1e-4);

  player->setTime(1.0);
  player->evaluateNow();
  EXPECT_NEAR(target->transform().position().x(), 10.0f, 1e-4);
}
