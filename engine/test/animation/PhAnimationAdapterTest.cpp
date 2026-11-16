#include <animation/PhAnimationChannel.hpp>
#include <animation/PhAnimationClip.hpp>
#include <animation/PhAnimationValueAdapter.hpp>
#include <core/PhColor.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <array>
#include <cmath>
#include <memory>
#include <numbers>

#include <gtest/gtest.h>

TEST(PhAnimationAdapterTest, ScalarFallbackForUnknownType) {
  auto *a = PhAnimationAdapterRegistry::find("SomethingUnregistered");
  EXPECT_EQ(a, nullptr);
  EXPECT_NE(PhAnimationAdapterRegistry::scalarFallback(), nullptr);
}

TEST(PhAnimationAdapterTest, Vec3DecomposeCompose) {
  auto *a = PhAnimationAdapterRegistry::find("Vector3f");
  ASSERT_NE(a, nullptr);
  ASSERT_EQ(a->channelCount(), 3);

  PhVariant v(std::make_shared<PhVector3f>(1.0f, 2.0f, 3.0f));
  std::array<double, 3> out{};
  a->decompose(v, out);
  EXPECT_DOUBLE_EQ(out[0], 1.0);
  EXPECT_DOUBLE_EQ(out[1], 2.0);
  EXPECT_DOUBLE_EQ(out[2], 3.0);

  std::array<double, 3> in{4.0, 5.0, 6.0};
  auto composed = a->compose(in);
  auto vec = composed.getAs<PhVector3f>();
  ASSERT_TRUE(vec);
  EXPECT_FLOAT_EQ(vec->x(), 4.0f);
  EXPECT_FLOAT_EQ(vec->y(), 5.0f);
  EXPECT_FLOAT_EQ(vec->z(), 6.0f);
}

TEST(PhAnimationAdapterTest, ColorDecomposeCompose) {
  auto *a = PhAnimationAdapterRegistry::find("Color");
  ASSERT_NE(a, nullptr);
  ASSERT_EQ(a->channelCount(), 4);
  PhVariant v(std::make_shared<PhColor>(0.1f, 0.2f, 0.3f, 0.4f));
  std::array<double, 4> out{};
  a->decompose(v, out);
  EXPECT_NEAR(out[0], 0.1, 1e-6);
  EXPECT_NEAR(out[3], 0.4, 1e-6);
}

TEST(PhAnimationAdapterTest, BoolStep) {
  auto *a = PhAnimationAdapterRegistry::find("bool");
  ASSERT_NE(a, nullptr);
  std::array<double, 1> hi{0.7};
  std::array<double, 1> lo{0.3};
  EXPECT_TRUE(a->compose(hi).toBool());
  EXPECT_FALSE(a->compose(lo).toBool());

  std::array<double, 1> out{};
  a->decompose(PhVariant(true), out);
  EXPECT_DOUBLE_EQ(out[0], 1.0);
}

TEST(PhAnimationAdapterTest, QuaternionSlerpTakesShortestArc) {
  auto *a = PhAnimationAdapterRegistry::find("Quaternionf");
  ASSERT_NE(a, nullptr);

  // Channels [w, x, y, z]: identity at t=0, 90deg about Z at t=1.
  const double c = std::cos(std::numbers::pi_v<double> / 4.0); // 0.7071
  std::vector<PhAnimationChannel> ch(4);
  ch[0].insertKey({0.0, 1.0, PhKeyInterp::Linear});
  ch[0].insertKey({1.0, c, PhKeyInterp::Linear});
  ch[1].insertKey({0.0, 0.0, PhKeyInterp::Linear});
  ch[1].insertKey({1.0, 0.0, PhKeyInterp::Linear});
  ch[2].insertKey({0.0, 0.0, PhKeyInterp::Linear});
  ch[2].insertKey({1.0, 0.0, PhKeyInterp::Linear});
  ch[3].insertKey({0.0, 0.0, PhKeyInterp::Linear});
  ch[3].insertKey({1.0, c, PhKeyInterp::Linear});

  auto q = a->sample(ch, 0.5).getAs<PhQuaternionf>();
  ASSERT_TRUE(q);
  // Halfway is a 45deg rotation about Z: w=cos(22.5), z=sin(22.5).
  EXPECT_NEAR(q->w(), std::cos(std::numbers::pi_v<double> / 8.0), 1e-4);
  EXPECT_NEAR(q->z(), std::sin(std::numbers::pi_v<double> / 8.0), 1e-4);
  EXPECT_NEAR(q->x(), 0.0, 1e-5);
  EXPECT_NEAR(q->y(), 0.0, 1e-5);
}

TEST(PhAnimationAdapterTest, ClipRoundTripsThroughReflection) {
  PhAnimationClip clip;
  clip.setLoop(true);
  clip.setDuration(3.0);
  auto &track = clip.track("position", "Vector3f");
  track.ensureChannels(3);
  track.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Linear});
  track.channel(0).insertKey({2.0, 10.0, PhKeyInterp::Linear});
  track.channel(1).insertKey({0.0, 1.0, PhKeyInterp::Bezier});
  track.channel(2).insertKey({0.0, -5.0, PhKeyInterp::Constant});

  auto *ti = PhTypeRegistry::getType<PhAnimationClip>();
  ASSERT_NE(ti, nullptr);

  PhArchive node = PhReflectionArchive::save(&clip, ti);

  PhAnimationClip restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, ti, node));

  EXPECT_EQ(restored.loop(), true);
  EXPECT_DOUBLE_EQ(restored.duration(), 3.0);
  ASSERT_EQ(restored.tracks().size(), 1u);
  EXPECT_EQ(restored.tracks()[0].path(), "position");
  EXPECT_EQ(restored.tracks()[0].typeName(), "Vector3f");

  // Behaviour is preserved: sample the vector channels at a few times.
  for (double t : {0.0, 0.5, 1.0, 2.0}) {
    auto original = clip.sampleAll(t);
    auto again = restored.sampleAll(t);
    ASSERT_EQ(original.size(), again.size());
    auto v0 = original[0].value.getAs<PhVector3f>();
    auto v1 = again[0].value.getAs<PhVector3f>();
    ASSERT_TRUE(v0);
    ASSERT_TRUE(v1);
    EXPECT_FLOAT_EQ(v0->x(), v1->x());
    EXPECT_FLOAT_EQ(v0->y(), v1->y());
    EXPECT_FLOAT_EQ(v0->z(), v1->z());
  }
}
