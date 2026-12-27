// A timeline that has an Animation play its clips.

#include <animation/PhAnimationClip.hpp>
#include <animation/PhKeyframe.hpp>
#include <animation/PhTimeline.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <resource/animation/PhBlendSpaceResource.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhAnimationComponent2d.hpp>
#include <scene/2d/components/PhTimelineComponent2d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhAnimationPreview.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

// `property`.x goes from `from` to `to` in a second.
PhAnimationClip moving(double from, double to,
                       const std::string &property = "position",
                       const char *type = "Vector3f") {
  PhAnimationClip clip;
  PhAnimationTrack &track = clip.track(property, type);
  track.ensureChannels(std::string(type) == "Vector2f" ? 2 : 3);
  track.channel(0).insertKey({0.0, from, PhKeyInterp::Linear});
  track.channel(0).insertKey({1.0, to, PhKeyInterp::Linear});
  return clip;
}

std::shared_ptr<PhAnimationClipResource> asset(const char *name,
                                               PhAnimationClip clip) {
  auto resource = std::make_shared<PhAnimationClipResource>();
  resource->setClip(std::move(clip));
  resource->setName(name);
  return resource;
}

PhTimelineClip clipOf(const std::string &reference, double start,
                      double duration) {
  PhTimelineClip clip;
  clip.reference = reference;
  clip.start = start;
  clip.duration = duration;
  return clip;
}

// The body stands at -2. "Ten" stands at 10, "Twenty" at 20, "Slide" goes from
// 0 to 10.
class PhTimelineAnimationClipsTest : public ::testing::Test {
protected:
  void SetUp() override {
    body->transform().setPosition({-2.0f, 0.0f, 0.0f});
    animation->setAutoPlay(false);
    animation->setClips({asset("Ten", moving(10.0, 10.0)),
                         asset("Twenty", moving(20.0, 20.0)),
                         asset("Slide", moving(0.0, 10.0))});
    timeline->setAutoPlay(false);
  }

  void arrange(std::vector<PhTimelineClip> clips) {
    PhTimeline made;
    PhTimelineTrack &track =
        made.addTrack(PhTimelineTrackKind::AnimationClips, "Body");
    track.target = animation->id();
    track.clips = std::move(clips);
    made.setDuration(10.0);
    timeline->setTimeline(std::move(made));
  }
  // As the scene runs.
  float runningAt(double time) {
    timeline->setTime(time);
    scene.update(0.0);
    return x();
  }
  // As it stands still, only shown.
  float shownAt(double time) {
    timeline->setTime(time);
    timeline->evaluateNow();
    return x();
  }
  float x() const { return body->transform().position().x(); }

  PhScene3d scene;
  PhNode3d *body = scene.createNode("Body");
  PhAnimationComponent3d *animation = static_cast<PhAnimationComponent3d *>(
      body->createComponent("AnimationComponent3d"));
  PhTimelineComponent3d *timeline = static_cast<PhTimelineComponent3d *>(
      scene.createNode("Show")->createComponent("TimelineComponent3d"));
};

} // namespace

TEST_F(PhTimelineAnimationClipsTest, ItPlaysThemWhereTheyLie) {
  PhTimelineClip slide = clipOf("Slide", 1.0, 1.0);
  slide.from = 0.5;
  slide.timeScale = 0.5;
  arrange({slide, clipOf("Ten", 2.0, 1.0)});
  scene.start();
  EXPECT_FLOAT_EQ(runningAt(0.5), -2.0f);
  EXPECT_NEAR(runningAt(1.5), 7.5f, 1e-4f) << "from its half, at half its pace";
  EXPECT_FLOAT_EQ(runningAt(2.5), 10.0f);
}

TEST_F(PhTimelineAnimationClipsTest, WhereTwoOverlapOneGoesOverToTheOther) {
  arrange({clipOf("Ten", 0.0, 3.0), clipOf("Twenty", 2.0, 3.0)});
  scene.start();
  EXPECT_FLOAT_EQ(runningAt(1.5), 10.0f);
  EXPECT_NEAR(runningAt(2.5), 15.0f, 1e-4f);
  EXPECT_FLOAT_EQ(runningAt(3.5), 20.0f);
}

// An idle that stands under a wave.
TEST_F(PhTimelineAnimationClipsTest, ItComesInOverWhatTheAnimationPlays) {
  PhAnimationClip idle = moving(4.0, 4.0);
  idle.setLoop(true);
  animation->setClip(PhRef<PhAnimationResource>(asset("Idle", idle)));
  animation->setAutoPlay(true);
  PhTimelineClip ten = clipOf("Ten", 1.0, 3.0);
  ten.fadeIn = 1.0;
  ten.fadeOut = 1.0;
  arrange({ten});
  scene.start();
  scene.update(0.0);
  EXPECT_FLOAT_EQ(x(), 4.0f);
  EXPECT_NEAR(runningAt(1.5), 7.0f, 1e-4f);
  EXPECT_FLOAT_EQ(runningAt(2.5), 10.0f);
  EXPECT_NEAR(runningAt(3.75), 5.5f, 1e-4f);
  EXPECT_FLOAT_EQ(runningAt(5.0), 4.0f) << "its own again";
  EXPECT_TRUE(animation->playing());
}

// With nothing under it, it is over where the body stood.
TEST_F(PhTimelineAnimationClipsTest, ItComesInOverWhereItWas) {
  PhTimelineClip ten = clipOf("Ten", 1.0, 2.0);
  ten.fadeIn = 1.0;
  arrange({ten});
  scene.start();
  EXPECT_NEAR(runningAt(1.25), 1.0f, 1e-4f);
  EXPECT_NEAR(runningAt(1.5), 4.0f, 1e-4f) << "not over what it wrote itself";
  EXPECT_FLOAT_EQ(runningAt(2.5), 10.0f);
}

