#include <animation/PhAnimationClip.hpp>
#include <animation/PhKeyframe.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhAnimationComponent2d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhAnimationLayerComponent.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Clip = std::shared_ptr<PhAnimationClipResource>;

Clip asset(PhAnimationClip clip, const std::string &name = "Clip") {
  auto resource = std::make_shared<PhAnimationClipResource>();
  resource->setClip(std::move(clip));
  resource->setName(name);
  return resource;
}

// The x of `path` goes from 0 to `to` in one second.
PhAnimationClip moving(const std::string &path, double to,
                       const char *type = "Vector3f") {
  PhAnimationClip clip;
  PhAnimationTrack &track = clip.track(path, type);
  track.ensureChannels(std::string(type) == "Vector2f" ? 2 : 3);
  track.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Linear});
  track.channel(0).insertKey({1.0, to, PhKeyInterp::Linear});
  return clip;
}

struct Stage {
  PhNode3d *make(const char *name, PhNode3d *parent) {
    PhNode3d *node = scene.createNode(name);
    node->moveNodeTo(*parent);
    return node;
  }

  PhScene3d scene;
  PhNode3d *body = scene.createNode("Body");
  PhAnimationComponent3d *animation = static_cast<PhAnimationComponent3d *>(
      body->createComponent("AnimationComponent3d"));

  float x() const { return body->transform().position().x(); }
};

} // namespace

TEST(PhAnimationHostTest, MovesItsOwnNodeAndThoseBelow) {
  Stage stage;
  PhNode3d *head = stage.make("Head", stage.body);
  PhAnimationClip clip = moving("position", 10.0);
  const PhAnimationClip below = moving("Head:position", 4.0);
  clip.track("Head:position", "Vector3f") = below.tracks().front();
  // One that is not there is passed over.
  clip.track("Hat:position", "Vector3f") = below.tracks().front();
  stage.animation->setClip(asset(clip));

  stage.animation->setTime(0.5);
  stage.animation->evaluateNow();
  EXPECT_NEAR(stage.x(), 5.0f, 1e-4f);
  EXPECT_NEAR(head->transform().position().x(), 2.0f, 1e-4f);
}

TEST(PhAnimationHostTest, PlaysWithTheSceneAndSaysWhenItIsOver) {
  Stage stage;
  stage.animation->setClip(asset(moving("position", 10.0), "Slide"));
  std::vector<std::string> over;
  const auto heard = stage.animation->finished().connect(
      [&](const PhAnimationFinished &event) { over.push_back(event.clip); });

  stage.scene.start();
  EXPECT_TRUE(stage.animation->playing());
  EXPECT_EQ(stage.animation->playingClip(), "Slide");
  stage.scene.update(0.5);
  EXPECT_NEAR(stage.x(), 5.0f, 1e-4f);
  EXPECT_TRUE(over.empty());
  stage.scene.update(0.6);
  EXPECT_NEAR(stage.x(), 10.0f, 1e-4f);
  EXPECT_FALSE(stage.animation->playing());
  stage.scene.update(0.5);
  EXPECT_EQ(over, std::vector<std::string>{"Slide"});
}

// Where in the clip the playhead is, as a panel shows it, not how long it has
// played.
TEST(PhAnimationHostTest, ALoopingClipsTimeGoesRoundWithinIt) {
  Stage stage;
  PhAnimationClip clip = moving("position", 10.0);
  clip.setLoop(true);
  stage.animation->setClip(asset(clip));
  stage.scene.start();
  stage.scene.update(0.75);
  stage.scene.update(0.5);
  EXPECT_TRUE(stage.animation->playing());
  EXPECT_NEAR(stage.animation->time(), 0.25, 1e-9);
  EXPECT_NEAR(stage.x(), 2.5f, 1e-4f);
}

// What it moved is anyone's once it stands still: a gizmo, a script.
TEST(PhAnimationHostTest, StandingStillItWritesNothing) {
  Stage stage;
  stage.animation->setClip(asset(moving("position", 10.0)));
  stage.scene.start();
  stage.scene.update(2.0);
  stage.body->transform().setPosition(PhVector3f(3.0f, 0.0f, 0.0f));
  stage.scene.update(0.1);
  EXPECT_FLOAT_EQ(stage.x(), 3.0f);

  // Put somewhere, it is shown there once.
  stage.animation->setTime(0.5);
  stage.scene.update(0.1);
  EXPECT_NEAR(stage.x(), 5.0f, 1e-4f);
}

TEST(PhAnimationHostTest, GoesOverToAClipByItsName) {
  Stage stage;
  stage.animation->setClip(asset(moving("position", 0.0), "Idle"));
  stage.animation->setClips({asset(moving("position", 100.0), "Run")});
  stage.scene.start();
  stage.scene.update(0.1);

  EXPECT_FALSE(stage.animation->playClip("Fly"));
  EXPECT_EQ(stage.animation->playingClip(), "Idle");

  EXPECT_TRUE(stage.animation->playClip("Run", 0.5));
  EXPECT_EQ(stage.animation->playingClip(), "Run");
  EXPECT_EQ(stage.animation->clip().get()->name(), "Idle")
      << "what it is set to stays";
  stage.scene.update(0.25);
  EXPECT_GT(stage.x(), 0.0f);
  EXPECT_LT(stage.x(), 25.0f) << "on its way over";
  stage.scene.update(0.5);
  EXPECT_NEAR(stage.x(), 75.0f, 1e-3f);

  stage.animation->stop();
  EXPECT_EQ(stage.animation->playingClip(), "Idle");
  EXPECT_DOUBLE_EQ(stage.animation->time(), 0.0);
  EXPECT_FALSE(stage.animation->playing());
}

