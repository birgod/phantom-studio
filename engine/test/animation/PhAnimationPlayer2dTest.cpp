#include <PhAnimationClip.hpp>
#include <PhAnimationComponent2d.hpp>
#include <PhKeyframe.hpp>
#include <PhNode2d.hpp>
#include <PhScene2d.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVector.hpp>
#include <gtest/gtest.h>

namespace {

PhAnimationComponent2d *addPlayer(PhNode2d *node) {
  return static_cast<PhAnimationComponent2d *>(
      node->createComponent("PhAnimationComponent2d"));
}

} // namespace

TEST(PhAnimationPlayer2dTest, ComponentTypeIsRegistered) {
  EXPECT_NE(PhTypeRegistry::getType<PhAnimationComponent2d>(), nullptr);
}

TEST(PhAnimationPlayer2dTest, DrivesVec2PositionAndScalarOpacity) {
  PhScene2d scene;
  auto *target = scene.createNode("Sprite");
  target->setId("sprite");
  auto *host = scene.createNode("Anim");
  auto *player = addPlayer(host);
  ASSERT_NE(player, nullptr);

  PhAnimationClip clip;
  // position (PhVector2f): x 0->100, y stays 0.
  auto &pos = clip.track("position", "PhVector2f");
  pos.ensureChannels(2);
  pos.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Linear});
  pos.channel(0).insertKey({1.0, 100.0, PhKeyInterp::Linear});
  pos.channel(1).insertKey({0.0, 0.0});
  // opacity (float): 1 -> 0.
  auto &op = clip.track("opacity", "float");
  op.ensureChannels(1);
  op.channel(0).insertKey({0.0, 1.0, PhKeyInterp::Linear});
  op.channel(0).insertKey({1.0, 0.0, PhKeyInterp::Linear});

  player->setClip(clip);
  player->setTargetId("sprite");

  player->setTime(0.5);
  player->evaluateNow();
  EXPECT_NEAR(target->position().x(), 50.0f, 1e-4);
  EXPECT_NEAR(target->position().y(), 0.0f, 1e-4);
  EXPECT_NEAR(target->opacity(), 0.5f, 1e-4);
}

TEST(PhAnimationPlayer2dTest, AutoPlaysOnUpdate) {
  PhScene2d scene;
  auto *target = scene.createNode("Sprite");
  target->setId("sprite");
  auto *host = scene.createNode("Anim");
  auto *player = addPlayer(host);

  PhAnimationClip clip;
  auto &op = clip.track("opacity", "float");
  op.ensureChannels(1);
  op.channel(0).insertKey({0.0, 1.0, PhKeyInterp::Linear});
  op.channel(0).insertKey({1.0, 0.0, PhKeyInterp::Linear});
  player->setClip(clip);
  player->setTargetId("sprite");
  player->setAutoPlay(true);

  scene.start();
  EXPECT_TRUE(player->playing());
  scene.update(1.0);
  EXPECT_NEAR(target->opacity(), 0.0f, 1e-4);
  EXPECT_FALSE(player->playing());
}
