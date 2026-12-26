#include <animation/PhAnimationChannel.hpp>
#include <animation/PhAnimationClip.hpp>
#include <animation/PhAnimationValueAdapter.hpp>
#include <core/PhColor.hpp>
#include <core/PhGradient.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <render/PhVectorShape2d.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <array>
#include <cmath>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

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

TEST(PhAnimationAdapterTest, ARotationIsEasedToo) {
  auto *a = PhAnimationAdapterRegistry::find("Quaternionf");
  const double c = std::cos(std::numbers::pi_v<double> / 4.0);
  std::vector<PhAnimationChannel> ch(4);
  for (size_t i = 0; i < 4; ++i) {
    PhKeyframe key(0.0, i == 0 ? 1.0 : 0.0, PhKeyInterp::Eased);
    key.ease.easing = PhTweenEasing::EaseInQuad;
    ch[i].insertKey(key);
    ch[i].insertKey({1.0, i == 0 || i == 3 ? c : 0.0});
  }
  auto q = a->sample(ch, 0.5).getAs<PhQuaternionf>();
  ASSERT_TRUE(q);
  // A quarter of the 90 degrees.
  EXPECT_NEAR(q->z(), std::sin(std::numbers::pi_v<double> / 16.0), 1e-4);
}

namespace {

PhVariant pathOf(std::vector<PhVector2f> points) {
  auto shape = std::make_shared<PhVectorShape2d>();
  shape->setPoints(std::move(points));
  return PhVariant(std::move(shape));
}

std::shared_ptr<PhVectorShape2d> pathAt(const PhAnimationClip &clip,
                                        double time) {
  const auto samples = clip.sampleAll(time);
  return samples.empty() ? nullptr : samples[0].value.getAs<PhVectorShape2d>();
}

} // namespace

TEST(PhAnimationAdapterTest, APathIsKeyedAsAWhole) {
  auto *a = PhAnimationAdapterRegistry::find("VectorShape2d");
  ASSERT_NE(a, nullptr);
  EXPECT_TRUE(a->isWhole());

  PhVectorShape2d shape;
  PhSpline2f outline;
  outline.setInterpolation(PhSplineInterpolation::Bezier);
  for (int i = 0; i < 3; ++i) {
    PhSplineKnot2f knot(PhVector2f(0.1f * i, 0.2f));
    knot.inTangent = {-0.5f, 0.25f * i};
    knot.outTangent = {0.5f, 0.125f};
    outline.addKnot(knot);
  }
  shape.setOutline(outline);
  shape.setClosed(false);
  shape.setFadeWidth(0.25f);
  shape.setFadeGamma(2.0f);
  shape.setTessellation(7);
  const auto numbers = a->numbersOf(PhVariant::fromReference(shape));
  const auto back = a->compose(numbers).getAs<PhVectorShape2d>();
  ASSERT_TRUE(back);
  EXPECT_EQ(back->interpolation(), PhSplineInterpolation::Bezier);
  EXPECT_FALSE(back->closed());
  EXPECT_FLOAT_EQ(back->fadeWidth(), 0.25f);
  EXPECT_FLOAT_EQ(back->fadeGamma(), 2.0f);
  EXPECT_EQ(back->tessellation(), 7);
  ASSERT_EQ(back->pointCount(), 3u);
  EXPECT_EQ(back->knots()[2].position, shape.knots()[2].position);
  EXPECT_EQ(back->knots()[2].inTangent, shape.knots()[2].inTangent);
  EXPECT_EQ(back->knots()[2].outTangent, shape.knots()[2].outTangent);
}

TEST(PhAnimationAdapterTest, APathGoesFromKeyToKeyAndThroughAFile) {
  PhAnimationClip clip;
  clip.recordValue("path", "VectorShape2d", 0.0,
                   pathOf({{0, 0}, {1, 0}, {1, 1}}), PhKeyInterp::Linear);
  clip.recordValue("path", "VectorShape2d", 2.0,
                   pathOf({{0, 0}, {3, 0}, {1, 5}}));
  ASSERT_EQ(clip.tracks()[0].channels().size(), 1u);

  auto *ti = PhTypeRegistry::getType<PhAnimationClip>();
  const PhArchive saved = PhReflectionArchive::save(&clip, ti);
  PhAnimationClip restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, ti, saved));
  for (const PhAnimationClip *each : {&clip, &restored}) {
    const auto shape = pathAt(*each, 0.5);
    ASSERT_TRUE(shape);
    ASSERT_EQ(shape->pointCount(), 3u);
    EXPECT_NEAR(shape->point(1).x(), 1.5f, 1e-6f);
    EXPECT_NEAR(shape->point(2).y(), 2.0f, 1e-6f);
    EXPECT_EQ(shape->interpolation(), PhSplineInterpolation::Linear);
    EXPECT_NEAR(pathAt(*each, 5.0)->point(2).y(), 5.0f, 1e-6f);
  }
  // A key with nothing in it is none to be drawn, and no harm.
  PhAnimationClip empty;
  empty.setKeyframe("path", "VectorShape2d", 0, PhKeyframe(0.0, 0.0));
  EXPECT_FALSE(empty.sampleAll(0.0)[0].value.isValid());
}

