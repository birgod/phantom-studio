#include <animation/PhAnimationClip.hpp>
#include <animation/PhKeyframe.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhVariant.hpp>

#include <memory>

#include <gtest/gtest.h>

TEST(PhAnimationAuthoringTest, RecordVectorValueKeysEveryChannel) {
  PhAnimationClip clip;
  PhVariant v(std::make_shared<PhVector3f>(1.0f, 2.0f, 3.0f));
  clip.recordValue("position", "Vector3f", 0.5, v, PhKeyInterp::Linear);

  ASSERT_EQ(clip.tracks().size(), 1u);
  const auto *track = clip.findTrack("position");
  ASSERT_NE(track, nullptr);
  EXPECT_EQ(track->typeName(), "Vector3f");
  ASSERT_EQ(track->channels().size(), 3u);
  EXPECT_NEAR(track->channels()[0].evaluate(0.5), 1.0, 1e-6);
  EXPECT_NEAR(track->channels()[1].evaluate(0.5), 2.0, 1e-6);
  EXPECT_NEAR(track->channels()[2].evaluate(0.5), 3.0, 1e-6);
}

TEST(PhAnimationAuthoringTest, RecordScalarUsesFallback) {
  PhAnimationClip clip;
  clip.recordValue("opacity", "float", 0.0, PhVariant(0.25), PhKeyInterp::Auto);
  const auto *track = clip.findTrack("opacity");
  ASSERT_NE(track, nullptr);
  ASSERT_EQ(track->channels().size(), 1u);
  EXPECT_NEAR(track->channels()[0].evaluate(0.0), 0.25, 1e-6);
}

// A flag switches on its key, not halfway to it.
TEST(PhAnimationAuthoringTest, ARecordedFlagHoldsUntilTheNextKey) {
  PhAnimationClip clip;
  clip.recordValue("active", "bool", 0.0, PhVariant(false));
  clip.recordValue("active", "bool", 1.0, PhVariant(true));
  const auto shownAt = [&](double time) {
    return clip.sampleAll(time).front().value.toBool();
  };
  EXPECT_FALSE(shownAt(0.5));
  EXPECT_FALSE(shownAt(0.99));
  EXPECT_TRUE(shownAt(1.0));

  // Said, it is what was said.
  clip.recordValue("gain", "float", 0.0, PhVariant(0.0));
  clip.recordValue("shadow", "bool", 0.0, PhVariant(false),
                   PhKeyInterp::Linear);
  EXPECT_EQ(clip.findTrack("gain")->channels()[0].keys()[0].interp,
            PhKeyInterp::Auto);
  EXPECT_EQ(clip.findTrack("shadow")->channels()[0].keys()[0].interp,
            PhKeyInterp::Linear);
}

TEST(PhAnimationAuthoringTest, SetAndRemoveKeyframe) {
  PhAnimationClip clip;
  clip.setKeyframe("x", "double", 0, PhKeyframe(0.0, 1.0));
  clip.setKeyframe("x", "double", 0, PhKeyframe(1.0, 5.0));
  const auto *track = clip.findTrack("x");
  ASSERT_NE(track, nullptr);
  EXPECT_EQ(track->channels()[0].keyCount(), 2u);

  EXPECT_TRUE(clip.removeKeyframe("x", 0, 1.0));
  EXPECT_EQ(clip.findTrack("x")->channels()[0].keyCount(), 1u);
  EXPECT_FALSE(clip.removeKeyframe("x", 0, 9.0)); // no such time

  EXPECT_TRUE(clip.removeTrack("x"));
  EXPECT_EQ(clip.tracks().size(), 0u);
}