TEST_F(PhTimelineAnimationClipsTest, OneThatIsOverIsLeftAsItEnded) {
  arrange({clipOf("Slide", 1.0, 1.0)});
  EXPECT_FLOAT_EQ(shownAt(0.0), -2.0f);
  EXPECT_NEAR(shownAt(5.0), 10.0f, 1e-3f);

  PhAnimationClip round = moving(0.0, 10.0);
  round.setLoop(true);
  animation->setClips({asset("Slide", round)});
  EXPECT_FLOAT_EQ(shownAt(0.0), -2.0f);
  EXPECT_NEAR(shownAt(5.0), 10.0f, 1e-3f) << "not as it begins again";
}

TEST_F(PhTimelineAnimationClipsTest, InASceneThatStandsStillItIsOnlyShown) {
  PhTimelineClip slide = clipOf("Slide", 0.0, 1.0);
  slide.fadeIn = 0.5;
  arrange({slide});
  const PhArchive arranged = scene.saveArchive();
  EXPECT_NEAR(shownAt(0.75), 7.5f, 1e-4f);
  EXPECT_NEAR(shownAt(0.25), 0.25f, 1e-4f) << "halfway from -2 to 2.5";
  EXPECT_NEAR(shownAt(0.25), 0.25f, 1e-4f);
  EXPECT_TRUE(scene.saveArchive() == arranged);
  scene.animationPreview().end();
  EXPECT_FLOAT_EQ(x(), -2.0f);
}

// Stopped at its beginning, a timeline says nothing yet.
TEST_F(PhTimelineAnimationClipsTest, BeforeItPlaysTheAnimationIsItsOwn) {
  animation->setClip(
      PhRef<PhAnimationResource>(asset("Idle", moving(4.0, 4.0))));
  animation->setAutoPlay(true);
  arrange({clipOf("Ten", 0.0, 3.0)});
  scene.start();
  scene.update(0.1);
  EXPECT_FLOAT_EQ(x(), 4.0f);
}

TEST_F(PhTimelineAnimationClipsTest, WhatIsNotThereIsPassedOver) {
  arrange({clipOf("Hop", 0.0, 3.0)});
  scene.start();
  EXPECT_FLOAT_EQ(runningAt(1.0), -2.0f);
  PhTimeline lost = timeline->timeline();
  auto tracks = lost.tracks();
  tracks[0].target = "nobody";
  tracks[0].clips = {clipOf("Ten", 0.0, 3.0)};
  lost.setTracks(tracks);
  timeline->setTimeline(lost);
  EXPECT_FLOAT_EQ(runningAt(1.0), -2.0f);
  tracks[0].target = body->id();
  lost.setTracks(tracks);
  timeline->setTimeline(lost);
  EXPECT_FLOAT_EQ(runningAt(1.0), 10.0f) << "the node that has it does too";
}

TEST_F(PhTimelineAnimationClipsTest, ABlendSpaceIsAClipToo) {
  auto space = std::make_shared<PhBlendSpaceResource>();
  space->setName("Move");
  const auto point = [](PhAnimationClip clip, float x) {
    return PhBlendSpacePoint{
        PhRef<PhAnimationClipResource>(asset("", std::move(clip))), {x, 0.0f}};
  };
  space->setPoints(
      {point(moving(0.0, 0.0), 0.0f), point(moving(10.0, 10.0), 1.0f)});
  animation->setClips({space});
  animation->setBlendPosition({0.3f, 0.0f});
  arrange({clipOf("Move", 0.0, 3.0)});
  scene.start();
  EXPECT_NEAR(runningAt(1.0), 3.0f, 1e-4f);
}

TEST_F(PhTimelineAnimationClipsTest, ItIsSavedWithTheScene) {
  arrange({clipOf("Ten", 1.0, 2.0)});
  auto *type = PhTypeRegistry::getType<PhTimelineComponent3d>();
  PhTimelineComponent3d restored;
  ASSERT_TRUE(PhReflectionArchive::load(
      &restored, type, PhReflectionArchive::save(timeline, type)));
  const PhTimeline read = restored.timeline();
  ASSERT_EQ(read.tracks().size(), 1u);
  EXPECT_EQ(read.tracks()[0].kind, PhTimelineTrackKind::AnimationClips);
  EXPECT_EQ(read.tracks()[0].target, animation->id());
  EXPECT_EQ(read.tracks()[0].clips[0].reference, "Ten");
}

TEST(PhTimelineAnimationClips2dTest, In2dToo) {
  PhScene2d scene;
  PhNode2d *body = scene.createNode("Body");
  auto *animation = static_cast<PhAnimationComponent2d *>(
      body->createComponent("AnimationComponent2d"));
  animation->setAutoPlay(false);
  animation->setClips(
      {asset("Slide", moving(0.0, 10.0, "position", "Vector2f"))});
  auto *timeline = static_cast<PhTimelineComponent2d *>(
      scene.createNode("Show")->createComponent("TimelineComponent2d"));
  timeline->setAutoPlay(false);
  PhTimeline made;
  PhTimelineTrack &track = made.addTrack(PhTimelineTrackKind::AnimationClips);
  track.target = animation->id();
  track.clips = {clipOf("Slide", 0.0, 1.0)};
  timeline->setTimeline(std::move(made));
  scene.start();
  timeline->setTime(0.5);
  scene.update(0.0);
  EXPECT_NEAR(body->position().x(), 5.0f, 1e-4f);
}
