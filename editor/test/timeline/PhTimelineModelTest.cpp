#include "timeline/PhTimelineModel.hpp"

#include "PhEditor.hpp"
#include "common/PhSelectionModel.hpp"
#include <PhEngine.hpp>
#include <animation/PhAnimationClip.hpp>
#include <animation/PhKeyframe.hpp>
#include <animation/PhTimeline.hpp>
#include <command/PhCommandServer.hpp>
#include <math/PhVector.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>

#include <QCoreApplication>
#include <QVariantMap>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::getInstance()), true);
} // namespace

namespace {

// position.x ramps 0 -> 10 over 2 seconds; y and z stay at 0.
PhAnimationClip positionClip() {
  PhAnimationClip clip;
  auto &track = clip.track("position", "Vector3f");
  track.ensureChannels(3);
  track.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Linear});
  track.channel(0).insertKey({2.0, 10.0, PhKeyInterp::Linear});
  track.channel(1).insertKey({0.0, 0.0});
  track.channel(2).insertKey({0.0, 0.0});
  return clip;
}

QVariantMap trackAt(const PhTimelineModel &model, int track) {
  return model.tracks().value(track).toMap();
}

// The properties an Animation track's rows show, and the keys on one.
QVariantList propertiesOf(const PhTimelineModel &model, int track) {
  return trackAt(model, track)["properties"].toList();
}

QVariantList keysOf(const PhTimelineModel &model, int track,
                    const QString &path) {
  for (const QVariant &p : propertiesOf(model, track))
    if (p.toMap()["path"].toString() == path)
      return p.toMap()["keys"].toList();
  return {};
}

bool listsId(const QVariantList &candidates, const std::string &id) {
  for (const QVariant &c : candidates)
    if (c.toMap()["id"].toString().toStdString() == id)
      return true;
  return false;
}

class PhTimelineModelTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::getInstance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    scenes = PhEngine::getInstance().findSubsystem<PhSceneServer>();
    commands = PhEngine::getInstance().findSubsystem<PhCommandServer>();
    ASSERT_NE(scenes, nullptr);
    ASSERT_NE(commands, nullptr);
    scene = std::make_shared<PhScene3d>();
    cube = scene->createNode("Cube");
    other = scene->createNode("Other");
  }

  void TearDown() override {
    if (registered)
      scenes->unregisterScene(sceneName);
  }

  // Registered, its runtime stepped by hand: an edit, the snapshot after it
  // and the queued publish all land in settle().
  void open() {
    ASSERT_TRUE(scenes->registerScene(sceneName, scene));
    registered = true;
    runtime = scenes->getRuntimeForSceneId(scene->getId());
    ASSERT_NE(runtime, nullptr);
    model.setCommandServer(commands);
  }

  void select(PhNode3d *node) {
    PhSelectionModel selection;
    selection.pick(PhSelectionModel::Kind::Node, scene->getId(),
                   std::vector<std::string>{node->getId()},
                   PhSelectOp::Replace);
    model.setSelection(selection.current());
    settle();
  }

  void settle() {
    for (int i = 0; i < 3; ++i) {
      runtime->flush();
      QCoreApplication::processEvents();
    }
  }

  const char *sceneName = "timeline-model-test";
  PhSceneServer *scenes = nullptr;
  PhCommandServer *commands = nullptr;
  std::shared_ptr<PhScene3d> scene;
  std::shared_ptr<PhSceneRuntime> runtime;
  PhNode3d *cube = nullptr;
  PhNode3d *other = nullptr;
  bool registered = false;
  PhTimelineModel model;
};

} // namespace

