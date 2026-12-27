#include <animation/PhAnimationClip.hpp>
#include <animation/PhPreviewValues.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <math/PhVector.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhAnimationPreview.hpp>
#include <scene/PhSceneObjectDirectory.hpp>

#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace {

PhVariant vector(float x, float y, float z) {
  return PhVariant(std::make_shared<PhVector3f>(x, y, z));
}

// The body stands at (1, 2, 3); its clip has x go from 0 to 10 in one second.
class PhAnimationPreviewTest : public ::testing::Test {
protected:
  void SetUp() override {
    body->transform().setPosition({1.0f, 2.0f, 3.0f});
    PhAnimationClip keys;
    keys.recordValue("position", "Vector3f", 0.0, vector(0, 0, 0),
                     PhKeyInterp::Linear);
    keys.recordValue("position", "Vector3f", 1.0, vector(10, 0, 0),
                     PhKeyInterp::Linear);
    clip->setClip(std::move(keys));
    animation->setClip(PhRef<PhAnimationResource>(clip));
  }

  std::unique_ptr<PhSetPropertyCommand> set(const char *property,
                                            PhVariant value) {
    return std::make_unique<PhSetPropertyCommand>(body, property,
                                                  std::move(value));
  }
  PhVector3f at() const { return body->transform().position(); }

  PhScene3d scene;
  PhNode3d *body = scene.createNode("Body");
  PhAnimationComponent3d *animation = static_cast<PhAnimationComponent3d *>(
      body->createComponent("AnimationComponent3d"));
  std::shared_ptr<PhAnimationClipResource> clip =
      std::make_shared<PhAnimationClipResource>();
  PhAnimationPreview &preview = scene.animationPreview();
};

} // namespace

TEST_F(PhAnimationPreviewTest, WhatIsShownIsNotWhatIsSaved) {
  const PhArchive before = scene.saveArchive();
  preview.show(*animation, 0.5);
  EXPECT_NEAR(at().x(), 5.0f, 1e-4f);
  EXPECT_TRUE(scene.saveArchive() == before);
  preview.show(*animation, 0.7);
  EXPECT_TRUE(scene.saveArchive() == before);

  preview.end();
  EXPECT_EQ(at(), PhVector3f(1.0f, 2.0f, 3.0f));
  EXPECT_EQ(body->previewValues(), nullptr);
  EXPECT_TRUE(scene.saveArchive() == before);
}

// It is seen until the clip is shown again, and still of the object.
TEST_F(PhAnimationPreviewTest, AnEditIsOfTheObjectsOwnValue) {
  preview.show(*animation, 0.5);
  auto edit = set("position", vector(7, 8, 9));
  edit->execute();
  EXPECT_EQ(at(), PhVector3f(7.0f, 8.0f, 9.0f));
  edit->forEachEdit([](PhObject &, const std::string &, const PhVariant &before,
                       const PhVariant &own) {
    EXPECT_NEAR(before.getAs<PhVector3f>()->x(), 5.0f, 1e-4f);
    EXPECT_EQ(*own.getAs<PhVector3f>(), PhVector3f(1.0f, 2.0f, 3.0f));
  });
  preview.show(*animation, 0.5);
  EXPECT_NEAR(at().x(), 5.0f, 1e-4f);
  preview.end();
  EXPECT_EQ(at(), PhVector3f(7.0f, 8.0f, 9.0f));

  edit->undo();
  EXPECT_EQ(at(), PhVector3f(1.0f, 2.0f, 3.0f));
  edit->execute();
  EXPECT_EQ(at(), PhVector3f(7.0f, 8.0f, 9.0f));
}

TEST_F(PhAnimationPreviewTest, AnEditOfAnythingElseStays) {
  preview.show(*animation, 0.5);
  set("scale", vector(2, 2, 2))->execute();
  preview.end();
  EXPECT_EQ(body->transform().scale(), PhVector3f(2.0f, 2.0f, 2.0f));
}