TEST(PhAnimationAdapterTest, AGradientIsKeyedAsAWhole) {
  const auto of = [](std::vector<PhGradientStop> stops) {
    return PhVariant(std::make_shared<PhGradient>(std::move(stops)));
  };
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 0.5f);
  PhAnimationClip clip;
  clip.recordValue("paint", "Gradient", 0.0, of({{0.0f, red}, {0.5f, blue}}),
                   PhKeyInterp::Linear);
  clip.recordValue("paint", "Gradient", 2.0, of({{0.2f, blue}, {1.0f, red}}),
                   PhKeyInterp::Linear);
  clip.recordValue("paint", "Gradient", 3.0, of({{0.0f, blue}}));
  ASSERT_EQ(clip.tracks()[0].channels().size(), 1u);

  auto *ti = PhTypeRegistry::getType<PhAnimationClip>();
  PhAnimationClip restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, ti,
                                        PhReflectionArchive::save(&clip, ti)));
  for (const PhAnimationClip *each : {&clip, &restored}) {
    const auto at = [&](double time) {
      const PhVariant value = each->sampleAll(time)[0].value;
      const auto gradient = value.getAs<PhGradient>();
      return gradient ? gradient->stops() : std::vector<PhGradientStop>();
    };
    const auto middle = at(1.0);
    ASSERT_EQ(middle.size(), 2u);
    EXPECT_NEAR(middle[0].position, 0.1f, 1e-6f);
    EXPECT_NEAR(middle[1].position, 0.75f, 1e-6f);
    EXPECT_NEAR(middle[0].color.r, 0.5f, 1e-6f);
    EXPECT_NEAR(middle[0].color.a, 0.75f, 1e-6f);
    // One with fewer stops is come to as well.
    EXPECT_EQ(at(2.9).size(), 2u);
    EXPECT_EQ(at(3.0).size(), 1u);
  }
}

// A stop more in the next key grows out of the colours there are, and one less
// goes back into them: nothing jumps, not at the keys either.
TEST(PhAnimationAdapterTest, AGradientGrowsAStop) {
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 1.0f),
      green(0.0f, 1.0f, 0.0f, 1.0f), white(1.0f, 1.0f, 1.0f, 1.0f);
  using Stops = std::vector<PhGradientStop>;
  const auto moved = [](const Stops &from, const Stops &to, double time) {
    PhAnimationClip clip;
    const auto key = [&clip](double at, const Stops &stops) {
      clip.recordValue("paint", "Gradient", at,
                       PhVariant(std::make_shared<PhGradient>(stops)),
                       PhKeyInterp::Linear);
    };
    key(0.0, from);
    key(1.0, to);
    const PhVariant value = clip.sampleAll(time)[0].value;
    return *value.getAs<PhGradient>();
  };
  const auto off = [](const PhGradient &a, const PhGradient &b) {
    float most = 0.0f;
    for (int i = 0; i <= 200; ++i) {
      const float at = (static_cast<float>(i) + 0.37f) / 201.0f;
      const PhColor x = a.color(at), y = b.color(at);
      most = std::max({most, std::abs(x.r - y.r), std::abs(x.g - y.g),
                       std::abs(x.b - y.b), std::abs(x.a - y.a)});
    }
    return most;
  };

  // The others stay where they are while it comes.
  const Stops two{{0.0f, red}, {1.0f, blue}};
  const Stops three{{0.0f, red}, {0.25f, green}, {1.0f, blue}};
  const PhGradient half = moved(two, three, 0.5);
  ASSERT_EQ(half.stops().size(), 3u);
  EXPECT_FLOAT_EQ(half.stops()[0].position, 0.0f);
  EXPECT_FLOAT_EQ(half.stops()[1].position, 0.25f);
  EXPECT_FLOAT_EQ(half.stops()[2].position, 1.0f);
  EXPECT_NEAR(half.stops()[1].color.r, 0.375f, 1e-5f);
  EXPECT_NEAR(half.stops()[1].color.g, 0.5f, 1e-5f);
  EXPECT_NEAR(half.stops()[1].color.b, 0.125f, 1e-5f);

  // Whatever the two have: beyond the ends, an edge, one only, all moved.
  const std::vector<Stops> all{
      two,
      three,
      {{0.4f, white}},
      {{0.3f, green}, {0.6f, red}},
      {{0.0f, red}, {0.5f, red}, {0.5f, blue}, {1.0f, blue}},
      {{0.0f, red}, {0.5f, red}, {0.5f, green}, {0.5f, blue}, {1.0f, blue}},
      {{0.1f, blue}, {0.2f, green}, {0.7f, white}, {0.8f, red}, {0.9f, green}}};
  for (size_t i = 0; i < all.size(); ++i)
    for (size_t j = 0; j < all.size(); ++j) {
      EXPECT_LT(off(moved(all[i], all[j], 0.0), PhGradient(all[i])), 1e-6f);
      EXPECT_LT(off(moved(all[i], all[j], 1e-5), PhGradient(all[i])), 5e-3f)
          << i << " to " << j;
      EXPECT_LT(off(moved(all[i], all[j], 1.0 - 1e-5), PhGradient(all[j])),
                5e-3f)
          << i << " to " << j;
    }

  // As they come where there are too many to look for the nearest.
  Stops many;
  for (int i = 0; i < 70000; ++i)
    many.push_back({static_cast<float>(i) / 70000.0f, i % 2 ? red : blue});
  EXPECT_EQ(moved(two, many, 0.5).stops().size(), many.size());
}

