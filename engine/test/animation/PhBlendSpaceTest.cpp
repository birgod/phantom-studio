#include <animation/PhAnimationClip.hpp>
#include <animation/PhAnimationMix.hpp>
#include <animation/PhBlendSpace.hpp>
#include <animation/PhKeyframe.hpp>
#include <math/PhVector.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <resource/animation/PhBlendSpaceResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>

#include <memory>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

// The x of `path` goes from 0 to `to` in `seconds`, over and over.
PhAnimationClip stride(double to, double seconds,
                       const std::string &path = "position") {
  PhAnimationClip clip;
  PhAnimationTrack &track = clip.track(path, "Vector3f");
  track.ensureChannels(3);
  track.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Linear});
  track.channel(0).insertKey({seconds, to, PhKeyInterp::Linear});
  clip.setLoop(true);
  return clip;
}

PhBlendSpacePoint pointOf(PhAnimationClip clip, float x, float y = 0.0f) {
  auto resource = std::make_shared<PhAnimationClipResource>();
  resource->setClip(std::move(clip));
  return {PhRef<PhAnimationClipResource>(resource), {x, y}};
}

std::vector<double> weigh(const std::vector<PhVector2f> &points, float x,
                          float y = 0.0f) {
  return phBlendWeights(points, {x, y});
}

// Walks 1 m in 1 s at 1, runs 4 m in 0.5 s at 3.
struct Walker {
  Walker() {
    space->setPoints(
        {pointOf(stride(1.0, 1.0), 1.0f), pointOf(stride(4.0, 0.5), 3.0f)});
    animation->setClip(PhRef<PhAnimationResource>(space));
  }

  PhScene3d scene;
  PhNode3d *body = scene.createNode("Body");
  PhAnimationComponent3d *animation = static_cast<PhAnimationComponent3d *>(
      body->createComponent("AnimationComponent3d"));
  std::shared_ptr<PhBlendSpaceResource> space =
      std::make_shared<PhBlendSpaceResource>();

  float x() const { return body->transform().position().x(); }
};

} // namespace

TEST(PhBlendSpaceTest, OnALineTheTwoBesideItShareIt) {
  const std::vector<PhVector2f> points{
      {0.0f, 0.0f}, {1.0f, 0.0f}, {5.0f, 0.0f}};
  EXPECT_EQ(weigh(points, 0.0f), (std::vector{1.0, 0.0, 0.0}));
  EXPECT_EQ(weigh(points, 1.0f), (std::vector{0.0, 1.0, 0.0}));
  const auto between = weigh(points, 4.0f);
  EXPECT_DOUBLE_EQ(between[0], 0.0);
  EXPECT_NEAR(between[1], 0.25, 1e-6);
  EXPECT_NEAR(between[2], 0.75, 1e-6);
  EXPECT_EQ(weigh(points, 9.0f), (std::vector{0.0, 0.0, 1.0})) << "beyond them";
}

TEST(PhBlendSpaceTest, OnAPlaneEachIsAloneWhereItIs) {
  const std::vector<PhVector2f> points{
      {0.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {-1.0f, 0.0f}};
  for (size_t i = 0; i < points.size(); ++i) {
    const auto weights = phBlendWeights(points, points[i]);
    for (size_t k = 0; k < points.size(); ++k)
      EXPECT_NEAR(weights[k], i == k ? 1.0 : 0.0, 1e-6) << i << " " << k;
  }
  const auto weights = weigh(points, 0.6f, 0.6f);
  EXPECT_NEAR(std::accumulate(weights.begin(), weights.end(), 0.0), 1.0, 1e-9);
  EXPECT_NEAR(weights[1], weights[2], 1e-6) << "forward and right alike";
  EXPECT_NEAR(weights[3] + weights[4], 0.0, 1e-6);
}

TEST(PhBlendSpaceTest, TwoInOnePlaceShareIt) {
  EXPECT_EQ(weigh({{1.0f, 0.0f}, {1.0f, 0.0f}}, 3.0f), (std::vector{0.5, 0.5}));
  EXPECT_TRUE(weigh({}, 0.0f).empty());
}

// Halfway, a stride lies between the two as much in its length as in its way.
TEST(PhBlendSpaceTest, BetweenTwoClipsIsAMixOfThemInStep) {
  Walker it;
  it.animation->setBlendPosition({2.0f, 0.0f});
  it.scene.start();
  it.scene.update(0.0);
  EXPECT_NEAR(it.animation->length(), 0.75, 1e-9);
  it.scene.update(0.375);
  EXPECT_NEAR(it.x(), 1.25f, 1e-4f) << "half of both";
  it.scene.update(0.75);
  EXPECT_NEAR(it.x(), 1.25f, 1e-4f) << "and round again";
}

// A foot is not put down twice because the speed went up.
TEST(PhBlendSpaceTest, MovingInItKeepsThePlaceInTheStride) {
  Walker it;
  it.animation->setBlendPosition({1.0f, 0.0f});
  it.scene.start();
  it.scene.update(0.5);
  EXPECT_NEAR(it.x(), 0.5f, 1e-4f);
  it.animation->setBlendPosition({3.0f, 0.0f});
  it.scene.update(0.0);
  EXPECT_NEAR(it.animation->time(), 0.25, 1e-9);
  EXPECT_NEAR(it.x(), 2.0f, 1e-4f) << "halfway through the run";
}

TEST(PhBlendSpaceTest, WhatOnlySomeMoveIsMixedOfThose) {
  PhAnimationClip both = stride(4.0, 1.0);
  both.track("Head:position", "Vector3f") =
      stride(2.0, 1.0, "Head:position").tracks().front();
  const PhAnimationMix mix(
      {{std::make_shared<PhAnimationClip>(stride(0.0, 1.0)), 0.5},
       {std::make_shared<PhAnimationClip>(both), 0.5}});
  const auto samples = mix.sample(0.5);
  ASSERT_EQ(samples.size(), 2u);
  EXPECT_NEAR(samples[0].value.getAs<PhVector3f>()->x(), 1.0f, 1e-5f);
  EXPECT_EQ(samples[1].track->path(), "Head:position");
  EXPECT_NEAR(samples[1].value.getAs<PhVector3f>()->x(), 1.0f, 1e-5f);
}

TEST(PhBlendSpaceTest, AnEditOfAClipInItIsSeenAsItPlays) {
  Walker it;
  it.animation->setBlendPosition({1.0f, 0.0f});
  it.scene.start();
  it.scene.update(0.5);
  it.space->points()[0].clip->setClip(stride(3.0, 1.0));
  it.scene.update(0.0);
  EXPECT_NEAR(it.x(), 1.5f, 1e-4f);
}

TEST(PhBlendSpaceTest, WithNothingInItItMovesNothing) {
  Walker it;
  it.space->setPoints({PhBlendSpacePoint{}});
  it.scene.start();
  it.scene.update(0.5);
  EXPECT_FLOAT_EQ(it.x(), 0.0f);
  EXPECT_DOUBLE_EQ(it.animation->length(), 0.0);
}