// With the key that is made of an edit, the object keeps its own: held already
// or not, looked at still or not.
TEST_F(PhAnimationPreviewTest, WhatWasKeyedIsNoEditOfTheObject) {
  preview.show(*animation, 0.5);
  for (const std::string property : {"position", "scale"}) {
    const PhVector3f was =
        *PhPreviewValues::own(*body, property).getAs<PhVector3f>();
    const auto own = [&] {
      return *PhPreviewValues::own(*body, property).getAs<PhVector3f>();
    };
    auto edit = set(property.c_str(), vector(4, 5, 6));
    edit->execute();
    auto keep = PhAnimationPreview::keepOwnCommand(
        *body, property, PhVariant(std::make_shared<PhVector3f>(was)));
    keep->execute();
    EXPECT_EQ(own(), was);
    EXPECT_EQ(*body->getProperty(property).getAs<PhVector3f>(),
              PhVector3f(4.0f, 5.0f, 6.0f))
        << "still seen";
    keep->undo();
    edit->undo();
    EXPECT_EQ(own(), was);

    preview.end();
    edit->execute();
    keep->execute();
    EXPECT_EQ(own(), was) << "done again once it is over";
    preview.show(*animation, 0.5);
  }
}

// Two names for one thing. It goes on from the turn the angles are in.
TEST_F(PhAnimationPreviewTest, ATurnReadsAsItsAngles) {
  body->setEulerAngles({0.0f, 270.0f, 0.0f});
  PhNode3d turned;
  turned.setEulerAngles({0.0f, 45.0f, 0.0f});
  const PhVariant angles = PhPreviewValues::readAs(
      *body, "rotation",
      PhVariant(std::make_shared<PhQuaternionf>(turned.transform().rotation())),
      "eulerAngles");
  EXPECT_NEAR(angles.getAs<PhVector3f>()->y(), 405.0f, 1e-2f);
  EXPECT_NEAR(body->eulerAngles().y(), 270.0f, 1e-3f);
}

// What was done before the clip was looked at is undone under it.
TEST_F(PhAnimationPreviewTest, AnEarlierEditIsUndoneUnderIt) {
  auto edit = set("position", vector(9, 9, 9));
  edit->execute();
  preview.show(*animation, 0.5);
  edit->undo();
  EXPECT_NEAR(at().x(), 5.0f, 1e-4f) << "still the clip's";
  preview.end();
  EXPECT_EQ(at(), PhVector3f(1.0f, 2.0f, 3.0f));
}

TEST_F(PhAnimationPreviewTest, WhatTheClipNoLongerMovesGoesBack) {
  preview.show(*animation, 0.5);
  clip->setTracks({});
  preview.show(*animation, 0.5);
  EXPECT_EQ(at(), PhVector3f(1.0f, 2.0f, 3.0f));
  EXPECT_FALSE(PhPreviewValues::holds(*body, "position"));
}

TEST_F(PhAnimationPreviewTest, TheSceneStartsFromItsOwn) {
  animation->setAutoPlay(false);
  preview.show(*animation, 0.5);
  scene.start();
  EXPECT_FALSE(preview.isShowing());
  EXPECT_EQ(at(), PhVector3f(1.0f, 2.0f, 3.0f));
}

namespace {

// A Timeline that has x of the body go from 0 to 10 between the seconds 1 and
// 2, and the prop active between 1 and 3.
class PhTimelinePreviewTest : public PhAnimationPreviewTest {
protected:
  void SetUp() override {
    PhAnimationPreviewTest::SetUp();
    timeline->setAutoPlay(false);
    PhTimeline tl;
    auto &moves = tl.addTrack(PhTimelineTrackKind::Animation);
    moves.target = body->id();
    auto &move = moves.clips.emplace_back();
    move.start = 1.0;
    move.animation = *clip->clip();
    auto &shows = tl.addTrack(PhTimelineTrackKind::Activation);
    auto &show = shows.clips.emplace_back();
    show.start = 1.0;
    show.duration = 2.0;
    show.reference = prop->id();
    timeline->setTimeline(tl);
    timeline->player().setClock([this] { return clock; });
  }

