#include <animation/PhAnimationClip.hpp>
#include <animation/PhKeyframe.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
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

TEST(PhAnimationResourceTest, DurationFromClip) {
  auto res = makeClipResource(10.0);
  EXPECT_DOUBLE_EQ(res->duration(), 1.0);
}

TEST(PhAnimationResourceTest, SharedClipDrivesComponent) {
  PhScene3d scene;
  auto *target = scene.createNode("Cube");
  target->setId("cube");
  auto *host = scene.createNode("Anim");
  auto *player = static_cast<PhAnimationComponent3d *>(
      host->createComponent("AnimationComponent3d"));

  auto res = makeClipResource(100.0);
  player->setClipResource(PhRef<PhAnimationClipResource>(res));
  player->setTargetId("cube");

  player->setTime(0.5);
  player->evaluateNow();
  EXPECT_NEAR(target->transform().position().x(), 50.0f, 1e-4);
}

TEST(PhAnimationResourceTest, ResourceOverridesEmbeddedClip) {
  PhScene3d scene;
  auto *target = scene.createNode("Cube");
  target->setId("cube");
  auto *host = scene.createNode("Anim");
  auto *player = static_cast<PhAnimationComponent3d *>(
      host->createComponent("AnimationComponent3d"));

  player->setClip(makeXClip(10.0)); // embedded
  auto res = makeClipResource(100.0);
  player->setClipResource(PhRef<PhAnimationClipResource>(res)); // wins
  player->setTargetId("cube");

  player->setTime(1.0);
  player->evaluateNow();
  EXPECT_NEAR(target->transform().position().x(), 100.0f, 1e-4);

  // Clearing the resource falls back to the embedded clip.
  player->setClipResource(PhRef<PhAnimationClipResource>(nullptr));
  player->setTargetId("cube");
  player->evaluateNow();
  EXPECT_NEAR(target->transform().position().x(), 10.0f, 1e-4);
}

TEST(PhAnimationResourceTest, InstanceDataRoundTrip) {
  auto res = makeClipResource(42.0);
  auto *ti = PhTypeRegistry::getType<PhAnimationClipResource>();
  ASSERT_NE(ti, nullptr);

  PhArchive node = PhReflectionArchive::save(res.get(), ti);
  PhAnimationClipResource restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, ti, node));

  ASSERT_EQ(restored.clip().tracks().size(), 1u);
  EXPECT_EQ(restored.clip().tracks()[0].path(), "position");
  EXPECT_DOUBLE_EQ(restored.duration(), 1.0);
  auto v = restored.clip().sampleAll(1.0);
  ASSERT_EQ(v.size(), 1u);
  auto vec = v[0].value.getAs<PhVector3f>();
  ASSERT_TRUE(vec);
  EXPECT_FLOAT_EQ(vec->x(), 42.0f);
}