// A Timeline's Animation track is published with what it animates, the
// properties its clips key, and what else could be keyed or dropped on it.
TEST_F(PhTimelineModelTest, ATimelineTrackShowsItsTargetPropertiesAndKeys) {
  auto *host = scene->createNode("Timeline");
  auto *timeline = static_cast<PhTimelineComponent3d *>(
      host->createComponent("TimelineComponent3d"));
  ASSERT_NE(timeline, nullptr);
  timeline->setAutoPlay(false);
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation, "Cube");
  track.target = cube->getId();
  PhTimelineClip clip;
  clip.animation = positionClip();
  track.clips.push_back(clip);
  timeline->setTimeline(tl);
  open();

  select(host);
  ASSERT_TRUE(model.hasTarget());
  EXPECT_FALSE(model.single());
  EXPECT_FALSE(model.readOnly());
  EXPECT_TRUE(model.targetable());
  ASSERT_EQ(model.tracks().size(), 1);
  const QVariantMap t = trackAt(model, 0);
  EXPECT_EQ(t["targetName"].toString(), QStringLiteral("Cube"));
  EXPECT_FALSE(t["targetMissing"].toBool());
  ASSERT_EQ(propertiesOf(model, 0).size(), 1);
  // One diamond per time, however many channels are keyed there.
  EXPECT_EQ(keysOf(model, 0, "position").size(), 2);

  bool animatable = false;
  for (const QVariant &p : t["animatable"].toList())
    animatable |= p.toMap()["path"].toString() == QStringLiteral("scale");
  EXPECT_TRUE(animatable);
  EXPECT_TRUE(listsId(model.candidates()["objects"].toList(), other->getId()));
}

// ◆ keys the target's value as it is, at the playhead; an undo -- made
// anywhere -- is shown.
TEST_F(PhTimelineModelTest, AKeyRecordsTheTargetsValueAndAnUndoIsShown) {
  auto *host = scene->createNode("Timeline");
  auto *timeline = static_cast<PhTimelineComponent3d *>(
      host->createComponent("TimelineComponent3d"));
  timeline->setAutoPlay(false);
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation, "Cube");
  track.target = cube->getId();
  PhTimelineClip clip;
  clip.animation = positionClip();
  track.clips.push_back(clip);
  timeline->setTimeline(tl);
  open();
  select(host);

  model.setPlayhead(1.0);
  settle();
  cube->transform().setPosition(PhVector3f(7.0f, 0.0f, 0.0f));
  model.addKey(0, "position");
  settle();

  const PhTimeline keyed = timeline->getTimeline();
  auto &animation =
      const_cast<PhAnimationClip &>(keyed.tracks()[0].clips[0].animation);
  const auto &x = animation.findTrack("position")->channels()[0].keys();
  ASSERT_EQ(x.size(), 3u);
  EXPECT_DOUBLE_EQ(x[1].time, 1.0);
  EXPECT_DOUBLE_EQ(x[1].value, 7.0);
  EXPECT_EQ(keysOf(model, 0, "position").size(), 3);

  commands->undo();
  settle();
  EXPECT_EQ(keysOf(model, 0, "position").size(), 2);
}

// An Animation component is one track holding its clip: its keys, its target
// and its loop are edited in place, and its arrangement is not.
TEST_F(PhTimelineModelTest, AnAnimationComponentIsOneTrackOfItsClip) {
  auto *host = scene->createNode("Animated");
  auto *animation = static_cast<PhAnimationComponent3d *>(
      host->createComponent("AnimationComponent3d"));
  ASSERT_NE(animation, nullptr);
  animation->setAutoPlay(false);
  animation->setClip(positionClip());
  animation->setTargetId(cube->getId());
  open();

  select(host);
  ASSERT_TRUE(model.hasTarget());
  EXPECT_TRUE(model.single());
  EXPECT_TRUE(model.targetable());
  ASSERT_EQ(model.tracks().size(), 1);
  EXPECT_EQ(trackAt(model, 0)["target"].toString().toStdString(),
            cube->getId());
  EXPECT_EQ(keysOf(model, 0, "position").size(), 2);

  model.moveKeys(0, 0, "position", 2.0, 1.5);
  settle();
  {
    PhAnimationClip clip = animation->getClip();
    const auto &x = clip.findTrack("position")->channels()[0].keys();
    ASSERT_EQ(x.size(), 2u);
    EXPECT_DOUBLE_EQ(x[1].time, 1.5);
  }

  model.setTrackTarget(0, QString::fromStdString(other->getId()));
  settle();
  EXPECT_EQ(animation->targetId(), other->getId());

  model.setLoop(true);
  settle();
  EXPECT_TRUE(animation->getClip().loop());
  EXPECT_TRUE(model.loop());

  // A second track, or a clip of its own, is not something it holds.
  model.addTrack(static_cast<int>(PhTimelineTrackKind::Animation),
                 QStringLiteral("More"));
  settle();
  EXPECT_EQ(model.tracks().size(), 1);
  EXPECT_EQ(animation->getClip().tracks().size(), 1u);
}

int main(int argc, char **argv) {
  // The snapshots under test arrive as queued connections, and without a
  // QCoreApplication processEvents() delivers nothing.
  QCoreApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