TEST(PhAnimationHostTest, AnEditOfTheAssetIsSeenAsItPlays) {
  Stage stage;
  const Clip clip = asset(moving("position", 10.0));
  stage.animation->setClip(clip);
  stage.scene.start();
  stage.scene.update(0.5);
  clip->setClip(moving("position", 20.0));
  stage.scene.update(0.0);
  EXPECT_NEAR(stage.x(), 10.0f, 1e-4f);
  EXPECT_NEAR(stage.animation->time(), 0.5, 1e-9) << "from where it was";
}

TEST(PhAnimationHostTest, ThePathToAnObjectIsTheOneThatFindsIt) {
  Stage stage;
  PhNode3d *arm = stage.make("Arm", stage.body);
  PhNode3d *hand = stage.make("Hand", arm);
  PhNode3d *second = stage.make("Hand", arm);
  second->setName("Hand"); // whatever the scene made of it
  PhNode3d *elsewhere = stage.scene.createNode("Tree");
  auto *part = hand->createComponent("AnimationComponent3d");
  const auto pathOf = [&](const PhObject &object) {
    return stage.animation->pathOf(object).value_or("none");
  };
  EXPECT_EQ(pathOf(*stage.body), "");
  EXPECT_EQ(pathOf(*hand), "Arm/Hand");
  EXPECT_EQ(pathOf(*part), "Arm/Hand#AnimationComponent3d");
  EXPECT_EQ(pathOf(*stage.animation), "#AnimationComponent3d");
  EXPECT_EQ(pathOf(*second), "none") << "the first one is found for it";
  EXPECT_EQ(pathOf(*elsewhere), "none");
  arm->setName("Arm:1");
  EXPECT_EQ(pathOf(*hand), "none") << "it ends the node's part of a path";
}

TEST(PhAnimationHostTest, KnowsWhatItsClipsMove) {
  Stage stage;
  PhNode3d *head = stage.make("Head", stage.body);
  stage.animation->setClip(asset(moving("position", 1.0)));
  stage.animation->setClips({asset(moving("Head:scale", 1.0))});
  EXPECT_TRUE(stage.animation->animates(*stage.body, "position"));
  EXPECT_FALSE(stage.animation->animates(*stage.body, "scale"));
  EXPECT_TRUE(stage.animation->animates(*head, "scale"));
  EXPECT_FALSE(stage.animation->animates(*head, "position"));
}

TEST(PhAnimationHostTest, WithNothingToPlayItDoesNothing) {
  Stage stage;
  stage.animation->setClips({nullptr});
  stage.scene.start();
  stage.scene.update(0.1);
  EXPECT_FALSE(stage.animation->playing());
  EXPECT_EQ(stage.animation->playingClip(), "");
  EXPECT_TRUE(stage.animation->playableClips().empty());
}

TEST(PhAnimationHostTest, KeepsWhatItWasSetTo) {
  PhAnimationComponent3d saved;
  saved.setAutoPlay(false);
  saved.setSpeed(2.0);
  saved.setFade(0.25);
  saved.setTime(0.7);
  auto *type = PhTypeRegistry::getType<PhAnimationComponent3d>();
  ASSERT_NE(type, nullptr);
  const PhArchive archive = PhReflectionArchive::save(&saved, type);
  PhAnimationComponent3d restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, type, archive));
  EXPECT_FALSE(restored.autoPlay());
  EXPECT_DOUBLE_EQ(restored.speed(), 2.0);
  EXPECT_DOUBLE_EQ(restored.fade(), 0.25);
  EXPECT_DOUBLE_EQ(restored.time(), 0.0) << "where it was is not kept";
}

TEST(PhAnimationHostTest, ALayerMovesAndFades) {
  PhSceneComposite scene;
  PhLayer *layer = scene.createLayer("Title");
  auto *animation = static_cast<PhAnimationLayerComponent *>(
      layer->createComponent("AnimationLayerComponent"));
  ASSERT_NE(animation, nullptr);
  PhAnimationClip clip = moving("position", 100.0, "Vector2f");
  clip.setKeyframe("opacity", "float", 0, {0.0, 1.0, PhKeyInterp::Linear});
  clip.setKeyframe("opacity", "float", 0, {1.0, 0.0, PhKeyInterp::Linear});
  animation->setClip(asset(clip));
  scene.start();
  scene.update(0.5);
  EXPECT_NEAR(layer->position().x(), 50.0f, 1e-3f);
  EXPECT_NEAR(layer->opacity(), 0.5f, 1e-4f);
}

TEST(PhAnimationHostTest, ANodeIn2dMoves) {
  PhScene2d scene;
  PhNode2d *node = scene.createNode("Coin");
  auto *animation = static_cast<PhAnimationComponent2d *>(
      node->createComponent("AnimationComponent2d"));
  ASSERT_NE(animation, nullptr);
  animation->setClip(asset(moving("position", 100.0, "Vector2f")));
  scene.start();
  scene.update(0.5);
  EXPECT_NEAR(node->position().x(), 50.0f, 1e-3f);
}