// Among other values by name it is plain data, which a file and a script have.
TEST(PhAnimationAdapterTest, AGradientIsPlainAmongOtherValues) {
  const PhGradient gradient({{0.0f, PhColor(1.0f, 0.0f, 0.0f, 1.0f)},
                             {0.5f, PhColor(0.0f, 1.0f, 0.0f, 0.5f)},
                             {0.5f, PhColor(0.0f, 0.0f, 1.0f, 1.0f)}});
  const PhArchive saved = PhArchive::fromVariant(gradient.toPlain());
  const auto restored =
      PhGradient::fromPlain(PhArchive::fromJson(saved.toJson()).toVariant());
  ASSERT_TRUE(restored);
  EXPECT_EQ(*restored, gradient);
  EXPECT_EQ(
      PhGradient::fromPlain(PhVariant(std::make_shared<PhGradient>(gradient))),
      gradient);
  const auto of = [](const char *json) {
    return PhGradient::fromPlain(PhArchive::fromJson(json).toVariant());
  };
  const auto listed = of(R"({"stops":[{"position":2,"color":[1,0.5,0]},)"
                         R"({"position":"far","color":[1,1,1]},)"
                         R"({"position":0,"color":"red"}]})");
  ASSERT_TRUE(listed);
  ASSERT_EQ(listed->stops().size(), 1u);
  EXPECT_FLOAT_EQ(listed->stops()[0].position, 1.0f);
  EXPECT_EQ(listed->stops()[0].color, PhColor(1.0f, 0.5f, 0.0f, 1.0f));
  for (const char *none : {"1", "[]", "{}", R"({"stops":[]})",
                           R"({"stops":{"position":0}})", R"("red")"})
    EXPECT_FALSE(of(none)) << none;
}

// The many keys of a model or a take say nothing of what they do not use.
TEST(PhAnimationAdapterTest, AFileHasTheEaseOfOnlyAnEasedKey) {
  PhAnimationClip clip;
  clip.setKeyframe("level", "float", 0, PhKeyframe(0.0, 1.0));
  auto *ti = PhTypeRegistry::getType<PhAnimationClip>();
  std::string text = PhReflectionArchive::save(&clip, ti).toJson();
  EXPECT_EQ(text.find("ease"), std::string::npos) << text;
  EXPECT_EQ(text.find("numbers"), std::string::npos) << text;

  PhKeyframe key(0.0, 1.0, PhKeyInterp::Eased);
  key.ease.easing = PhTweenEasing::EaseOutBounce;
  key.ease.arrive = {0.5f, 2.0f};
  clip.setKeyframe("level", "float", 0, key);
  const PhArchive saved = PhReflectionArchive::save(&clip, ti);
  text = saved.toJson();
  EXPECT_NE(text.find("EaseOutBounce"), std::string::npos) << text;
  PhAnimationClip restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, ti, saved));
  const PhKeyframe &back = restored.tracks()[0].channels()[0].keys()[0];
  EXPECT_EQ(back.interp, PhKeyInterp::Eased);
  EXPECT_EQ(back.ease, key.ease);
}

// Keying a property again where it has a key is a new value, not a new way to
// the next one.
TEST(PhAnimationAdapterTest, AKeyGivenAnotherValueKeepsItsEase) {
  PhAnimationClip clip;
  PhKeyframe key(1.0, 1.0, PhKeyInterp::Eased);
  key.ease.easing = PhTweenEasing::EaseOutBounce;
  clip.setKeyframe("level", "float", 0, key);
  clip.recordValue("level", "float", 1.0, PhVariant(3.0));
  const PhKeyframe &now = clip.tracks()[0].channels()[0].keys()[0];
  EXPECT_DOUBLE_EQ(now.value, 3.0);
  EXPECT_EQ(now.interp, PhKeyInterp::Eased);
  EXPECT_EQ(now.ease, key.ease);
  clip.recordValue("level", "float", 1.0, PhVariant(3.0), PhKeyInterp::Linear);
  EXPECT_EQ(now.interp, PhKeyInterp::Linear);
}
