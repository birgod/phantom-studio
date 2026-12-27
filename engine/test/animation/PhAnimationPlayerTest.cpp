#include <animation/PhAnimationBinding.hpp>
#include <animation/PhAnimationClip.hpp>
#include <animation/PhAnimationPlayer.hpp>
#include <animation/PhKeyframe.hpp>
#include <core/PhColor.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhShaderGraphLayerComponent.hpp>

#include <map>
#include <memory>
#include <numbers>
#include <string>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

namespace {

// position.x stands at `x` for a second.
std::shared_ptr<const PhAnimationClip> standingAt(double x,
                                                  const char *track = "") {
  auto clip = std::make_shared<PhAnimationClip>();
  const std::string path = std::string(track) + "position";
  for (double time : {0.0, 1.0})
    clip->recordValue(path, "Vector3f", time,
                      PhVariant(std::make_shared<PhVector3f>(
                          static_cast<float>(x), 0.0f, 0.0f)),
                      PhKeyInterp::Linear);
  clip->setLoop(true);
  return clip;
}

struct Played {
  PhNode3d node{"Body"};
  PhAnimationPlayer player;

  float x() const { return node.transform().position().x(); }
  void step(double seconds) {
    player.advance(seconds);
    player.evaluate([this](const std::string &) { return &node; });
  }
};

} // namespace

TEST(PhAnimationPlayerTest, OneClipGivesWayToAnother) {
  Played it;
  it.player.changeTo(standingAt(0.0));
  it.player.play();
  it.step(0.1);
  it.player.changeTo(standingAt(10.0), 1.0);
  EXPECT_TRUE(it.player.isFading());
  float last = it.x();
  for (int i = 0; i < 9; ++i) {
    it.step(0.1);
    EXPECT_GT(it.x(), last) << i;
    EXPECT_LT(it.x(), 10.0f) << i;
    last = it.x();
  }
  it.step(0.2);
  EXPECT_FALSE(it.player.isFading());
  EXPECT_FLOAT_EQ(it.x(), 10.0f);
}

// Left halfway for a third, it goes on from where it stood.
TEST(PhAnimationPlayerTest, AFadeThatIsLeftDoesNotJump) {
  Played it;
  it.player.changeTo(standingAt(0.0));
  it.player.play();
  it.step(0.1);
  it.player.changeTo(standingAt(10.0), 1.0);
  it.step(0.5);
  const float left = it.x();
  it.player.changeTo(standingAt(0.0), 1.0);
  it.step(0.001);
  EXPECT_NEAR(it.x(), left, 0.1f);
  it.step(1.0);
  EXPECT_FLOAT_EQ(it.x(), 0.0f);
}

// What only the new one moves goes there from where it is.
TEST(PhAnimationPlayerTest, WhatTheFirstDidNotMoveComesFromWhereItIs) {
  Played it;
  it.node.transform().setPosition(PhVector3f(-10.0f, 0.0f, 0.0f));
  it.player.play();
  it.player.changeTo(standingAt(10.0), 1.0);
  it.step(0.001);
  EXPECT_NEAR(it.x(), -10.0f, 0.2f);
  it.step(0.5);
  EXPECT_GT(it.x(), -9.0f);
  EXPECT_LT(it.x(), 9.0f);
}

// Halfway between two rotations is a rotation: the numbers of the two may be
// of opposite signs, and their mean then nothing at all.
TEST(PhAnimationPlayerTest, ARotationTurnsAsItFades) {
  const auto turned = [](float angle,
                         float sign) -> std::shared_ptr<const PhAnimationClip> {
    const PhQuaternionf q(PhVector3f::UnitY(), angle);
    auto clip = std::make_shared<PhAnimationClip>();
    PhAnimationTrack &track = clip->track("rotation", "Quaternionf");
    track.ensureChannels(4);
    const float parts[] = {q.w(), q.x(), q.y(), q.z()};
    for (size_t i = 0; i < 4; ++i)
      track.channel(i).insertKey({0.0, sign * parts[i]});
    return clip;
  };
  constexpr float kQuarter = std::numbers::pi_v<float> / 2.0f;
  Played it;
  it.player.changeTo(turned(0.0f, 1.0f));
  it.player.play();
  it.step(0.0);
  it.player.changeTo(turned(kQuarter, -1.0f), 1.0);
  it.step(0.0);
  it.step(0.5);
  const auto rotation = it.node.transform().rotation().toEigen();
  EXPECT_NEAR(rotation.norm(), 1.0f, 1e-5f);
  const float angle = rotation.angularDistance(Eigen::Quaternionf::Identity());
  EXPECT_GT(angle, 0.1f);
  EXPECT_LT(angle, kQuarter - 0.1f);
}

TEST(PhAnimationPlayerTest, OnlyTheAdvanceThatEndsItSaysSo) {
  Played it;
  PhAnimationClip clip = *standingAt(1.0);
  clip.setLoop(false);
  it.player.setClip(clip);
  it.player.play();
  EXPECT_FALSE(it.player.advance(0.6));
  EXPECT_TRUE(it.player.advance(0.6));
  EXPECT_FALSE(it.player.playing());
  EXPECT_DOUBLE_EQ(it.player.time(), 1.0);
  EXPECT_FALSE(it.player.advance(0.6));
  it.player.play();
  EXPECT_DOUBLE_EQ(it.player.time(), 0.0) << "one that ended begins again";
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
