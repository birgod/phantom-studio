#include <animation/PhAnimationClip.hpp>
#include <animation/PhKeyframe.hpp>

#include <gtest/gtest.h>

namespace {
PhAnimationTrack makeScalarTrack(const std::string &path, double v0,
                                 double v1) {
  PhAnimationTrack track(path, "double");
  PhAnimationChannel ch;
  ch.insertKey({0.0, v0, PhKeyInterp::Linear});
  ch.insertKey({2.0, v1, PhKeyInterp::Linear});
  track.setChannels({ch});
  return track;
}
} // namespace

TEST(PhAnimationClipTest, TrackCreatesOnce) {
  PhAnimationClip clip;
  auto &a = clip.track("opacity", "float");
  auto &b = clip.track("opacity", "float");
  EXPECT_EQ(&a, &b);
  EXPECT_EQ(clip.tracks().size(), 1u);
}

TEST(PhAnimationClipTest, EffectiveDurationFromKeys) {
  PhAnimationClip clip;
  clip.setTracks({makeScalarTrack("x", 0.0, 1.0)});
  EXPECT_DOUBLE_EQ(clip.effectiveDuration(), 2.0);
}

TEST(PhAnimationClipTest, ExplicitDurationOverrides) {
  PhAnimationClip clip;
  clip.setTracks({makeScalarTrack("x", 0.0, 1.0)});
  clip.setDuration(5.0);
  EXPECT_DOUBLE_EQ(clip.effectiveDuration(), 5.0);
}

TEST(PhAnimationClipTest, SampleAllSkipsEmptyTracks) {
  PhAnimationClip clip;
  clip.setTracks(
      {makeScalarTrack("x", 0.0, 10.0), PhAnimationTrack("y", "double")});
  auto samples = clip.sampleAll(1.0);
  ASSERT_EQ(samples.size(), 1u);
  EXPECT_EQ(samples[0].path, "x");
  EXPECT_NEAR(samples[0].value.toReal(), 5.0, 1e-9);
}

TEST(PhAnimationClipTest, NonLoopClampsTime) {
  PhAnimationClip clip;
  clip.setTracks({makeScalarTrack("x", 0.0, 10.0)});
  clip.setLoop(false);
  EXPECT_DOUBLE_EQ(clip.mapTime(-1.0), 0.0);
  EXPECT_DOUBLE_EQ(clip.mapTime(5.0), 2.0);
}

TEST(PhAnimationClipTest, LoopWrapsTime) {
  PhAnimationClip clip;
  clip.setTracks({makeScalarTrack("x", 0.0, 10.0)});
  clip.setLoop(true);
  EXPECT_NEAR(clip.mapTime(2.5), 0.5, 1e-9);
  EXPECT_NEAR(clip.mapTime(4.0), 0.0, 1e-9);
  EXPECT_NEAR(clip.mapTime(-0.5), 1.5, 1e-9);
}

TEST(PhAnimationClipTest, SampleAllDeterministic) {
  PhAnimationClip clip;
  clip.setTracks({makeScalarTrack("x", 0.0, 10.0)});
  auto a = clip.sampleAll(1.0);
  auto b = clip.sampleAll(1.0);
  ASSERT_EQ(a.size(), b.size());
  EXPECT_DOUBLE_EQ(a[0].value.toReal(), b[0].value.toReal());
}
