#include <animation/PhAnimationClip.hpp>
#include <animation/PhKeyframe.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhAnimationLayerComponent.hpp>

#include <gtest/gtest.h>

namespace {

PhAnimationLayerComponent *addPlayer(PhLayer *node) {
  return static_cast<PhAnimationLayerComponent *>(
      node->createComponent("AnimationLayerComponent"));
}

} // namespace

TEST(PhAnimationPlayerLayerTest, ComponentTypeIsRegistered) {
  EXPECT_NE(PhTypeRegistry::getType<PhAnimationLayerComponent>(), nullptr);
}

TEST(PhAnimationPlayerLayerTest, DrivesVec2PositionAndScalarOpacity) {
  PhSceneComposite scene;
  auto *target = scene.createLayer("Sprite");
  target->setId("sprite");
  auto *host = scene.createLayer("Anim");
  auto *player = addPlayer(host);
  ASSERT_NE(player, nullptr);

  PhAnimationClip clip;
  // position (PhVector2f): x 0->100, y stays 0.
  auto &pos = clip.track("position", "Vector2f");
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

TEST(PhAnimationPlayerLayerTest, AutoPlaysOnUpdate) {
  PhSceneComposite scene;
  auto *target = scene.createLayer("Sprite");
  target->setId("sprite");
  auto *host = scene.createLayer("Anim");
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
