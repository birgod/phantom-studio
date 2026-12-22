#include <animation/PhAnimationBinding.hpp>
#include <animation/PhAnimationClip.hpp>
#include <animation/PhKeyframe.hpp>
#include <core/PhColor.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhShaderGraphLayerComponent.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

namespace {

// A clip with one "position" track moving x from 0 to 10 over 1 second.
PhAnimationClip makePositionClip() {
  PhAnimationClip clip;
  auto &track = clip.track("position", "Vector3f");
  track.ensureChannels(3);
  track.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Linear});
  track.channel(0).insertKey({1.0, 10.0, PhKeyInterp::Linear});
  track.channel(1).insertKey({0.0, 0.0});
  track.channel(2).insertKey({0.0, 0.0});
  return clip;
}

PhAnimationComponent3d *addPlayer(PhNode3d *node) {
  return static_cast<PhAnimationComponent3d *>(
      node->createComponent("AnimationComponent3d"));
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

// A looping clip plays on, its time going round within it -- where in the
// clip the playhead is, as a timeline panel shows it, not how long it has
// played. Before, the time ran on past the end and only the sampling wrapped.
TEST(PhAnimationPlayerTest, ALoopingClipsTimeGoesRoundWithinIt) {
  PhScene3d scene;
  auto *target = scene.createNode("Cube");
  target->setId("cube");
  auto *host = scene.createNode("Anim");
  auto *player = addPlayer(host);
  PhAnimationClip clip = makePositionClip();
  clip.setLoop(true);
  player->setClip(clip);
  player->setTargetId("cube");
  player->setAutoPlay(true);

  scene.start();
  scene.update(0.75);
  scene.update(0.5); // 1.25s in: a quarter into the second pass
  EXPECT_TRUE(player->playing());
  EXPECT_NEAR(player->time(), 0.25, 1e-9);
  EXPECT_NEAR(target->transform().position().x(), 2.5f, 1e-4);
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

// A path names its node (the host reads it: "Body#MorphTargetsComponent3d" is
// that node's component), its property, and one entry of a map it holds.
TEST(PhAnimationBinding, ReadsTheNodeThePropertyAndTheEntry) {
  const auto parts = [](const char *path) {
    const PhAnimationBinding b(path, "");
    return std::tuple{std::string(b.nodePath()), std::string(b.property()),
                      std::string(b.key())};
  };
  EXPECT_EQ(parts("rotation"), std::tuple("", "rotation", ""));
  EXPECT_EQ(parts("Body/Head:rotation"),
            std::tuple("Body/Head", "rotation", ""));
  EXPECT_EQ(parts("Body#MorphTargetsComponent3d:weights[Smile]"),
            std::tuple("Body#MorphTargetsComponent3d", "weights", "Smile"));
  EXPECT_EQ(parts("weights[a:b]"), std::tuple("", "weights", "a:b"));
}

// A property that is an object by name (a layer's values for its graph) gets
// plain data, a number or a list, as everyone else writes it; and whoever read
// it before has what it was, an undo as much as the panel.
TEST(PhAnimationBinding, SetsOneMemberOfAnObjectByName) {
  using Members = std::map<std::string, PhVariant>;
  PhLayer layer("Layer");
  auto component = std::make_shared<PhShaderGraphLayerComponent>();
  layer.addComponent(component);
  component->setValue("amount", PhVariant(0.25));
  const PhVariant before = component->values();
  const auto apply = [&](const char *path, const PhVariant &value) {
    PhAnimationBinding binding(std::string(":") + path, "");
    binding.resolve(nullptr,
                    [&](const std::string &) { return component.get(); });
    ASSERT_TRUE(binding.valid());
    binding.apply(value);
  };
  apply("values[wear]", PhVariant(0.5));
  apply("values[tint]",
        PhVariant(std::make_shared<PhColor>(0.5f, 0.25f, 1.0f, 0.75f)));
  apply("values[offset]", PhVariant(std::make_shared<PhVector2f>(3.0f, 4.0f)));

  const auto numbers = [&](const char *name) {
    std::vector<double> out;
    const auto members = component->values().getAs<Members>();
    if (members && members->contains(name))
      if (const auto list = members->at(name).getAs<std::vector<PhVariant>>())
        for (const PhVariant &number : *list)
          out.push_back(number.toDouble());
    return out;
  };
  const auto members = component->values().getAs<Members>();
  ASSERT_TRUE(members);
  EXPECT_EQ(members->size(), 4u);
  EXPECT_DOUBLE_EQ(members->at("amount").toDouble(), 0.25);
  EXPECT_DOUBLE_EQ(members->at("wear").toDouble(), 0.5);
  EXPECT_EQ(numbers("tint"), (std::vector<double>{0.5, 0.25, 1.0, 0.75}));
  EXPECT_EQ(numbers("offset"), (std::vector<double>{3.0, 4.0}));
  EXPECT_EQ(before.getAs<Members>()->size(), 1u);
}
