#include <animation/PhAnimationClip.hpp>
#include <animation/PhKeyframe.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <memory>

#include <gtest/gtest.h>

namespace {

// position.x moves 0 -> target over 1 second.
PhAnimationClip makeXClip(double target) {
  PhAnimationClip clip;
  auto &t = clip.track("position", "Vector3f");
  t.ensureChannels(3);
  t.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Linear});
  t.channel(0).insertKey({1.0, target, PhKeyInterp::Linear});
  t.channel(1).insertKey({0.0, 0.0});
  t.channel(2).insertKey({0.0, 0.0});
  return clip;
}

std::shared_ptr<PhAnimationClipResource> makeClipResource(double target) {
  auto res = std::make_shared<PhAnimationClipResource>();
  res->setClip(makeXClip(target));
  return res;
}

} // namespace

TEST(PhAnimationResourceTest, TypeIsRegistered) {
  EXPECT_NE(PhTypeRegistry::getType<PhAnimationClipResource>(), nullptr);
}

// Said, or as long as its keys go.
TEST(PhAnimationResourceTest, ItIsAsLongAsItsKeysUnlessSaid) {
  auto res = makeClipResource(10.0);
  EXPECT_DOUBLE_EQ(res->duration(), 0.0);
  EXPECT_DOUBLE_EQ(res->length(), 1.0);
  res->setDuration(3.0);
  EXPECT_DOUBLE_EQ(res->length(), 3.0);
}

// Scenes play it on their own threads: what one of them holds stays as it was.
TEST(PhAnimationResourceTest, AnEditMakesAnotherClip) {
  auto res = makeClipResource(10.0);
  const auto before = res->clip();
  res->setLoop(true);
  EXPECT_NE(res->clip(), before);
  EXPECT_FALSE(before->loop());
  EXPECT_EQ(res->clip()->tracks().size(), 1u);

  const auto same = res->clip();
  res->setLoop(true);
  EXPECT_EQ(res->clip(), same) << "nothing changed";
}

TEST(PhAnimationResourceTest, InstanceDataRoundTrip) {
  auto res = makeClipResource(42.0);
  auto *ti = PhTypeRegistry::getType<PhAnimationClipResource>();
  ASSERT_NE(ti, nullptr);

  PhArchive node = PhReflectionArchive::save(res.get(), ti);
  PhAnimationClipResource restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, ti, node));

  ASSERT_EQ(restored.clip()->tracks().size(), 1u);
  EXPECT_EQ(restored.clip()->tracks()[0].path(), "position");
  EXPECT_DOUBLE_EQ(restored.length(), 1.0);
  auto v = restored.clip()->sampleAll(1.0);
  ASSERT_EQ(v.size(), 1u);
  auto vec = v[0].value.getAs<PhVector3f>();
  ASSERT_TRUE(vec);
  EXPECT_FLOAT_EQ(vec->x(), 42.0f);
}
