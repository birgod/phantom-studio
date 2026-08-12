#include <PhAnimationClip.hpp>
#include <PhArchive.hpp>
#include <PhKeyframe.hpp>
#include <PhReflectionArchive.hpp>
#include <PhSequence.hpp>
#include <PhTypeRegistry.hpp>
#include <gtest/gtest.h>
#include <limits>

namespace {
// "x" ramps from -> to over 1 second.
PhAnimationClip clipX(double from, double to) {
  PhAnimationClip c;
  c.setKeyframe("x", "double", 0, PhKeyframe(0.0, from, PhKeyInterp::Linear));
  c.setKeyframe("x", "double", 0, PhKeyframe(1.0, to, PhKeyInterp::Linear));
  return c;
}
PhAnimationClip constClip(const std::string &path, double v) {
  PhAnimationClip c;
  c.setKeyframe(path, "double", 0, PhKeyframe(0.0, v));
  return c;
}
double sampleX(const PhSequence &seq, double t) {
  for (const auto &s : seq.sampleAll(t))
    if (s.path == "x")
      return s.value.toReal();
  return std::numeric_limits<double>::quiet_NaN();
}
} // namespace

TEST(PhSequenceTest, SequentialClips) {
  PhSequence seq;
  seq.addItem(clipX(0.0, 10.0), 0.0);
  seq.addItem(clipX(10.0, 0.0), 1.0);

  EXPECT_DOUBLE_EQ(seq.effectiveDuration(), 2.0);
  EXPECT_NEAR(sampleX(seq, 0.5), 5.0, 1e-6);  // first clip, local 0.5
  EXPECT_NEAR(sampleX(seq, 1.5), 5.0, 1e-6);  // second clip, local 0.5
  EXPECT_NEAR(sampleX(seq, 1.0), 10.0, 1e-6); // boundary
}

TEST(PhSequenceTest, TimeScaleShortensFootprint) {
  PhSequence seq;
  seq.addItem(clipX(0.0, 10.0), 0.0, 2.0); // 2x speed -> 0.5s footprint
  EXPECT_NEAR(seq.effectiveDuration(), 0.5, 1e-6);
  EXPECT_NEAR(sampleX(seq, 0.25), 5.0, 1e-6); // local 0.5 -> 5
}

TEST(PhSequenceTest, LaterItemOverridesByPath) {
  PhSequence seq;
  seq.addItem(constClip("x", 1.0), 0.0);
  seq.addItem(constClip("x", 2.0), 0.0); // overlaps, added later -> wins
  EXPECT_NEAR(sampleX(seq, 0.0), 2.0, 1e-6);
}

TEST(PhSequenceTest, DistinctPathsCoexist) {
  PhSequence seq;
  seq.addItem(constClip("x", 1.0), 0.0);
  seq.addItem(constClip("y", 9.0), 0.0);
  auto samples = seq.sampleAll(0.0);
  EXPECT_EQ(samples.size(), 2u);
}

TEST(PhSequenceTest, InactiveBeforeStart) {
  PhSequence seq;
  seq.addItem(clipX(0.0, 10.0), 1.0); // starts at t=1
  EXPECT_TRUE(seq.sampleAll(0.5).empty());
}

TEST(PhSequenceTest, RoundTripsThroughReflection) {
  PhSequence seq;
  seq.addItem(clipX(0.0, 10.0), 0.0);
  seq.addItem(clipX(10.0, 0.0), 1.0);

  auto *ti = PhTypeRegistry::getType<PhSequence>();
  ASSERT_NE(ti, nullptr);
  PhArchive node = PhReflectionArchive::save(&seq, ti);

  PhSequence restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, ti, node));
  ASSERT_EQ(restored.items().size(), 2u);
  EXPECT_DOUBLE_EQ(restored.items()[1].start, 1.0);
  EXPECT_NEAR(sampleX(restored, 1.5), 5.0, 1e-6);
}