  static PhTimelineComponent3d *timelineOn(PhNode3d *node) {
    return static_cast<PhTimelineComponent3d *>(
        node->createComponent("TimelineComponent3d"));
  }
  void look(double time) {
    timeline->setTime(time);
    timeline->evaluateNow();
  }
  void expectItsOwn() {
    EXPECT_FALSE(preview.isShowing());
    EXPECT_EQ(at(), PhVector3f(1.0f, 2.0f, 3.0f));
    EXPECT_TRUE(prop->isActive());
  }

  double clock = 0.0;
  PhNode3d *prop = scene.createNode("Prop");
  PhTimelineComponent3d *timeline = timelineOn(scene.createNode("Show"));
};

} // namespace

TEST_F(PhTimelinePreviewTest, WhatIsShownIsNotWhatIsSaved) {
  const PhArchive before = scene.saveArchive();
  look(1.5);
  EXPECT_EQ(preview.shown(), timeline);
  EXPECT_NEAR(at().x(), 5.0f, 1e-4f);
  EXPECT_TRUE(prop->isActive());
  look(4.0);
  EXPECT_FALSE(prop->isActive());
  EXPECT_TRUE(buildSceneObjectDirectory(scene).findObject(prop->id())->active);
  EXPECT_TRUE(scene.saveArchive() == before);
  preview.end();
  expectItsOwn();
}

// As if it had played up to there, wherever it was looked at before.
TEST_F(PhTimelinePreviewTest, BetweenItsClipsItIsAsTheyLeaveIt) {
  look(1.5);
  look(2.5);
  EXPECT_NEAR(at().x(), 10.0f, 1e-4f);
  look(2.6);
  EXPECT_NEAR(at().x(), 10.0f, 1e-4f) << "though they were over before";
  look(0.5);
  EXPECT_EQ(at(), PhVector3f(1.0f, 2.0f, 3.0f)) << "not moved yet";
}

TEST_F(PhTimelinePreviewTest, WhatItNoLongerActivatesIsBack) {
  look(0.5);
  EXPECT_FALSE(prop->isActive());
  PhTimeline tl = timeline->timeline();
  auto tracks = tl.tracks();
  tracks.pop_back();
  tl.setTracks(tracks);
  timeline->setTimeline(tl);
  look(0.5);
  EXPECT_TRUE(prop->isActive());
}

// Tried by a script or an agent: seen as it plays and where it pauses, and gone
// when it is stopped.
TEST_F(PhTimelinePreviewTest, PlayedWhileTheSceneIsStoppedItIsOnlyShown) {
  scene.load();
  const PhArchive before = scene.saveArchive();
  timeline->play();
  scene.updateContent();
  clock = 1.5;
  scene.updateContent();
  EXPECT_NEAR(at().x(), 5.0f, 1e-4f);
  timeline->pause();
  scene.updateContent();
  EXPECT_NEAR(at().x(), 5.0f, 1e-4f);
  EXPECT_TRUE(scene.saveArchive() == before);
  timeline->stop();
  scene.updateContent();
  expectItsOwn();
  scene.updateContent();
  expectItsOwn();

  timeline->play();
  scene.updateContent();
  clock = 4.0;
  scene.updateContent();
  timeline->pause();
  preview.end();
  scene.updateContent();
  expectItsOwn();
  timeline->play();
  scene.updateContent();
  EXPECT_NEAR(at().x(), 10.0f, 1e-4f) << "what is over by then, too";
  timeline->stop();
  scene.updateContent();
  expectItsOwn();
}

// One it plays sets things by itself too.
TEST_F(PhTimelinePreviewTest, SoIsWhatATimelineInItMoves) {
  auto *whole = timelineOn(scene.createNode("Whole"));
  whole->setAutoPlay(false);
  PhTimeline tl;
  auto &parts = tl.addTrack(PhTimelineTrackKind::Timeline);
  auto &part = parts.clips.emplace_back();
  part.duration = 4.0;
  part.reference = timeline->id();
  whole->setTimeline(tl);
  whole->player().setClock([this] { return clock; });
  scene.load();
  for (const double time : {1.5, 1.5, 2.5, 2.5}) {
    whole->setTime(time);
    whole->evaluateNow();
    EXPECT_NEAR(at().x(), time < 2.0 ? 5.0f : 10.0f, 1e-4f);
  }
  preview.end();
  expectItsOwn();
  whole->setTime(0.0);
  whole->play();
  scene.updateContent();
  clock = 1.5;
  scene.updateContent();
  EXPECT_NEAR(at().x(), 5.0f, 0.6f) << "a little later, for its part";
  EXPECT_EQ(preview.shown(), whole);
  whole->stop();
  for (int i = 0; i < 3; ++i)
    scene.updateContent();
  expectItsOwn();
}

// Two timelines within one, the first of which has the other within it too.
TEST_F(PhTimelinePreviewTest, ATimelineInItThatIsOverIsAsItEnded) {
  auto *inner = timelineOn(scene.createNode("Inner"));
  auto *whole = timelineOn(scene.createNode("Whole"));
  const auto plays = [this](PhTimelineComponent3d *outer,
                            const PhTimelineComponent3d *part, double start,
                            double duration) {
    PhTimeline tl = outer->timeline();
    if (tl.tracks().empty())
      tl.addTrack(PhTimelineTrackKind::Timeline);
    auto tracks = tl.tracks();
    auto &placed = tracks[0].clips.emplace_back();
    placed.start = start;
    placed.duration = duration;
    placed.reference = part->id();
    tl.setTracks(tracks);
    outer->setAutoPlay(false);
    outer->setTimeline(tl);
    outer->player().setClock([this] { return clock; });
  };
  plays(inner, timeline, 0.0, 1.5);
  plays(whole, inner, 1.0, 2.0);
  scene.load();
  const auto lookAt = [&](double time) {
    whole->setTime(time);
    whole->evaluateNow();
  };
  for (const double time : {4.0, 4.0, 5.0}) {
    lookAt(time);
    EXPECT_NEAR(at().x(), 5.0f, 1e-4f) << "cut off half way, at " << time;
    EXPECT_FALSE(prop->isActive());
  }
  lookAt(0.5);
  EXPECT_EQ(at(), PhVector3f(1.0f, 2.0f, 3.0f));
  EXPECT_FALSE(prop->isActive());
  preview.end();
  expectItsOwn();

  // The one that ended last has the say.
  PhTimeline tl = whole->timeline();
  auto &moves = tl.addTrack(PhTimelineTrackKind::Animation);
  moves.target = body->id();
  auto &move = moves.clips.emplace_back();
  move.animation.recordValue("position", "Vector3f", 0.0, vector(-7, 0, 0));
  move.duration = 2.0;
  whole->setTimeline(tl);
  lookAt(4.0);
  EXPECT_NEAR(at().x(), 5.0f, 1e-4f);
  auto tracks = tl.tracks();
  tracks[1].clips[0].start = 1.5;
  tl.setTracks(tracks);
  whole->setTimeline(tl);
  lookAt(4.0);
  EXPECT_NEAR(at().x(), -7.0f, 1e-4f);
  preview.end();
  expectItsOwn();
}

TEST_F(PhTimelinePreviewTest, RemovedItLeavesTheSceneAsItWas) {
  scene.load();
  look(1.5);
  timeline->node()->removeComponent(timeline);
  scene.flushPendingDeletions();
  expectItsOwn();
}

TEST_F(PhTimelinePreviewTest, InASceneThatRunsItIsTheScene) {
  timeline->play();
  look(1.5);
  scene.start();
  expectItsOwn();
  timeline->setTime(1.5);
  timeline->evaluateNow();
  EXPECT_NEAR(at().x(), 5.0f, 1e-4f);
  EXPECT_FALSE(preview.isShowing());
}
