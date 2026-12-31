#include "timeline/PhTimelineModel.hpp"

#include "PhEditor.hpp"
#include "common/PhSelectionModel.hpp"
#include "timeline/PhFlowingKeys.hpp"
#include "timeline/PhMorphMotions.hpp"
#include "timeline/PhMorphPieces.hpp"
#include "timeline/PhOwnMotions.hpp"
#include <PhEngine.hpp>
#include <animation/PhAnimationClip.hpp>
#include <animation/PhAnimationValueAdapter.hpp>
#include <animation/PhKeyframe.hpp>
#include <animation/PhPreviewValues.hpp>
#include <animation/PhTimeline.hpp>
#include <audio/PhMusicalClock.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <command/PhCommandServer.hpp>
#include <core/PhColor.hpp>
#include <core/PhGradient.hpp>
#include <core/PhProviderServer.hpp>
#include <math/PhVector.hpp>
#include <os/PhFilePath.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <resource/animation/PhBlendSpaceResource.hpp>
#include <resource/animation/PhTimelineResource.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <resource/font/PhFileFontResource.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/vector/PhLottieResource.hpp>
#include <resource/vector/PhSvgResource.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhTimelineComponent2d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhSceneBoard.hpp>
#include <scene/PhScenePlayer.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/PhSceneCompositeArchive.hpp>
#include <scene/composite/components/PhAnimationLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGroupLayerComponent.hpp>
#include <scene/composite/components/PhLottieLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShaderGraphLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>
#include <scene/composite/components/PhShapePartLayerComponents.hpp>
#include <scene/composite/components/PhShineLayerComponent.hpp>
#include <scene/composite/components/PhSvgLayerComponent.hpp>
#include <scene/composite/components/PhTextAnimatorLayerComponent.hpp>
#include <scene/composite/components/PhTextCounterLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>
#include <scene/composite/components/PhWipeLayerComponent.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhFakeScriptLanguage.hpp"
#include "PhFakeShaderCompiler.hpp"
#include "PhTestScripts.hpp"

#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QStringList>
#include <QVariantMap>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);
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

// A key as the panel says it, of a track's one clip.
QVariant keyRef(int track, const QString &path, double local) {
  return QVariantMap{
      {"track", track}, {"clip", 0}, {"path", path}, {"local", local}};
}

// Another place for what is the user's, as long as this is there.
class OwnUser {
public:
  explicit OwnUser(const char *name)
      : _top(std::filesystem::temp_directory_path() / name),
        _before(PhFilePath::userRoot()) {
    std::filesystem::remove_all(_top);
    PhFilePath::setUserRoot(_top);
  }
  ~OwnUser() {
    PhFilePath::setUserRoot(_before);
    std::error_code none;
    std::filesystem::remove_all(_top, none);
  }

private:
  std::filesystem::path _top, _before;
};

// What "Add Property" offers for a track, in its order.
QStringList keyablePaths(const PhTimelineModel &model, int track) {
  QStringList paths;
  for (const QVariant &p : model.animatableOf(track))
    paths << p.toMap()["path"].toString();
  return paths;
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
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    commands = PhEngine::instance().findSubsystem<PhCommandServer>();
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
    runtime = scenes->findRuntimeForSceneId(scene->id());
    ASSERT_NE(runtime, nullptr);
    model.setCommandServer(commands);
  }

  // A Timeline on a node of its own, with an empty Animation clip on a track
  // for each target.
  PhTimelineComponent3d *addTimeline(const std::vector<std::string> &targets) {
    auto *timeline = static_cast<PhTimelineComponent3d *>(
        scene->createNode("Timeline")->createComponent("TimelineComponent3d"));
    timeline->setAutoPlay(false);
    PhTimeline tl;
    for (const std::string &id : targets) {
      auto &track = tl.addTrack(PhTimelineTrackKind::Animation, "Track");
      track.target = id;
    }
    timeline->setTimeline(tl);
    return timeline;
  }

  void select(PhNode3d *node) {
    PhSelectionModel selection;
    selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                   std::vector<std::string>{node->id()}, PhSelectOp::Replace);
    model.setSelection(selection.current());
    settle();
  }

  void settle() {
    for (int i = 0; i < 3; ++i) {
      runtime->flush();
      QCoreApplication::processEvents();
    }
  }

  // As a panel or a handle does it, to be undone.
  void set(PhObject *object, const char *property, PhVariant value) {
    runtime->postPropertyEdit(
        0,
        [=](PhScene &) -> std::optional<PhScenePropertyEdit> {
          return PhScenePropertyEdit{PhRef<PhObject>(object), property, value};
        },
        commands);
    settle();
  }
  void place(PhNode3d *node, float x) {
    set(node, "position",
        PhVariant(std::make_shared<PhVector3f>(x, 0.0f, 0.0f)));
  }
  // The time and the value of each key of a property's first channel.
  using Keys = std::vector<std::pair<double, double>>;
  static Keys keysIn(const std::vector<PhAnimationTrack> &tracks,
                     const std::string &path) {
    Keys keys;
    for (const PhAnimationTrack &track : tracks)
      if (track.path() == path)
        for (const PhKeyframe &key : track.channels()[0].keys())
          keys.emplace_back(key.time, key.value);
    return keys;
  }
  static Keys keysIn(const PhTimelineComponent3d &timeline, size_t track,
                     const std::string &path) {
    const PhTimeline tl = timeline.timeline();
    return track < tl.tracks().size() && !tl.tracks()[track].clips.empty()
               ? keysIn(tl.tracks()[track].clips[0].animation.tracks(), path)
               : Keys();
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
  track.target = cube->id();
  PhTimelineClip clip;
  clip.animation = positionClip();
  track.clips.push_back(clip);
  timeline->setTimeline(tl);
  open();

  select(host);
  ASSERT_TRUE(model.hasTarget());
  EXPECT_FALSE(model.showsClip());
  EXPECT_FALSE(model.readOnly());
  EXPECT_TRUE(model.targetable());
  ASSERT_EQ(model.tracks().size(), 1);
  const QVariantMap t = trackAt(model, 0);
  EXPECT_EQ(t["note"].toString(), QStringLiteral("→ Cube"));
  EXPECT_FALSE(t["targetMissing"].toBool());
  ASSERT_EQ(propertiesOf(model, 0).size(), 1);
  // One diamond per time, however many channels are keyed there.
  EXPECT_EQ(keysOf(model, 0, "position").size(), 2);

  EXPECT_TRUE(keyablePaths(model, 0).contains("scale"));
  EXPECT_TRUE(listsId(model.candidates()["objects"].toList(), other->id()));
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
  track.target = cube->id();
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

  const PhTimeline keyed = timeline->timeline();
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

// Where more than one property was changed they are keyed one after another:
// the first key does not put the others back to what the timeline has.
TEST_F(PhTimelineModelTest, AKeyLeavesWhatIsNotKeyedYet) {
  auto *timeline = addTimeline({cube->id()});
  open();
  select(timeline->node());
  for (const char *path : {"position", "scale"})
    model.addKey(0, path);
  settle();
  model.setPlayhead(1.0);
  settle();
  cube->transform().setPosition(PhVector3f(7.0f, 0.0f, 0.0f));
  cube->transform().setScale(PhVector3f(3.0f, 3.0f, 3.0f));
  model.addKey(0, "position");
  settle();
  EXPECT_FLOAT_EQ(cube->transform().scale().x(), 3.0f);
  model.addKey(0, "scale");
  settle();
  EXPECT_EQ(keysOf(model, 0, "scale").size(), 2);

  model.setPlayhead(0.0);
  settle();
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 0.0f);
  EXPECT_FLOAT_EQ(cube->transform().scale().x(), 1.0f);
  model.setPlayhead(1.0);
  settle();
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 7.0f);
  EXPECT_FLOAT_EQ(cube->transform().scale().x(), 3.0f);
}

// What a base declares is offered too: switching a node or a component off and
// on is keyed like anything else, and the key plays.
TEST_F(PhTimelineModelTest, WhatTheBasesDeclareCanBeKeyed) {
  auto *light = cube->createComponent("LightComponent3d");
  ASSERT_NE(light, nullptr);
  auto *timeline = addTimeline({cube->id(), light->id()});
  open();
  select(timeline->node());

  const QStringList node = keyablePaths(model, 0);
  const QStringList component = keyablePaths(model, 1);
  for (const char *path :
       {"position", "rotation", "scale", "active", "enabled"})
    EXPECT_EQ(node.count(path), 1) << path;
  EXPECT_LT(node.indexOf("position"), node.indexOf("active"))
      << "the type's own come first";
  EXPECT_LT(node.indexOf("active"), node.indexOf("enabled"));
  EXPECT_EQ(component.count("enabled"), 1);
  EXPECT_LT(component.indexOf("intensity"), component.indexOf("enabled"));
  EXPECT_TRUE(component.contains("intensity"));
  // Nothing the panel does not show, and no bit masks.
  for (const char *path : {"locked", "transformLocked", "eulerHint", "flags",
                           "layer", "loaded", "name", "id"})
    EXPECT_FALSE(node.contains(path)) << path;

  // Off at 0, on at 1.
  cube->setActive(false);
  model.addKey(0, "active");
  settle();
  model.setPlayhead(1.0);
  settle();
  cube->setActive(true); // after the playhead, which shows what is keyed
  model.addKey(0, "active");
  settle();
  ASSERT_EQ(keysOf(model, 0, "active").size(), 2);
  model.setPlayhead(0.5);
  settle();
  EXPECT_FALSE(cube->isActive());
  model.setPlayhead(1.0);
  settle();
  EXPECT_TRUE(cube->isActive());
}

// A scripted object's type is its script's class. What it extends is still
// there to animate: what places it first, then what the script exports.
TEST_F(PhTimelineModelTest, AScriptedNodeKeepsWhatItExtends) {
  auto *scripting = PhEngine::instance().findSubsystem<PhScriptingServer>();
  ASSERT_NE(scripting, nullptr);
  auto language = std::make_shared<FakeLanguage>();
  scripting->registerLanguage(language);
  PhScriptHost::ensure(*cube).setScriptAsset(phTestScriptRef(
      "class TimelineSpinner : Node3d\nprop speed 90\n", "fake"));
  ASSERT_TRUE(cube->reloadScript())
      << PhScriptHost::ensure(*cube).scriptDiagnostic();
  ASSERT_EQ(cube->typeName(), "TimelineSpinner");
  auto *timeline = addTimeline({cube->id()});
  open();
  select(timeline->node());

  const QStringList paths = keyablePaths(model, 0);
  ASSERT_FALSE(paths.isEmpty());
  EXPECT_EQ(paths.front(), QStringLiteral("position"));
  EXPECT_LT(paths.indexOf("speed"), paths.indexOf("active"));
  for (const char *path : {"position", "rotation", "scale", "active"})
    EXPECT_EQ(paths.count(path), 1) << path;

  cube->setScript(nullptr);
  PhScriptType::undefine("TimelineSpinner");
  scripting->unregisterLanguage(language->name());
}

namespace {

std::shared_ptr<PhAnimationClipResource> clipAsset(const PhAnimationClip &clip,
                                                   const char *name) {
  auto asset = std::make_shared<PhAnimationClipResource>();
  asset->setName(name);
  asset->setClip(clip);
  return asset;
}

PhAnimationComponent3d *animationOn(PhNode3d *node) {
  auto *animation = static_cast<PhAnimationComponent3d *>(
      node->createComponent("AnimationComponent3d"));
  animation->setAutoPlay(false);
  return animation;
}

std::vector<std::string> pathsOf(const PhAnimationClipResource &asset) {
  std::vector<std::string> paths;
  for (const auto &track : asset.tracks())
    paths.push_back(track.path());
  return paths;
}

} // namespace

// The clip an Animation plays: its keys, its length and its loop are the
// asset's, whoever else plays it.
TEST_F(PhTimelineModelTest, AnAnimationsClipIsEditedInItsAsset) {
  const auto clip = clipAsset(positionClip(), "Slide");
  animationOn(cube)->setClip(clip);
  open();
  select(cube);
  ASSERT_TRUE(model.hasTarget());
  EXPECT_TRUE(model.showsClip());
  EXPECT_FALSE(model.readOnly());
  EXPECT_EQ(model.clips().size(), 1);
  EXPECT_EQ(model.clipId().toStdString(), clip->id());
  ASSERT_EQ(model.tracks().size(), 1);
  EXPECT_EQ(trackAt(model, 0)["name"].toString(), "Cube");
  EXPECT_EQ(trackAt(model, 0)["target"].toString().toStdString(), cube->id());
  EXPECT_EQ(keysOf(model, 0, "position").size(), 2);

  model.moveKeys({keyRef(0, "position", 2.0)}, -0.5);
  settle();
  EXPECT_DOUBLE_EQ(clip->length(), 1.5);
  model.setTimelineDuration(4.0);
  settle();
  EXPECT_DOUBLE_EQ(clip->length(), 4.0);
  model.setLoop(true);
  settle();
  EXPECT_TRUE(clip->loop());
  EXPECT_TRUE(model.loop());
  for (int i = 0; i < 3; ++i)
    commands->undo();
  settle();
  EXPECT_FALSE(clip->loop());
  EXPECT_DOUBLE_EQ(clip->length(), 2.0);
  EXPECT_EQ(keysOf(model, 0, "position").size(), 2);

  // There is nothing in it to arrange.
  model.addTrack(PhTimelineTrackKind::Animation, QStringLiteral("More"));
  model.moveClip(0, 0, 1.0);
  settle();
  EXPECT_EQ(model.tracks().size(), 1);
  EXPECT_DOUBLE_EQ(clip->length(), 2.0);
}

// What is under an animated node is animated there: selected, it shows the same
// clip, and keyed, it has a track of its own.
TEST_F(PhTimelineModelTest, WhatIsUnderAnAnimatedNodeIsKeyedInItsClip) {
  const auto clip = clipAsset(positionClip(), "Wave");
  animationOn(cube)->setClip(clip);
  auto *arm = scene->createNode("Arm");
  arm->moveNodeTo(*cube);
  arm->transform().setPosition(PhVector3f(0.0f, 3.0f, 0.0f));
  open();
  select(arm);
  ASSERT_TRUE(model.showsClip());
  EXPECT_EQ(model.targetName(), "Cube");

  model.setPlayhead(1.0);
  settle();
  model.keyObject(QString::fromStdString(arm->id()), "position");
  settle();
  EXPECT_EQ(pathsOf(*clip),
            (std::vector<std::string>{"position", "Arm:position"}));
  ASSERT_EQ(model.tracks().size(), 2);
  EXPECT_EQ(trackAt(model, 1)["name"].toString(), "Arm");
  ASSERT_EQ(keysOf(model, 1, "position").size(), 1);
  EXPECT_DOUBLE_EQ(
      clip->clip()->findTrack("Arm:position")->channels()[1].keys()[0].value,
      3.0);
  EXPECT_DOUBLE_EQ(
      clip->clip()->findTrack("Arm:position")->channels()[1].keys()[0].time,
      1.0);

  // What was changed besides stays as it is until it has its own key.
  cube->transform().setPosition(PhVector3f(8.0f, 0.0f, 0.0f));
  model.keyObject(QString::fromStdString(arm->id()), "scale");
  settle();
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 8.0f);
  model.addKey(0, "position");
  settle();
  EXPECT_EQ(keysOf(model, 0, "position").size(), 3);
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 8.0f);

  // Something the paths do not reach is not keyed in it.
  model.keyObject(QString::fromStdString(other->id()), "position");
  settle();
  EXPECT_EQ(clip->tracks().size(), 3u);
}

// A node was given another name: its track says so, and is pointed at it.
TEST_F(PhTimelineModelTest, ATrackThatFindsNothingIsPointedAtSomethingElse) {
  PhAnimationClip keys = positionClip();
  keys.recordValue("Arm:active", "bool", 0.0, PhVariant(true));
  const auto clip = clipAsset(keys, "Wave");
  animationOn(cube)->setClip(clip);
  auto *limb = scene->createNode("Limb");
  limb->moveNodeTo(*cube);
  open();
  select(cube);
  ASSERT_EQ(model.tracks().size(), 2);
  EXPECT_TRUE(trackAt(model, 1)["targetMissing"].toBool());
  EXPECT_EQ(trackAt(model, 1)["note"].toString(), "⚠ missing: Arm");

  // Another track is for the cube, and none can be for what is elsewhere.
  model.setTrackTarget(1, QString::fromStdString(cube->id()));
  model.setTrackTarget(1, QString::fromStdString(other->id()));
  settle();
  EXPECT_EQ(pathsOf(*clip),
            (std::vector<std::string>{"position", "Arm:active"}));

  model.setTrackTarget(1, QString::fromStdString(limb->id()));
  settle();
  EXPECT_EQ(pathsOf(*clip),
            (std::vector<std::string>{"position", "Limb:active"}));
  EXPECT_FALSE(trackAt(model, 1)["targetMissing"].toBool());
}

TEST_F(PhTimelineModelTest, AnyOfTheClipsIsShown) {
  const auto idle = clipAsset(positionClip(), "Idle");
  const auto run = clipAsset({}, "Run");
  auto *animation = animationOn(cube);
  animation->setClip(idle);
  animation->setClips({run});
  open();
  select(cube);
  EXPECT_EQ(model.clips().size(), 2);
  EXPECT_EQ(model.clipId().toStdString(), idle->id());
  model.chooseClip(QString::fromStdString(run->id()));
  settle();
  EXPECT_EQ(model.clipId().toStdString(), run->id());
  EXPECT_EQ(animation->clip().get(), idle.get())
      << "what it plays is as it was";

  model.addKey(0, "position");
  model.stop();
  settle();
  EXPECT_EQ(run->tracks().size(), 1u);
  EXPECT_EQ(model.clipId().toStdString(), run->id()) << "stopped, still shown";
}

// An animation is tried without starting the scene, and the Animation is not
// left playing for when it does start.
TEST_F(PhTimelineModelTest, AClipPlaysInASceneThatStandsStill) {
  auto *animation = animationOn(cube);
  animation->setClip(clipAsset(positionClip(), "Slide"));
  open();
  select(cube);
  model.setPlayhead(1.9);
  model.play();
  EXPECT_TRUE(model.playing());
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (model.playing() && std::chrono::steady_clock::now() < deadline)
    settle();
  settle(); // the last move
  EXPECT_FALSE(model.playing()) << "ends with the clip";
  EXPECT_DOUBLE_EQ(model.playhead(), 2.0);
  EXPECT_NEAR(cube->transform().position().x(), 10.0f, 1e-3f);
  EXPECT_FALSE(animation->playing());

  model.play();
  EXPECT_LT(model.playhead(), 2.0) << "from the beginning again";
  model.pause();
  EXPECT_FALSE(model.playing());
}

// So is a timeline, which plays itself; the panel shows where it is.
TEST_F(PhTimelineModelTest, ATimelinePlaysInASceneThatStandsStill) {
  auto *timeline = addTimeline({cube->id()});
  PhTimeline tl = timeline->timeline();
  auto tracks = tl.tracks();
  tracks[0].clips.emplace_back().animation = positionClip();
  tl.setTracks(tracks);
  timeline->setTimeline(tl);
  open();
  scene->load();
  select(timeline->node());
  double clock = 0.0;
  timeline->player().setClock([&clock] { return clock; });
  model.play();
  settle();
  EXPECT_TRUE(model.playing());
  clock = 1.0;
  settle();
  model.refresh(); // as the panel does while it plays
  settle();
  EXPECT_DOUBLE_EQ(model.playhead(), 1.0);
  EXPECT_NEAR(cube->transform().position().x(), 5.0f, 1e-3f);
  model.pause();
  settle();
  EXPECT_FALSE(model.playing());
  EXPECT_FALSE(scene->hasLiveContent());
  model.play();
  clock = 3.0;
  settle();
  clock = 9.0;
  settle();
  model.refresh();
  settle();
  EXPECT_FALSE(model.playing()) << "over";
  EXPECT_DOUBLE_EQ(model.playhead(), 2.0);
  model.stop();
  settle();
  EXPECT_DOUBLE_EQ(model.playhead(), 0.0);
  EXPECT_NEAR(cube->transform().position().x(), 0.0f, 1e-3f);
}

// Looking at a clip leaves the scene as it is.
TEST_F(PhTimelineModelTest, TheSceneIsBackWhenThePreviewEnds) {
  cube->transform().setPosition({1.0f, 2.0f, 3.0f});
  animationOn(cube)->setClip(clipAsset(positionClip(), "Slide"));
  open();
  const auto x = [&] { return cube->transform().position().x(); };
  const auto look = [&] {
    model.setPlayhead(1.0);
    settle();
    EXPECT_TRUE(model.previewing());
    EXPECT_NEAR(x(), 5.0f, 1e-4f);
    EXPECT_FALSE(runtime->refreshModified());
  };
  runtime->markSaved();

  select(cube);
  EXPECT_FALSE(model.previewing());
  look();
  model.setPreviewing(false);
  settle();
  EXPECT_FLOAT_EQ(x(), 1.0f);
  EXPECT_DOUBLE_EQ(model.playhead(), 1.0);
  look();
  model.stop();
  settle();
  EXPECT_FALSE(model.previewing());
  EXPECT_FLOAT_EQ(x(), 1.0f);
  look();
  select(other);
  EXPECT_FLOAT_EQ(x(), 1.0f);
}

// A value set by hand stays in sight to be keyed, and is one of the scene.
TEST_F(PhTimelineModelTest, AnEditUnderThePreviewIsOfTheScene) {
  const auto slide = clipAsset(positionClip(), "Slide");
  animationOn(cube)->setClip(slide);
  open();
  select(cube);
  model.setPlayhead(1.0);
  settle();
  const auto x = [&] { return cube->transform().position().x(); };
  place(cube, 7.0f);
  EXPECT_FLOAT_EQ(x(), 7.0f);
  model.setPlayhead(1.0);
  settle();
  EXPECT_NEAR(x(), 5.0f, 1e-4f);
  EXPECT_EQ(keysIn(slide->tracks(), "position").size(), 2u);
  model.setPreviewing(false);
  settle();
  EXPECT_FLOAT_EQ(x(), 7.0f);
}

// Its keys are of the clip alone, and an undo of one is seen.
TEST_F(PhTimelineModelTest, AutoKeyLeavesTheSceneAsItIs) {
  cube->transform().setPosition({1.0f, 0.0f, 0.0f});
  const auto slide = clipAsset(positionClip(), "Slide");
  animationOn(cube)->setClip(slide);
  open();
  runtime->markSaved();
  select(cube);
  model.setPlayhead(1.0);
  model.setPreviewing(false);
  settle();
  model.setAutoKey(true);
  settle();
  EXPECT_TRUE(model.previewing()) << "a key is of what the clip has there";
  place(cube, 8.0f);
  EXPECT_EQ(keysIn(slide->tracks(), "position"),
            (Keys{{0.0, 0.0}, {1.0, 8.0}, {2.0, 10.0}}));
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 8.0f);
  commands->undo();
  settle();
  EXPECT_NEAR(cube->transform().position().x(), 5.0f, 1e-4f);

  // One that the clip did not move until then, too.
  set(cube, "scale", PhVariant(std::make_shared<PhVector3f>(3.0f, 3.0f, 3.0f)));
  EXPECT_EQ(keysIn(slide->tracks(), "scale"), (Keys{{0.0, 1.0}, {1.0, 3.0}}));
  EXPECT_FALSE(runtime->refreshModified());
  model.setPreviewing(false);
  settle();
  EXPECT_FALSE(model.autoKey());
  EXPECT_FLOAT_EQ(cube->transform().scale().x(), 1.0f);
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 1.0f);
  commands->undo();
  commands->redo();
  settle();
  EXPECT_EQ(keysIn(slide->tracks(), "scale").size(), 2u);
  EXPECT_FLOAT_EQ(cube->transform().scale().x(), 1.0f);
}

// A Timeline is looked at in the same way, and what is keyed in it is not the
// scene's either.
TEST_F(PhTimelineModelTest, TheSceneIsBackWhenATimelineIsLeft) {
  cube->transform().setPosition({1.0f, 0.0f, 0.0f});
  auto *timeline = addTimeline({cube->id()});
  PhTimeline tl = timeline->timeline();
  auto tracks = tl.tracks();
  tracks[0].clips.emplace_back().animation = positionClip();
  tl.setTracks(tracks);
  timeline->setTimeline(tl);
  open();
  runtime->markSaved();
  const auto x = [&] { return cube->transform().position().x(); };
  const auto look = [&] {
    model.setPlayhead(1.0);
    settle();
    EXPECT_TRUE(model.previewing());
    EXPECT_NEAR(x(), 5.0f, 1e-4f);
    EXPECT_FALSE(runtime->refreshModified());
  };
  select(timeline->node());
  EXPECT_FALSE(model.previewing());
  look();
  model.setPreviewing(false);
  settle();
  EXPECT_FLOAT_EQ(x(), 1.0f);
  look();
  select(cube);
  EXPECT_TRUE(model.previewing()) << "still what is shown";
  select(other);
  EXPECT_FLOAT_EQ(x(), 1.0f);

  select(timeline->node());
  model.setAutoKey(true);
  settle();
  EXPECT_TRUE(model.previewing());
  place(cube, 8.0f);
  EXPECT_EQ(keysIn(*timeline, 0, "position"),
            (Keys{{0.0, 0.0}, {1.0, 8.0}, {2.0, 10.0}}));
  model.setPreviewing(false);
  settle();
  EXPECT_FALSE(model.autoKey());
  EXPECT_FLOAT_EQ(x(), 1.0f);
}

// Playing, it is left as well; one that something else than the panel plays is
// not the panel's to end.
TEST_F(PhTimelineModelTest, APlayingTimelineStopsWhenItIsLeft) {
  cube->transform().setPosition({1.0f, 0.0f, 0.0f});
  auto *timeline = addTimeline({cube->id()});
  PhTimeline tl = timeline->timeline();
  auto tracks = tl.tracks();
  tracks[0].clips.emplace_back().animation = positionClip();
  tl.setTracks(tracks);
  timeline->setTimeline(tl);
  open();
  scene->load();
  double clock = 0.0;
  timeline->player().setClock([&clock] { return clock; });
  const auto x = [&] { return cube->transform().position().x(); };
  const auto leave = [&](const std::function<void()> &how) {
    select(timeline->node());
    model.play();
    settle();
    EXPECT_TRUE(model.previewing());
    clock += 1.0;
    settle();
    EXPECT_NEAR(x(), 5.0f, 1e-3f);
    how();
    settle();
    EXPECT_FALSE(timeline->playing());
    EXPECT_FLOAT_EQ(x(), 1.0f);
    timeline->setTime(0.0);
  };
  leave([&] { select(other); });
  leave([&] { model.setPreviewing(false); });
  leave([&] { model.stop(); });

  select(other);
  timeline->play();
  settle();
  clock += 1.0;
  settle();
  model.refresh();
  settle();
  EXPECT_TRUE(timeline->playing());
  EXPECT_NEAR(x(), 5.0f, 1e-3f);
  timeline->stop();
  settle();
  EXPECT_FLOAT_EQ(x(), 1.0f);
}

// A gizmo turns the rotation; the panel has the angles. One track is for both.
TEST_F(PhTimelineModelTest, AutoKeyKeysATurnOnce) {
  const auto turn = clipAsset({}, "Turn");
  animationOn(cube)->setClip(turn);
  open();
  select(cube);
  model.setAutoKey(true);
  model.setPlayhead(1.0);
  settle();
  PhNode3d turned;
  turned.setEulerAngles({0.0f, 90.0f, 0.0f});
  set(cube, "rotation",
      PhVariant(
          std::make_shared<PhQuaternionf>(turned.transform().rotation())));
  EXPECT_EQ(pathsOf(*turn), std::vector<std::string>{"eulerAngles"});
  EXPECT_EQ(keysIn(turn->tracks(), "eulerAngles").size(), 2u);
  set(cube, "eulerAngles",
      PhVariant(std::make_shared<PhVector3f>(0.0f, 45.0f, 0.0f)));
  EXPECT_EQ(pathsOf(*turn), std::vector<std::string>{"eulerAngles"});
  EXPECT_EQ(keysIn(turn->tracks(), "eulerAngles").size(), 2u);

  // A clip that has turns, as those of models do, keeps them.
  PhAnimationClip turns;
  turns.recordValue(
      "rotation", "Quaternionf", 0.0,
      PhVariant(std::make_shared<PhQuaternionf>(PhQuaternionf::Identity())));
  const auto spin = clipAsset(std::move(turns), "Spin");
  cube->getComponent<PhAnimationComponent3d>()->setClip(spin);
  model.chooseClip(QString::fromStdString(spin->id()));
  settle();
  set(cube, "eulerAngles",
      PhVariant(std::make_shared<PhVector3f>(0.0f, 30.0f, 0.0f)));
  EXPECT_EQ(pathsOf(*spin), std::vector<std::string>{"rotation"});
  EXPECT_EQ(keysIn(spin->tracks(), "rotation").size(), 2u);
}

// From a node with nothing on it, one step makes it animated, and one undo
// takes that back.
TEST_F(PhTimelineModelTest, ANodeIsAnimatedInOneStep) {
  open();
  select(cube);
  EXPECT_FALSE(model.hasTarget());
  EXPECT_TRUE(model.canAnimate());
  EXPECT_TRUE(model.emptyText().contains("Cube"));

  const auto clip = clipAsset({}, "Spin");
  model.useClip(clip);
  settle();
  auto *animation = cube->getComponent<PhAnimationComponent3d>();
  ASSERT_NE(animation, nullptr);
  EXPECT_EQ(animation->clip().get(), clip.get());
  EXPECT_TRUE(model.showsClip());
  ASSERT_EQ(model.tracks().size(), 1) << "its own track, to key";
  model.addKey(0, "rotation");
  settle();
  EXPECT_EQ(pathsOf(*clip), std::vector<std::string>{"rotation"});

  // Another is one more to play.
  model.useClip(clipAsset({}, "Roll"));
  settle();
  EXPECT_EQ(model.clips().size(), 2);
  EXPECT_EQ(animation->clip().get(), clip.get());

  for (int i = 0; i < 3; ++i)
    commands->undo();
  settle();
  EXPECT_EQ(cube->getComponent<PhAnimationComponent3d>(), nullptr);
  EXPECT_TRUE(model.canAnimate());
}

// With a Timeline in the scene, what is selected is put on that as easily: each
// gets a track, in one step, and is shown there.
TEST_F(PhTimelineModelTest, WhatIsSelectedIsPutOnATimelineOfTheScene) {
  auto *timeline = addTimeline({});
  open();
  select(cube);
  EXPECT_FALSE(model.hasTarget());
  ASSERT_EQ(model.timelines().size(), 1);
  const QVariantMap offered = model.timelines()[0].toMap();
  EXPECT_EQ(offered["id"].toString().toStdString(), timeline->id());
  EXPECT_EQ(offered["name"].toString(), "Timeline");

  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                 std::vector<std::string>{cube->id(), other->id()},
                 PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  model.animateOn(offered["id"].toString());
  settle();
  EXPECT_TRUE(model.hasTarget());
  EXPECT_FALSE(model.showsClip());
  EXPECT_TRUE(model.timelines().isEmpty());
  ASSERT_EQ(model.tracks().size(), 2);
  EXPECT_EQ(trackAt(model, 0)["target"].toString().toStdString(), cube->id());
  EXPECT_EQ(trackAt(model, 1)["target"].toString().toStdString(), other->id());

  // Which has one is given no other.
  PhNode3d *third = scene->createNode("Third");
  settle();
  model.addTracksFor({QString::fromStdString(cube->id()),
                      QString::fromStdString(third->id()),
                      QString::fromStdString(timeline->node()->id())});
  settle();
  ASSERT_EQ(model.tracks().size(), 3);
  EXPECT_EQ(trackAt(model, 2)["target"].toString().toStdString(), third->id());

  commands->undo();
  commands->undo();
  settle();
  EXPECT_TRUE(timeline->timeline().tracks().empty());
  EXPECT_EQ(model.timelines().size(), 1);
}

// Several keys go together, each time as one step; and from the clipboard onto
// the track that is selected, or the one of what they animated.
TEST_F(PhTimelineModelTest, SeveralKeysAreMovedCopiedAndPasted) {
  auto *timeline = addTimeline({cube->id(), other->id()});
  open();
  select(timeline->node());
  QVariantList placed;
  QObject::connect(&model, &PhTimelineModel::keysPlaced, &model,
                   [&](const QVariantList &keys) { placed = keys; });
  const auto times = [&](int track, const QString &path) {
    std::vector<double> out;
    for (const QVariant &key : keysOf(model, track, path))
      out.push_back(key.toMap()["time"].toDouble());
    return out;
  };
  using Times = std::vector<double>;
  for (const double time : {0.0, 1.0}) {
    model.setPlayhead(time);
    model.addKey(0, "position");
    model.addKey(0, "scale");
  }
  settle();
  ASSERT_EQ(times(0, "position"), (Times{0.0, 1.0}));

  const QVariantList last{keyRef(0, "position", 1.0), keyRef(0, "scale", 1.0)};
  model.moveKeys(last, 1.0);
  settle();
  EXPECT_EQ(times(0, "position"), (Times{0.0, 2.0}));
  EXPECT_EQ(times(0, "scale"), (Times{0.0, 2.0}));
  EXPECT_EQ(placed, (QVariantList{keyRef(0, "position", 2.0),
                                  keyRef(0, "scale", 2.0)}));
  // Nowhere is no step.
  model.moveKeys(placed, 0.0);
  commands->undo();
  settle();
  EXPECT_EQ(times(0, "scale"), (Times{0.0, 1.0}));

  // Copied, and pasted where the playhead is.
  model.copyKeys({keyRef(0, "position", 0.0), keyRef(0, "position", 1.0),
                  keyRef(0, "scale", 1.0)});
  model.setPlayhead(3.0);
  EXPECT_TRUE(model.pasteKeys(1, {}));
  settle();
  EXPECT_EQ(times(1, "position"), (Times{3.0, 4.0}));
  EXPECT_EQ(times(1, "scale"), (Times{4.0}));
  EXPECT_EQ(times(0, "position"), (Times{0.0, 1.0}));
  EXPECT_EQ(placed.size(), 3);
  EXPECT_TRUE(model.pasteKeys(-1, {}));
  settle();
  EXPECT_EQ(times(0, "position"), (Times{0.0, 1.0, 3.0, 4.0}));
  commands->undo();
  commands->undo();
  settle();
  EXPECT_EQ(times(0, "position"), (Times{0.0, 1.0}));
  EXPECT_TRUE(times(1, "position").empty());

  // Those of one property go onto another of its type; of another type, onto
  // their own.
  model.copyKeys({keyRef(0, "position", 1.0)});
  model.setPlayhead(2.0);
  EXPECT_TRUE(model.pasteKeys(0, "scale"));
  settle();
  EXPECT_EQ(times(0, "scale"), (Times{0.0, 1.0, 2.0}));
  EXPECT_EQ(times(0, "position"), (Times{0.0, 1.0}));
  EXPECT_TRUE(model.pasteKeys(0, "visible"));
  settle();
  EXPECT_EQ(times(0, "position"), (Times{0.0, 1.0, 2.0}));

  // A track is made for what has none.
  model.deleteTrack(0);
  model.copyKeys({});
  EXPECT_TRUE(model.pasteKeys(-1, {}));
  settle();
  ASSERT_EQ(model.tracks().size(), 2);
  EXPECT_EQ(trackAt(model, 1)["target"].toString().toStdString(), cube->id());
  EXPECT_EQ(times(1, "position"), (Times{2.0}));

  QGuiApplication::clipboard()->setText("a text about something else");
  EXPECT_FALSE(model.pasteKeys(-1, {}));
}

// And into a clip, onto the track of what its Animation reaches.
TEST_F(PhTimelineModelTest, KeysAreCopiedBetweenATimelineAndAClip) {
  const auto clip = clipAsset(positionClip(), "Slide");
  animationOn(cube)->setClip(clip);
  auto *timeline = addTimeline({other->id()});
  open();
  select(cube);
  model.copyKeys({keyRef(0, "position", 0.0), keyRef(0, "position", 2.0)});
  model.setPlayhead(5.0);
  EXPECT_TRUE(model.pasteKeys(0, {}));
  settle();
  EXPECT_EQ(keysOf(model, 0, "position").size(), 4);
  EXPECT_DOUBLE_EQ(clip->length(), 7.0);

  select(timeline->node());
  model.setPlayhead(1.0);
  EXPECT_TRUE(model.pasteKeys(0, {}));
  settle();
  const auto keys = keysOf(model, 0, "position");
  ASSERT_EQ(keys.size(), 2);
  EXPECT_EQ(keys[1].toMap()["time"].toDouble(), 3.0);
}

// A clip whose length is set is as long as the keys that are put past it, and
// takes that back with them.
TEST_F(PhTimelineModelTest, AClipIsMadeLongerForAKeyPastItsEnd) {
  PhAnimationClip slide = positionClip();
  slide.setDuration(3.0);
  slide.setKeyframe("position", "Vector3f", 0,
                    PhKeyframe(5.0, 20.0, PhKeyInterp::Linear)); // never played
  const auto clip = clipAsset(slide, "Slide");
  animationOn(cube)->setClip(clip);
  auto *arm = scene->createNode("Arm");
  arm->moveNodeTo(*cube);
  open();
  select(cube);
  const size_t steps = commands->cursorPosition();
  const auto undo = [&] {
    commands->undo();
    settle();
    EXPECT_EQ(commands->cursorPosition(), steps) << "one step";
    EXPECT_EQ(clip->duration(), 3.0);
    EXPECT_EQ(keysIn(clip->tracks(), "position"),
              (Keys{{0.0, 0.0}, {2.0, 10.0}, {5.0, 20.0}}));
  };

  model.moveKeys({keyRef(0, "position", 2.0)}, 0.5);
  settle();
  EXPECT_EQ(clip->duration(), 3.0) << "it is within";
  undo();
  model.moveKeys({keyRef(0, "position", 2.0)}, 2.0);
  settle();
  EXPECT_EQ(clip->duration(), 4.0);
  EXPECT_EQ(model.duration(), 4.0);
  model.setPlayhead(4.0);
  settle();
  EXPECT_NEAR(cube->transform().position().x(), 10.0f, 1e-3f) << "played";
  undo();
  // What was past the end is not brought back into it.
  model.moveKeys({keyRef(0, "position", 0.0), keyRef(0, "position", 5.0)}, 0.5);
  settle();
  EXPECT_EQ(clip->duration(), 3.0);
  undo();

  model.setPlayhead(4.5);
  model.addKey(0, "scale");
  settle();
  EXPECT_EQ(clip->duration(), 4.5);
  undo();
  // On a track that is made for it.
  model.setAutoKey(true);
  settle();
  place(arm, 3.0f);
  EXPECT_EQ(keysIn(clip->tracks(), "Arm:position").size(), 2u);
  EXPECT_EQ(clip->duration(), 4.5);
  model.setAutoKey(false);
  undo();

  // The length itself is what it is set to, and of its keys when asked.
  model.setTimelineDuration(1.0);
  settle();
  EXPECT_EQ(clip->duration(), 1.0);
  model.fitDurationToClips();
  settle();
  EXPECT_EQ(clip->duration(), 5.0);
  model.setTimelineDuration(0.0);
  settle();
  model.moveKeys({keyRef(0, "position", 5.0)}, 2.0);
  settle();
  EXPECT_EQ(clip->duration(), 0.0) << "up to the last key";
  EXPECT_EQ(clip->length(), 7.0);
}

// What flows goes on to the end of a timeline or a clip, however long that is
// made, in the same step.
TEST_F(PhTimelineModelTest, WhatFlowsGoesToTheEnd) {
  const auto flowing = [](PhAnimationClip &clip) {
    auto &track = clip.track("spin", "float");
    track.ensureChannels(1);
    track.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Linear});
    track.channel(0).insertKey({3.0, 1.0, PhKeyInterp::Linear});
    PhFlowingKeys::note(track, 0.0, 3.0, 1.0);
  };
  PhAnimationClip slide = positionClip();
  flowing(slide);
  slide.setDuration(3.0);
  const auto clip = clipAsset(slide, "Slide");
  animationOn(cube)->setClip(clip);
  auto *timeline = addTimeline({other->id()});
  PhTimeline arranged = timeline->timeline();
  flowing(arranged.track(0).clips.emplace_back().animation);
  arranged.setDuration(3.0);
  timeline->setTimeline(arranged);
  open();

  const auto keys = [&](bool ofClip) {
    return ofClip ? keysIn(clip->tracks(), "spin")
                  : keysIn(*timeline, 0, "spin");
  };
  for (const bool ofClip : {true, false}) {
    SCOPED_TRACE(ofClip);
    select(ofClip ? cube : timeline->node());
    model.setTimelineDuration(9.0);
    settle();
    EXPECT_EQ(keys(ofClip), (Keys{{0.0, 0.0}, {9.0, 3.0}}));
    EXPECT_EQ(model.duration(), 9.0);
    model.setTimelineDuration(6.0);
    settle();
    EXPECT_EQ(keys(ofClip), (Keys{{0.0, 0.0}, {6.0, 2.0}}));
    commands->undo();
    commands->undo();
    settle();
    EXPECT_EQ(keys(ofClip), (Keys{{0.0, 0.0}, {3.0, 1.0}}));
    EXPECT_EQ(model.duration(), 3.0);
  }
  // A key of something else past the end takes it along.
  select(cube);
  model.moveKeys({keyRef(0, "position", 2.0)}, 4.0);
  settle();
  EXPECT_EQ(clip->duration(), 6.0);
  EXPECT_EQ(keys(true), (Keys{{0.0, 0.0}, {6.0, 2.0}}));
}

// A clip that came with a model is shown, and edited as a copy.
TEST_F(PhTimelineModelTest, AModelsClipIsEditedAsACopy) {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);
  const auto walk = clipAsset(positionClip(), "Walk");
  auto container = std::make_shared<PhSceneContainer3dResource>();
  resources->createInternal("timeline-model-test-model",
                            [container] { return container; });
  container->addResource("Walk", "Walk", "AnimationClipResource", walk);
  container->publishInto(*resources);
  auto *animation = animationOn(cube);
  animation->setClip(walk);
  animation->setClips({walk, clipAsset({}, "Run")});
  open();
  select(cube);
  EXPECT_TRUE(model.showsClip());
  EXPECT_TRUE(model.readOnly());
  model.moveKeys({keyRef(0, "position", 2.0)}, -0.5);
  model.setLoop(true);
  settle();
  EXPECT_DOUBLE_EQ(walk->length(), 2.0);
  EXPECT_FALSE(walk->loop());
  // Nor by auto key: the cube is what is changed.
  model.setAutoKey(true);
  model.setPlayhead(1.0);
  settle();
  place(cube, 7.0f);
  EXPECT_EQ(keysIn(walk->tracks(), "position").size(), 2u);
  model.setPreviewing(false);
  settle();
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 7.0f);
  commands->undo();
  settle();

  const auto copy = clipAsset({}, "Walk Copy");
  model.replaceWithCopy(copy);
  settle();
  EXPECT_FALSE(model.readOnly());
  EXPECT_EQ(model.clipId().toStdString(), copy->id());
  EXPECT_DOUBLE_EQ(copy->length(), 2.0);
  EXPECT_EQ(animation->clip().get(), copy.get());
  EXPECT_EQ(animation->clips()[0], copy);
  commands->undo();
  settle();
  EXPECT_EQ(animation->clip().get(), walk.get());
  EXPECT_EQ(animation->clips()[0], walk) << "both in one step";
  resources->destroy(walk->id());
  resources->destroy("timeline-model-test-model");
}

// An asset opened is shown on what plays it, or said to be played by nothing.
TEST_F(PhTimelineModelTest, AnAssetIsShownOnWhatPlaysIt) {
  const auto idle = clipAsset(positionClip(), "Idle");
  const auto run = clipAsset({}, "Run");
  auto *animation = animationOn(cube);
  animation->setClip(idle);
  animation->setClips({run});
  auto *timeline = addTimeline({cube->id()});
  auto show = std::make_shared<PhTimelineResource>();
  show->setName("Show");
  timeline->setTimelineResource(PhRef<PhTimelineResource>(show));
  open();
  select(other);

  model.showAsset(run);
  settle();
  EXPECT_EQ(model.targetName(), "Cube");
  EXPECT_EQ(model.clipId().toStdString(), run->id());
  model.showAsset(show);
  settle();
  EXPECT_TRUE(model.hasTarget());
  EXPECT_FALSE(model.showsClip());

  model.showAsset(clipAsset({}, "Lost"));
  settle();
  EXPECT_FALSE(model.hasTarget());
  EXPECT_TRUE(model.emptyText().contains("Lost"));
  select(cube);
  EXPECT_TRUE(model.showsClip());
}

// A Timeline that plays an asset is edited there.
TEST_F(PhTimelineModelTest, ATimelineAssetIsEditedInItsPlace) {
  auto *timeline = addTimeline({cube->id()});
  auto show = std::make_shared<PhTimelineResource>();
  timeline->setTimelineResource(PhRef<PhTimelineResource>(show));
  open();
  select(timeline->node());
  EXPECT_FALSE(model.readOnly());
  EXPECT_EQ(model.tracks().size(), 0) << "the asset's, not its own";
  model.addTrack(PhTimelineTrackKind::Marker, QStringLiteral("Cues"));
  settle();
  EXPECT_EQ(model.tracks().size(), 1);
  ASSERT_EQ(show->timeline()->tracks().size(), 1u);
  EXPECT_EQ(show->timeline()->tracks()[0].name, "Cues");
  commands->undo();
  settle();
  EXPECT_EQ(model.tracks().size(), 0);
}

// A Lottie layer is played by a Media track's clip, and led by its position.
TEST_F(PhTimelineModelTest, ALottieIsAmongTheMedia) {
  auto composite = std::make_shared<PhSceneComposite>();
  auto *layer = composite->createLayer("Loader");
  auto lottie = std::make_shared<PhLottieLayerComponent>();
  const auto path = std::filesystem::temp_directory_path() /
                    "PhTimelineModelTest_ALottie.json";
  std::ofstream(path)
      << R"({"v":"5.9.0","fr":30,"ip":0,"op":60,"w":100,"h":100,)"
         R"("slots":{"fill":{"p":{"a":0,"k":[1,0,0]}}},"layers":[)"
         R"({"ty":4,"ip":0,"op":60,"ks":{"o":{"a":0,"k":50,"sid":"fade"}},)"
         R"("shapes":[{"ty":"fl","c":{"sid":"fill"}},{"ty":"gf","t":1,)"
         R"("o":{"k":100},"s":{"k":[0,0]},"e":{"k":[100,0]},"g":{"p":2,)"
         R"("k":{"a":0,"k":[0,1,0,0,1,0,0,1]},"sid":"sky"}}]}]})";
  auto animation = std::make_shared<PhLottieResource>();
  animation->loadSource(path.string());
  animation->load();
  std::error_code ignored;
  std::filesystem::remove(path, ignored);
  lottie->setAnimation(PhRef<PhLottieResource>(animation));
  layer->addComponent(lottie);
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  PhTimeline tl;
  tl.addTrack(PhTimelineTrackKind::Animation, "Loader").target = lottie->id();
  timeline->setTimeline(tl);
  auto *host = composite->createLayer("Timeline");
  host->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector<std::string>{host->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  EXPECT_TRUE(listsId(model.candidates()["media"].toList(), lottie->id()));
  EXPECT_FALSE(listsId(model.candidates()["nodes"].toList(), lottie->id()));
  EXPECT_TRUE(keyablePaths(model, 0).contains("position"));
  // What its file leaves open, by the names there.
  EXPECT_TRUE(keyablePaths(model, 0).contains("values[fill]"));
  EXPECT_TRUE(keyablePaths(model, 0).contains("values[fade]"));
  // A gradient as a whole. What a key puts there is as if it was set.
  ASSERT_TRUE(keyablePaths(model, 0).contains("values[sky]"));
  model.addKey(0, "values[sky]");
  settle();
  model.setPlayhead(1.0);
  settle();
  const PhColor green(0.0f, 1.0f, 0.0f, 1.0f);
  lottie->setValue("sky", PhGradient({{0.0f, green}, {1.0f, green}}).toPlain());
  model.addKey(0, "values[sky]");
  settle();
  EXPECT_EQ(keysOf(model, 0, "values[sky]").size(), 2);
  model.setPlayhead(0.5);
  settle();
  const auto values =
      lottie->values().getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(values && values->contains("sky"));
  EXPECT_FALSE(values->at("sky").getAs<PhGradient>()) << "not plain";
  const auto sky = PhGradient::fromPlain(values->at("sky"));
  ASSERT_TRUE(sky);
  ASSERT_EQ(sky->stops().size(), 2u);
  EXPECT_NEAR(sky->stops()[0].color.r, 0.5f, 0.05f);
  EXPECT_NEAR(sky->stops()[0].color.g, 0.5f, 0.05f);
}

// The path of a Shape has no row in the panel, and is keyed all the same while
// the Shape is drawn by it: the whole of it, however many points it has.
TEST_F(PhTimelineModelTest, AShapesPathIsKeyedAsAWhole) {
  auto composite = std::make_shared<PhSceneComposite>();
  auto *layer = composite->createLayer("Blob");
  auto shape = std::make_shared<PhShapeLayerComponent>();
  shape->setKind(PhShapeLayerComponent::Kind::Ellipse);
  layer->addComponent(shape);
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  PhTimeline tl;
  tl.addTrack(PhTimelineTrackKind::Animation, "Blob").target = shape->id();
  timeline->setTimeline(tl);
  auto *host = composite->createLayer("Timeline");
  host->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector<std::string>{host->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  EXPECT_FALSE(keyablePaths(model, 0).contains("vectorShape"))
      << "it is an ellipse";
  shape->setKind(PhShapeLayerComponent::Kind::Path);
  shape->setVectorShape(PhVectorShape2d());
  model.refresh();
  settle();
  ASSERT_TRUE(keyablePaths(model, 0).contains("vectorShape"));

  model.addKey(0, "vectorShape");
  settle();
  model.setPlayhead(2.0);
  settle();
  PhVectorShape2d wide;
  wide.setPoints(
      {{0.0f, 0.2f}, {1.0f, 0.2f}, {1.0f, 0.8f}, {0.5f, 0.9f}, {0.0f, 0.8f}});
  shape->setVectorShape(wide);
  model.addKey(0, "vectorShape");
  settle();
  ASSERT_EQ(keysOf(model, 0, "vectorShape").size(), 2);
  const QVariantMap row = propertiesOf(model, 0)[0].toMap();
  EXPECT_EQ(row["label"].toString(), QStringLiteral("path"));
  // Its curve is how far it has come: from the first key to the second.
  const QVariantMap channel = row["channels"].toList()[0].toMap();
  EXPECT_TRUE(channel["whole"].toBool());
  EXPECT_EQ(channel["keys"].toList()[1].toMap()["value"].toDouble(), 1.0);

  model.setPlayhead(1.0);
  settle();
  EXPECT_NEAR(shape->vectorShape().points().front().x(), 0.1f, 1e-3f)
      << "halfway from 0.2";
  model.setPlayhead(2.0);
  settle();
  EXPECT_EQ(shape->vectorShape().pointCount(), 5u);
  model.setPlayhead(0.0);
  settle();
  EXPECT_EQ(shape->vectorShape().pointCount(), 4u);
}

// The values a layer's graph declares are keyed one by one, by their names,
// from what they are: what the layer sets, or else the graph's own.
TEST_F(PhTimelineModelTest, AValueOfALayersGraphIsKeyedByItsName) {
  namespace fs = std::filesystem;
  using Members = std::map<std::string, PhVariant>;
  const fs::path root = fs::temp_directory_path() / "PhTimelineGraphValues";
  const fs::path before = PhFilePath::projectRoot();
  fs::remove_all(root);
  fs::create_directories(root);
  PhFilePath::setProjectRoot(root);
  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  while (!providers.getNames("shaderGraph").empty())
    providers.remove("shaderGraph", providers.getNames("shaderGraph").front());
  providers.add<PhShaderGraphCompiler>(std::make_shared<FakeShaderCompiler>());
  auto graph = std::make_shared<PhLayerShaderResource>();

  auto composite = std::make_shared<PhSceneComposite>();
  auto *layer = composite->createLayer("Glow");
  auto component = std::make_shared<PhShaderGraphLayerComponent>();
  component->setGraph(PhRef<PhLayerShaderResource>(graph));
  component->setValue("wear", PhVariant(0.75));
  layer->addComponent(component);
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  PhTimeline tl;
  tl.addTrack(PhTimelineTrackKind::Animation, "Glow").target = component->id();
  timeline->setTimeline(tl);
  auto *host = composite->createLayer("Timeline");
  host->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector<std::string>{host->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  EXPECT_FALSE(keyablePaths(model, 0).contains("values[wear]"))
      << "nothing is compiled yet";
  graph->setModel(PhArchive::object());
  ASSERT_TRUE(graph->waitBuilt(std::chrono::seconds(10)));
  model.refresh();
  settle();

  QStringList labels;
  for (const QVariant &p : model.animatableOf(0))
    labels << p.toMap()["label"].toString() + ":" +
                  p.toMap()["typeName"].toString();
  EXPECT_TRUE(labels.contains("tint:Color")) << labels.join(" ").toStdString();
  EXPECT_TRUE(labels.contains("offset:Vector2f"));
  EXPECT_TRUE(labels.contains("wear:float"));
  EXPECT_FALSE(keyablePaths(model, 0).contains("values"));

  // Two keys of each, two seconds apart.
  for (const char *path : {"values[wear]", "values[tint]", "values[offset]"})
    model.addKey(0, path);
  settle();
  model.setPlayhead(2.0);
  settle();
  // One at a time: an edit scrubs, and so plays what is keyed already.
  component->setValue("wear", PhVariant(0.25));
  model.addKey(0, "values[wear]");
  settle();
  component->setValue("tint",
                      PhVariant(std::make_shared<std::vector<PhVariant>>(
                          std::vector<PhVariant>{1.0, 1.0, 0.0, 1.0})));
  model.addKey(0, "values[tint]");
  settle();
  EXPECT_EQ(keysOf(model, 0, "values[wear]").size(), 2);
  EXPECT_EQ(propertiesOf(model, 0)[0].toMap()["label"].toString(), "wear");

  const auto numbers = [&](const char *name) {
    std::vector<double> out;
    const auto members = component->values().getAs<Members>();
    if (!members || !members->contains(name))
      return out;
    if (members->at(name).isNumeric())
      return std::vector<double>{members->at(name).toDouble()};
    if (const auto list = members->at(name).getAs<std::vector<PhVariant>>())
      for (const PhVariant &number : *list)
        out.push_back(number.toDouble());
    return out;
  };
  model.setPlayhead(0.0);
  settle();
  EXPECT_EQ(numbers("wear"), std::vector<double>{0.75});
  EXPECT_EQ(numbers("tint"), (std::vector<double>{0.25, 0.5, 0.75, 1.0}))
      << "the graph's own, which the layer had not set";
  EXPECT_EQ(numbers("offset"), (std::vector<double>{1.0, 2.0}));
  model.setPlayhead(1.0);
  settle();
  ASSERT_EQ(numbers("wear").size(), 1u);
  EXPECT_NEAR(numbers("wear")[0], 0.5, 1e-3);
  ASSERT_EQ(numbers("tint").size(), 4u);
  EXPECT_NEAR(numbers("tint")[0], 0.625, 1e-3);
  EXPECT_NEAR(numbers("tint")[2], 0.375, 1e-3);

  model.setSelection({});
  providers.remove("shaderGraph", "fake");
  PhFilePath::setProjectRoot(before);
  fs::remove_all(root);
}

// What a marker does is shown on it, and one that jumps nowhere is marked.
TEST_F(PhTimelineModelTest, AMarkerShowsWhatItDoes) {
  auto *timeline = addTimeline({});
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Marker, "Markers");
  for (const auto &[name, start] :
       {std::pair("Again", 1.0), std::pair("Back", 2.0)}) {
    PhTimelineClip clip;
    clip.reference = name;
    clip.start = start;
    track.clips.push_back(clip);
  }
  timeline->setTimeline(tl);
  open();
  select(timeline->node());
  const auto marker = [&](int clip) {
    return trackAt(model, 0)["clips"].toList().value(clip).toMap();
  };
  EXPECT_EQ(marker(1)["action"].toInt(), 0);
  EXPECT_EQ(marker(1)["label"].toString(), "Back");

  model.setMarkerAction(0, 1, static_cast<int>(PhTimelineMarkerAction::Jump),
                        "Again");
  settle();
  EXPECT_EQ(timeline->timeline().tracks()[0].clips[1].jumpTo, "Again");
  EXPECT_EQ(marker(1)["jumpTo"].toString(), "Again");
  EXPECT_TRUE(marker(1)["label"].toString().contains("Again"));
  EXPECT_FALSE(marker(1)["missing"].toBool());
  model.deleteClip(0, 0);
  settle();
  EXPECT_TRUE(marker(0)["missing"].toBool());
  commands->undo();
  commands->undo();
  settle();
  EXPECT_EQ(marker(1)["action"].toInt(), 0);
}

// A Variables asset is a target as an object of the scene is, its variables
// what can be keyed on it.
TEST_F(PhTimelineModelTest, AVariableIsKeyedAsAPropertyIs) {
  auto show = std::make_shared<PhVariablesResource>();
  show->setName("Show");
  show->setVariables({"level (number 0..1) = 0.5", "tint (color)", "at (vec2)",
                      "on (bool)", "part (text)"});
  auto *timeline = addTimeline({show->id()});
  open();
  select(timeline->node());
  EXPECT_EQ(trackAt(model, 0)["note"].toString(), "→ Show");
  EXPECT_EQ(keyablePaths(model, 0),
            (QStringList{"current[level]", "current[tint]", "current[at]",
                         "current[on]"}));
  model.addKey(0, "current[level]");
  settle();
  const auto rows = propertiesOf(model, 0);
  ASSERT_EQ(rows.size(), 1);
  EXPECT_EQ(rows[0].toMap()["label"].toString(), "level");
  const PhTimeline tl = timeline->timeline();
  EXPECT_EQ(tl.sampleTrack(0, 0.0).at(0).value.toReal(), 0.5);
}

// Other timelines are what a Timeline track's clips play, but for those that
// play this one.
TEST_F(PhTimelineModelTest, ATimelineIsAClipOfAnother) {
  auto *show = addTimeline({});
  show->node()->setName("Show");
  auto *part = addTimeline({cube->id()});
  part->node()->setName("Part");
  PhTimeline tl = part->timeline();
  tl.setDuration(3.0);
  part->setTimeline(tl);
  open();
  select(show->node());
  const auto kind = PhTimelineTrackKind::Timeline;
  const auto offered = [&] { return model.candidates()["timelines"].toList(); };
  ASSERT_EQ(offered().size(), 1) << "not itself";
  EXPECT_EQ(offered()[0].toMap()["name"].toString(), "Part");
  model.addTrack(kind, "Timelines");
  model.addClip(0, 1.0, 0.0, QString::fromStdString(part->id()));
  settle();
  const auto clip = [&] {
    return trackAt(model, 0)["clips"].toList().value(0).toMap();
  };
  EXPECT_EQ(clip()["label"].toString(), "Part");
  EXPECT_EQ(clip()["duration"].toDouble(), 3.0) << "as long as it is";
  EXPECT_FALSE(clip()["missing"].toBool());
  model.setClipSpeed(0, 0, 2.0);
  settle();
  EXPECT_EQ(clip()["timeScale"].toDouble(), 2.0);

  QString asked;
  QObject::connect(&model, &PhTimelineModel::nodeRequested, &model,
                   [&](const QString &node, const QString &) { asked = node; });
  model.openTimelineOf(0, 0);
  EXPECT_EQ(asked.toStdString(), part->node()->id());

  // From the other side: that one has nothing to play, and says so of a clip
  // that is there all the same.
  select(part->node());
  EXPECT_TRUE(offered().isEmpty());
  model.addTrack(kind, "Timelines");
  model.addClip(1, 0.0, 1.0, QString::fromStdString(show->id()));
  settle();
  EXPECT_TRUE(
      trackAt(model, 1)["clips"].toList()[0].toMap()["missing"].toBool());
}

// Another scene that is open is what a Scene track's clips play.
TEST_F(PhTimelineModelTest, AnotherSceneIsAClip) {
  auto *film = addTimeline({});
  open();
  PhSceneBoard::publishScene({.id = "cut",
                              .name = "First Cut",
                              .player = std::make_shared<PhScenePlayer>(),
                              .duration = 12.0});
  select(film->node());
  model.addTrack(PhTimelineTrackKind::Scene, "Scenes");
  settle();
  const auto offered = model.candidates()["scenes"].toList();
  ASSERT_EQ(offered.size(), 1) << "not this one";
  EXPECT_EQ(offered[0].toMap()["name"].toString(), "First Cut");
  model.addClip(0, 1.0, 0.0, "cut");
  settle();
  const auto clip = [&] {
    return trackAt(model, 0)["clips"].toList().value(0).toMap();
  };
  EXPECT_EQ(clip()["label"].toString(), "First Cut");
  EXPECT_EQ(clip()["duration"].toDouble(), 12.0) << "as long as it is";
  EXPECT_FALSE(clip()["missing"].toBool());
  model.setClipFades(0, 0, 0.5, 1.0);
  settle();
  EXPECT_EQ(clip()["fadeIn"].toDouble(), 0.5);
  EXPECT_EQ(film->timeline().tracks()[0].clips[0].fadeOut, 1.0);

  PhSceneBoard::forgetScene("cut");
  model.refresh();
  settle();
  EXPECT_TRUE(clip()["missing"].toBool());
}

// What an Animation can play is what the clips of an Animation Clips track do.
TEST_F(PhTimelineModelTest, AnAnimationsClipIsAClipOfATimeline) {
  auto *show = addTimeline({});
  PhAnimationComponent3d *animation = animationOn(cube);
  const auto slide = clipAsset(positionClip(), "Slide");
  const auto pose = clipAsset({}, "Pose");
  animation->setClips({slide, pose});
  open();
  select(show->node());
  const auto offered = model.candidates()["animations"].toList();
  ASSERT_EQ(offered.size(), 1);
  EXPECT_TRUE(listsId(offered, animation->id()));

  const auto kind = PhTimelineTrackKind::AnimationClips;
  model.addTrack(kind, "Cube");
  settle();
  EXPECT_TRUE(trackAt(model, 0)["noteWarns"].toBool()) << "of nobody yet";
  model.setTrackTarget(0, QString::fromStdString(animation->id()));
  settle();
  EXPECT_FALSE(trackAt(model, 0)["noteWarns"].toBool());
  EXPECT_TRUE(trackAt(model, 0)["note"].toString().contains("Cube"));
  const auto playable = trackAt(model, 0)["candidates"].toList();
  ASSERT_EQ(playable.size(), 2);
  EXPECT_EQ(playable[0].toMap()["name"].toString(), "Slide");
  EXPECT_EQ(playable[0].toMap()["duration"].toDouble(), 2.0);

  model.addClip(0, 1.0, 0.0, QString::fromStdString(slide->id()));
  model.addClip(0, 4.0, 0.0, QString::fromStdString(pose->id()));
  model.addClip(0, 9.0, 1.0, "Hop");
  settle();
  const auto clip = [&](int index) {
    return trackAt(model, 0)["clips"].toList().value(index).toMap();
  };
  EXPECT_EQ(clip(0)["label"].toString(), "Slide");
  EXPECT_EQ(clip(0)["duration"].toDouble(), 2.0) << "as long as it is";
  EXPECT_FALSE(clip(0)["missing"].toBool());
  EXPECT_GT(clip(1)["duration"].toDouble(), 0.0) << "a pose has no length";
  EXPECT_TRUE(clip(2)["missing"].toBool());

  model.setClipFades(0, 0, 0.5, 0.25);
  model.setClipSpeed(0, 0, 2.0);
  model.setClipFrom(0, 0, 0.5);
  settle();
  EXPECT_EQ(clip(0)["fadeIn"].toDouble(), 0.5);
  EXPECT_EQ(clip(0)["fadeOut"].toDouble(), 0.25);
  EXPECT_EQ(clip(0)["timeScale"].toDouble(), 2.0);
  EXPECT_EQ(clip(0)["from"].toDouble(), 0.5);
  EXPECT_EQ(clip(0)["room"].toDouble(), 0.25);

  // Looked at where the scene stands still.
  model.setPlayhead(2.0);
  settle();
  EXPECT_NEAR(cube->transform().position().x(), 10.0f, 1e-3f)
      << "0.5 s in and 1 s at twice the pace: past its end";
  model.setPlayhead(1.5);
  settle();
  EXPECT_NEAR(cube->transform().position().x(), 7.5f, 1e-3f);

  commands->undo();
  settle();
  EXPECT_EQ(clip(0)["from"].toDouble(), 0.0);
}

// To be recorded it has to be taken hold of, which selects it.
TEST_F(PhTimelineModelTest, ATimelineThatRecordsStaysAsItsTargetIsPicked) {
  auto *timeline = addTimeline({cube->id()});
  animationOn(cube)->setClip(clipAsset(positionClip(), "Slide"));
  open();
  select(timeline->node());
  model.setRecording(true);
  model.play();
  settle();
  select(cube);
  EXPECT_FALSE(model.showsClip());
  EXPECT_TRUE(timeline->playing());
  select(other);
  EXPECT_FALSE(timeline->playing()) << "it has nothing to do with that";

  select(timeline->node());
  model.setRecording(false);
  settle();
  select(cube);
  EXPECT_TRUE(model.showsClip());
}

// The clips in a blend space are what is keyed of one.
TEST_F(PhTimelineModelTest, TheClipsOfABlendSpaceAreEdited) {
  PhAnimationComponent3d *animation = animationOn(cube);
  const auto walk = clipAsset(positionClip(), "Walk");
  const auto run = clipAsset(positionClip(), "Run");
  auto space = std::make_shared<PhBlendSpaceResource>();
  space->setPoints({{PhRef<PhAnimationClipResource>(walk), {0.0f, 0.0f}},
                    {PhRef<PhAnimationClipResource>(run), {1.0f, 0.0f}}});
  animation->setClip(PhRef<PhAnimationResource>(space));
  open();
  select(cube);
  EXPECT_TRUE(model.showsClip());
  ASSERT_EQ(model.clips().size(), 2);
  EXPECT_EQ(model.clipId().toStdString(), walk->id());
  model.chooseClip(QString::fromStdString(run->id()));
  settle();
  EXPECT_EQ(model.clipId().toStdString(), run->id());
  model.setPlayhead(0.5);
  settle();
  model.addKey(0, "scale");
  settle();
  EXPECT_EQ(pathsOf(*run).size(), 2u);
  EXPECT_EQ(pathsOf(*walk).size(), 1u);
}

TEST_F(PhTimelineModelTest, TheTempoIsSetTakenFromTheClockAndUndone) {
  PhTimelineComponent3d *timeline = addTimeline({cube->id()});
  open();
  select(timeline->node());
  EXPECT_EQ(model.tempo(), 0.0);
  model.setBeats(90.0, 6, 8, 1.5);
  settle();
  EXPECT_EQ(model.tempo(), 90.0);
  EXPECT_EQ(model.beatsPerBar(), 6);
  EXPECT_EQ(model.beatUnit(), 8);
  EXPECT_EQ(model.firstBar(), 1.5);
  EXPECT_EQ(timeline->timeline().tempo(), 90.0);

  auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>();
  ASSERT_NE(audio, nullptr);
  audio->music().setTempo(132.0);
  audio->music().setTimeSignature(3, 4);
  model.takeBeatsFromClock();
  settle();
  EXPECT_EQ(model.tempo(), 132.0);
  EXPECT_EQ(model.beatsPerBar(), 3);
  EXPECT_EQ(model.beatUnit(), 4);
  EXPECT_EQ(model.firstBar(), 1.5) << "the clock has none";

  commands->undo();
  settle();
  EXPECT_EQ(model.tempo(), 90.0);
  EXPECT_EQ(model.beatUnit(), 8);
  commands->undo();
  settle();
  EXPECT_EQ(model.tempo(), 0.0);
}

int main(int argc, char **argv) {
  // The snapshots under test arrive as queued connections, and without a
  // QCoreApplication processEvents() delivers nothing.
  // For its clipboard, one of its own: not that of whoever runs this.
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// ── Auto key ─────────────────────────────────────────────────────────────────

// What is changed is keyed at the playhead, and one undo takes both back.
TEST_F(PhTimelineModelTest, AutoKeyKeysWhatIsChanged) {
  auto *timeline = addTimeline({cube->id()});
  open();
  select(timeline->node());
  place(cube, 1.0f);
  EXPECT_TRUE(keysIn(*timeline, 0, "position").empty()) << "it is off";

  model.setAutoKey(true);
  settle();
  EXPECT_TRUE(model.autoKey());
  place(cube, 2.0f);
  EXPECT_EQ(keysIn(*timeline, 0, "position"), (Keys{{0.0, 2.0}}));
  model.setPlayhead(1.0);
  settle();
  const size_t steps = commands->cursorPosition();
  place(cube, 5.0f);
  EXPECT_EQ(keysIn(*timeline, 0, "position"), (Keys{{0.0, 2.0}, {1.0, 5.0}}));
  EXPECT_EQ(commands->cursorPosition(), steps + 1);
  EXPECT_EQ(keysOf(model, 0, "position").size(), 2) << "it is shown";
  // Again, where there is a key: that is the one.
  place(cube, 6.0f);
  EXPECT_EQ(keysIn(*timeline, 0, "position"), (Keys{{0.0, 2.0}, {1.0, 6.0}}));

  model.setPlayhead(0.5);
  settle();
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 4.0f);
  commands->undo();
  commands->undo();
  settle();
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 2.0f);
  EXPECT_EQ(keysIn(*timeline, 0, "position"), (Keys{{0.0, 2.0}}));
  commands->redo();
  settle();
  EXPECT_EQ(keysIn(*timeline, 0, "position"), (Keys{{0.0, 2.0}, {1.0, 5.0}}));
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 3.5f) << "at 0.5";
}

// Changed for the first time later on, it goes there from what it was.
TEST_F(PhTimelineModelTest, AutoKeyStartsFromWhatItWas) {
  auto *timeline = addTimeline({cube->id()});
  open();
  select(timeline->node());
  place(cube, 3.0f);
  model.setAutoKey(true);
  model.setPlayhead(2.0);
  settle();
  place(cube, 7.0f);
  EXPECT_EQ(keysIn(*timeline, 0, "position"), (Keys{{0.0, 3.0}, {2.0, 7.0}}));
  // Only once: a property that has keys has a beginning.
  model.setPlayhead(4.0);
  settle();
  place(cube, 9.0f);
  EXPECT_EQ(keysIn(*timeline, 0, "position"),
            (Keys{{0.0, 3.0}, {2.0, 7.0}, {4.0, 9.0}}));

  // Where its clip begins, if that is not the timeline's beginning.
  PhTimeline tl = timeline->timeline();
  auto tracks = tl.tracks();
  tracks[0].clips[0].start = 1.0;
  tl.setTracks(tracks);
  timeline->setTimeline(tl);
  set(cube, "scale", PhVariant(std::make_shared<PhVector3f>(2.0f, 2.0f, 2.0f)));
  EXPECT_EQ(keysIn(*timeline, 0, "scale"), (Keys{{0.0, 1.0}, {3.0, 2.0}}));
}

// A gesture is keyed as it ends, by what it came to; so are several objects at
// once, each on its own track.
TEST_F(PhTimelineModelTest, AutoKeyWaitsForTheEndOfAGesture) {
  auto *timeline = addTimeline({cube->id(), other->id()});
  open();
  select(timeline->node());
  model.setAutoKey(true);
  settle();
  const size_t steps = commands->cursorPosition();
  const auto drag = [&](float x) {
    runtime->postPropertyEdits(
        5,
        [=, this](PhScene &) {
          const PhVariant to(std::make_shared<PhVector3f>(x, 0.0f, 0.0f));
          return std::vector<PhScenePropertyEdit>{
              {PhRef<PhObject>(cube), "position", to},
              {PhRef<PhObject>(other), "position", to}};
        },
        commands);
    settle();
  };
  runtime->beginPropertyEdit(5);
  drag(1.0f);
  drag(2.0f);
  EXPECT_TRUE(keysIn(*timeline, 0, "position").empty());
  runtime->endPropertyEdit(5, commands);
  settle();
  EXPECT_EQ(keysIn(*timeline, 0, "position"), (Keys{{0.0, 2.0}}));
  EXPECT_EQ(keysIn(*timeline, 1, "position"), (Keys{{0.0, 2.0}}));
  EXPECT_EQ(commands->cursorPosition(), steps + 1);
}

// What is on an animated node is animated with it, on a track of its own. What
// the timeline has nothing of is not, nor is the timeline itself, nor something
// that is switched off to see the rest.
TEST_F(PhTimelineModelTest, AutoKeyKnowsWhatIsAnimated) {
  auto *light = cube->createComponent("LightComponent3d");
  auto *timeline = addTimeline({cube->id()});
  open();
  select(timeline->node());
  model.setAutoKey(true);
  settle();
  set(light, "intensity", PhVariant(4.0f));
  ASSERT_EQ(timeline->timeline().tracks().size(), 2u);
  EXPECT_EQ(timeline->timeline().tracks()[1].target, light->id());
  EXPECT_EQ(keysIn(*timeline, 1, "intensity"), (Keys{{0.0, 4.0}}));

  const PhVariant before(std::make_shared<PhTimeline>(timeline->timeline()));
  place(other, 5.0f);
  set(timeline, "loop", PhVariant(true));
  set(cube, "name", PhVariant(std::string("Box")));
  set(cube, "active", PhVariant(false));
  set(cube, "locked", PhVariant(true));
  set(cube, "locked", PhVariant(false));
  EXPECT_TRUE(PhReflectionArchive::valueEquals(
      timeline->getProperty("timeline"), before));
  // A switch that has keys gets more of them.
  model.addKey(0, "active");
  settle();
  model.setPlayhead(1.0);
  settle();
  set(cube, "active", PhVariant(true));
  EXPECT_EQ(keysIn(*timeline, 0, "active"), (Keys{{0.0, 0.0}, {1.0, 1.0}}));

  // Locked, the timeline is left as it is, and the edit is made.
  timeline->setLocked(true);
  place(cube, 8.0f);
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 8.0f);
  EXPECT_TRUE(keysIn(*timeline, 0, "position").empty());
}

// While it plays the playhead is nowhere in particular; that is for recording.
TEST_F(PhTimelineModelTest, AutoKeyMakesNoneWhileItPlays) {
  auto *timeline = addTimeline({cube->id()});
  open();
  scene->load();
  select(timeline->node());
  model.setTimelineDuration(5.0);
  model.setAutoKey(true);
  settle();
  double clock = 0.0;
  timeline->player().setClock([&clock] { return clock; });
  model.play();
  settle();
  clock = 1.5;
  settle();
  place(cube, 4.0f);
  EXPECT_TRUE(keysIn(*timeline, 0, "position").empty());
  model.pause();
  settle();
  place(cube, 5.0f);
  const Keys keys = keysIn(*timeline, 0, "position");
  ASSERT_EQ(keys.size(), 2u);
  EXPECT_DOUBLE_EQ(keys[1].first, model.playhead());
  EXPECT_DOUBLE_EQ(keys[1].second, 5.0);
}

// Moved while it is recorded in a scene that stands still, it becomes keys and
// the scene stays as it was. What is not recorded is an edit as any.
TEST_F(PhTimelineModelTest, WhatIsRecordedIsNoEditOfTheScene) {
  auto *timeline = addTimeline({cube->id()});
  PhTimeline tl = timeline->timeline();
  auto tracks = tl.tracks();
  tracks[0].record = true;
  auto &keys = tracks[0].clips.emplace_back();
  keys.duration = 5.0;
  keys.animation.recordValue(
      "position", "Vector3f", 0.0,
      PhVariant(std::make_shared<PhVector3f>(0.0f, 0.0f, 0.0f)));
  tl.setTracks(tracks);
  timeline->setTimeline(tl);
  cube->transform().setPosition({7.0f, 0.0f, 0.0f});
  open();
  scene->load();
  select(timeline->node());
  double clock = 0.0;
  timeline->player().setClock([&clock] { return clock; });
  const size_t before = commands->cursorPosition();
  model.setRecording(true);
  model.play();
  settle();
  const auto own = [this] {
    return PhPreviewValues::own(*cube, "position").getAs<PhVector3f>()->x();
  };
  const auto drag = [&](std::initializer_list<float> places) {
    runtime->beginPropertyEdit(5);
    for (const float x : places) {
      clock += 0.5;
      runtime->postPropertyEdit(
          5,
          [=, this](PhScene &) -> std::optional<PhScenePropertyEdit> {
            return PhScenePropertyEdit{
                PhRef<PhObject>(cube), "position",
                PhVariant(std::make_shared<PhVector3f>(x, 0.0f, 0.0f))};
          },
          commands);
      settle();
    }
    runtime->endPropertyEdit(5, commands);
    settle();
  };
  drag({1.0f, 2.0f});
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 2.0f);
  EXPECT_FLOAT_EQ(own(), 7.0f);
  drag({9.0f, 4.0f});
  EXPECT_FLOAT_EQ(own(), 7.0f);
  set(cube, "scale", PhVariant(std::make_shared<PhVector3f>(2.0f, 2.0f, 2.0f)));
  model.stop();
  settle();
  settle();
  EXPECT_GT(keysIn(*timeline, 0, "position").size(), 2u);
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 7.0f);
  EXPECT_FLOAT_EQ(cube->transform().scale().x(), 2.0f);

  // Neither is it when all of that is undone, or done again.
  const size_t after = commands->cursorPosition();
  while (commands->cursorPosition() > before)
    commands->undo();
  settle();
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 7.0f);
  EXPECT_EQ(keysIn(*timeline, 0, "position").size(), 1u);
  while (commands->cursorPosition() < after)
    commands->redo();
  settle();
  EXPECT_FLOAT_EQ(cube->transform().position().x(), 7.0f);
  EXPECT_GT(keysIn(*timeline, 0, "position").size(), 2u);
}

// An animation clip takes them as well, of all that its paths reach.
TEST_F(PhTimelineModelTest, AutoKeyKeysInAnAnimationsClip) {
  const auto clip = clipAsset(positionClip(), "Wave");
  animationOn(cube)->setClip(clip);
  auto *arm = scene->createNode("Arm");
  arm->moveNodeTo(*cube);
  open();
  select(arm);
  model.setAutoKey(true);
  model.setPlayhead(1.0);
  settle();
  place(arm, 3.0f);
  EXPECT_EQ(keysIn(clip->tracks(), "Arm:position"),
            (Keys{{0.0, 0.0}, {1.0, 3.0}}));
  place(cube, 8.0f);
  EXPECT_EQ(keysIn(clip->tracks(), "position"),
            (Keys{{0.0, 0.0}, {1.0, 8.0}, {2.0, 10.0}}));
  place(other, 8.0f);
  EXPECT_EQ(clip->tracks().size(), 2u);
  commands->undo();
  commands->undo();
  settle();
  EXPECT_EQ(keysIn(clip->tracks(), "position"),
            (Keys{{0.0, 0.0}, {2.0, 10.0}}));
}

TEST_F(PhTimelineModelTest, ATimelineOfA2dSceneIsShown) {
  auto flat = std::make_shared<PhScene2d>();
  auto *sprite = flat->createNode("Sprite");
  auto timeline = std::make_shared<PhTimelineComponent2d>();
  flat->createNode("Show")->addComponent(timeline);
  scene.reset();
  ASSERT_TRUE(scenes->registerScene(sceneName, flat));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(flat->id());
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, flat->id(),
                 std::vector<std::string>{timeline->node()->id()},
                 PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  ASSERT_TRUE(model.hasTarget());
  EXPECT_EQ(model.targetName(), "Show");
  model.addTrack(PhTimelineTrackKind::Animation, "Sprite");
  settle();
  model.setTrackTarget(0, QString::fromStdString(sprite->id()));
  settle();
  model.addKey(0, "position");
  settle();
  ASSERT_EQ(timeline->timeline().tracks().size(), 1u);
  EXPECT_TRUE(timeline->timeline().tracks()[0].keys("position"));
  EXPECT_TRUE(model.previewing());
}

// Something that a Timeline elsewhere animates shows that one, so that it can
// be changed there; of several the one shown before.
TEST_F(PhTimelineModelTest, WhatATimelineAnimatesShowsIt) {
  auto *first = addTimeline({cube->id()});
  auto *second = addTimeline({cube->id()});
  first->node()->setName("First");
  second->node()->setName("Second");
  open();
  select(cube);
  EXPECT_EQ(model.targetName(), "First");
  select(second->node());
  select(cube);
  EXPECT_EQ(model.targetName(), "Second");
  select(other);
  EXPECT_FALSE(model.hasTarget());
  select(cube);
  EXPECT_EQ(model.targetName(), "Second");

  model.setAutoKey(true);
  settle();
  place(cube, 4.0f);
  EXPECT_TRUE(keysIn(*first, 0, "position").empty());
  EXPECT_EQ(keysIn(*second, 0, "position"), (Keys{{0.0, 4.0}}));
}

// Of several layers and the Timeline, picked in any order, the layers move:
// each on a track of its own, one step to undo, their keys then selected.
TEST_F(PhTimelineModelTest, AMotionIsPutOnAllThatIsSelected) {
  auto composite = std::make_shared<PhSceneComposite>();
  auto *canvas = composite->createLayer("Canvas");
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  canvas->setSize(PhVector2f(1000.0f, 600.0f));
  canvas->setPosition(PhVector2f(500.0f, 300.0f));
  std::vector<PhLayer *> layers;
  for (const float x : {-200.0f, 0.0f, 200.0f}) {
    auto *layer = canvas->createChild("Layer");
    layer->setSize(PhVector2f(100.0f, 50.0f));
    layer->setPosition(PhVector2f(x, 0.0f));
    layers.push_back(layer);
  }
  layers[1]->setOpacity(0.5f);
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  auto *host = composite->createLayer("Timeline");
  host->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  const auto pick = [&](std::vector<PhLayer *> picked) {
    std::vector<std::string> ids;
    for (const PhLayer *layer : picked)
      ids.push_back(layer->id());
    PhSelectionModel selection;
    selection.pick(PhSelectionModel::Kind::Node, composite->id(), ids,
                   PhSelectOp::Replace);
    model.setSelection(selection.current());
    settle();
  };
  QVariantList placed;
  QObject::connect(&model, &PhTimelineModel::keysPlaced, &model,
                   [&](const QVariantList &keys) { placed = keys; });

  pick({host});
  ASSERT_TRUE(model.hasTarget());
  EXPECT_EQ(model.motionTargets(-1).size(), 1) << "there is nothing else";
  pick({host, layers[0], layers[1], layers[2]});
  ASSERT_TRUE(model.hasTarget()) << "whichever of them is the active one";
  const QStringList targets = model.motionTargets(-1);
  ASSERT_EQ(targets.size(), 3);
  for (int i = 0; i < 3; ++i)
    EXPECT_EQ(targets[i].toStdString(), layers[static_cast<size_t>(i)]->id());

  model.putMotion("flyInLeft", targets);
  settle();
  ASSERT_EQ(model.tracks().size(), 3);
  EXPECT_EQ(placed.size(), 6);
  // Its middle is that much to the left of the canvas's edge.
  for (const PhLayer *layer : layers)
    EXPECT_NEAR(layer->position().x(), -560.0f, 0.01f) << "at the playhead";
  model.setPlayhead(2.0);
  settle();
  EXPECT_NEAR(layers[2]->position().x(), 200.0f, 0.01f);
  model.staggerKeys(placed, 0.2, false);
  settle();
  EXPECT_NEAR(keysOf(model, 2, "position")[0].toMap()["time"].toDouble(), 0.4,
              1e-9);

  // On the tracks they have now, and as each of them was.
  model.setPlayhead(0.0);
  settle();
  model.putMotion("fadeIn", targets);
  settle();
  EXPECT_EQ(model.tracks().size(), 3);
  EXPECT_FLOAT_EQ(layers[1]->opacity(), 0.0f);
  commands->undo();
  settle();
  EXPECT_FLOAT_EQ(layers[1]->opacity(), 0.5f) << "to be seen again";
  commands->redo();
  settle();
  EXPECT_FLOAT_EQ(layers[1]->opacity(), 0.0f);
  model.setPlayhead(1.0);
  settle();
  EXPECT_FLOAT_EQ(layers[0]->opacity(), 1.0f);
  EXPECT_FLOAT_EQ(layers[1]->opacity(), 0.5f);

  for (int i = 0; i < 3; ++i)
    commands->undo();
  settle();
  EXPECT_EQ(model.tracks().size(), 0) << "three steps";
  EXPECT_FLOAT_EQ(layers[1]->opacity(), 0.5f);
  EXPECT_FLOAT_EQ(layers[2]->position().x(), 200.0f);

  // Gone before it was all there, it comes back to where it is in the scene.
  for (const auto &[time, id] :
       {std::pair{1.0, "flyInLeft"}, {1.25, "flyOutTop"}, {4.0, "hop"}}) {
    model.setPlayhead(time);
    settle();
    model.putMotion(id, {targets[2]});
    settle();
  }
  model.setPlayhead(9.0);
  settle();
  EXPECT_NEAR(layers[2]->position().x(), 200.0f, 0.01f);
  EXPECT_NEAR(layers[2]->position().y(), 0.0f, 0.01f);
  for (int i = 0; i < 3; ++i)
    commands->undo();
  settle();
  EXPECT_FLOAT_EQ(layers[2]->position().x(), 200.0f);
  model.setPlayhead(1.0);
  settle();

  // Upon that another, which is taken off again: from all, in one step.
  model.putMotion("flyInLeft", targets);
  settle();
  model.setPlayhead(1.2);
  settle();
  const float x = layers[0]->position().x();
  const auto keyed = keysOf(model, 0, "position");
  model.putMotion("hop", targets);
  settle();
  model.setPlayhead(1.4);
  settle();
  EXPECT_GT(layers[0]->position().y(), 10.0f);
  model.takeOffMotion("shake", targets);
  settle();
  EXPECT_GT(layers[0]->position().y(), 10.0f) << "there is none";
  model.takeOffMotion("hop", targets);
  settle();
  EXPECT_NEAR(layers[0]->position().y(), 0.0f, 1e-3f);
  EXPECT_NEAR(layers[2]->position().y(), 0.0f, 1e-3f);
  EXPECT_EQ(keysOf(model, 0, "position"), keyed);
  commands->undo();
  settle();
  EXPECT_GT(layers[0]->position().y(), 10.0f);
  EXPECT_GT(layers[2]->position().y(), 10.0f);
  model.setPlayhead(1.2);
  settle();
  model.putMotion("shake", targets);
  settle();
  model.setPlayhead(1.4);
  settle();
  EXPECT_NEAR(layers[0]->position().y(), 0.0f, 1e-3f) << "instead of it";
  EXPECT_GT(layers[0]->position().x(), x);
  for (int i = 0; i < 3; ++i)
    commands->undo();
  settle();
  // Copied from what comes in, it is upon the place of another.
  model.setPlayhead(0.0);
  settle();
  model.putMotion("flyInLeft", {targets[0]});
  settle();
  model.setPlayhead(0.2);
  settle();
  model.putMotion("hop", {targets[0]});
  settle();
  const int keyedTracks = static_cast<int>(model.tracks().size());
  model.copyKeys(placed);
  model.putMotion("fadeIn", {targets[1]});
  settle();
  int onto = -1;
  for (int i = 0; i < model.tracks().size(); ++i)
    if (model.tracks()[i].toMap()["target"].toString() == targets[1])
      onto = i;
  ASSERT_GE(onto, 0) << keyedTracks;
  model.setPlayhead(1.0);
  settle();
  ASSERT_TRUE(model.pasteKeys(onto, {}));
  settle();
  model.setPlayhead(1.2);
  settle();
  EXPECT_NEAR(layers[1]->position().x(), 0.0f, 1e-3f) << "where it is";
  EXPECT_GT(layers[1]->position().y(), 10.0f);
  model.setPlayhead(3.0);
  settle();
  EXPECT_NEAR(layers[1]->position().y(), 0.0f, 1e-3f);
  for (int i = 0; i < 4; ++i)
    commands->undo();
  settle();
  model.setPlayhead(1.4);
  settle();
  // What comes in comes to where the other is.
  model.setPlayhead(0.0);
  settle();
  model.putMotion("flyInLeft", {targets[0]});
  settle();
  model.copyKeys(placed);
  model.putMotion("fadeIn", {targets[2]});
  settle();
  onto = -1;
  for (int i = 0; i < model.tracks().size(); ++i)
    if (model.tracks()[i].toMap()["target"].toString() == targets[2])
      onto = i;
  ASSERT_GE(onto, 0);
  model.setPlayhead(1.0);
  settle();
  ASSERT_TRUE(model.pasteKeys(onto, {}));
  settle();
  EXPECT_LT(layers[2]->position().x(), 0.0f);
  model.setPlayhead(3.0);
  settle();
  EXPECT_NEAR(layers[2]->position().x(), 200.0f, 0.01f) << "where it is";
  for (int i = 0; i < 3; ++i)
    commands->undo();
  settle();
  model.setPlayhead(1.4);
  settle();
  // Saved, it is put on any of them.
  {
    const OwnUser user("PhTimelineModelTest_OwnMotions");
    model.setPlayhead(0.0);
    settle();
    model.putMotion("flyInLeft", {targets[0]});
    settle();
    ASSERT_TRUE(model.saveMotion(placed, "Mine", false));
    EXPECT_FALSE(model.saveMotion({}, "None", false));
    const auto saved = PhOwnMotions::all();
    ASSERT_EQ(saved.size(), 1u);
    commands->undo();
    settle();
    model.putOwnMotion(QString::fromStdString(saved[0].id),
                       {targets[1], targets[2]});
    settle();
    EXPECT_EQ(placed.size(), 4);
    EXPECT_NEAR(layers[1]->position().x(), -560.0f, 0.01f);
    EXPECT_NEAR(layers[2]->position().x(), -560.0f, 0.01f);
    model.setPlayhead(2.0);
    settle();
    EXPECT_NEAR(layers[1]->position().x(), 0.0f, 0.01f);
    EXPECT_NEAR(layers[2]->position().x(), 200.0f, 0.01f);
    model.setPlayhead(0.0);
    settle();
    commands->undo();
    settle();
    EXPECT_NEAR(layers[2]->position().x(), 200.0f, 0.01f) << "in one step";
    model.setPlayhead(1.4);
    settle();
  }
  // The only one there is goes with its property.
  model.putMotion("hop", {targets[0]});
  settle();
  model.setPlayhead(1.6);
  settle();
  EXPECT_GT(layers[0]->position().y(), 1.0f);
  const float rest = -200.0f;
  model.takeOffMotion("hop", {targets[0]});
  settle();
  EXPECT_FLOAT_EQ(layers[0]->position().x(), rest);
  EXPECT_NEAR(layers[0]->position().y(), 0.0f, 1e-3f);
  EXPECT_TRUE(keysOf(model, 0, "position").empty());
  for (int i = 0; i < 2; ++i)
    commands->undo();
  settle();
  model.setPlayhead(1.0);
  settle();

  // Of one, what the selected track animates.
  pick({layers[0], host});
  EXPECT_EQ(model.motionTargets(-1), QStringList{targets[0]});
  // They go in the order they are listed in, whichever is the active one.
  PhSelectionModel fromBelow;
  const std::vector<std::string> rows{layers[0]->id(), layers[1]->id(),
                                      layers[2]->id(), host->id()};
  fromBelow.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{rows[3]}, PhSelectOp::Replace);
  fromBelow.pickRange(PhSelectionModel::Kind::Node, composite->id(), rows[0],
                      rows, false);
  model.setSelection(fromBelow.current());
  settle();
  EXPECT_EQ(fromBelow.activeId(), rows[0]);
  EXPECT_EQ(model.motionTargets(-1), targets);
  model.putMotion("popIn", {targets[1]});
  settle();
  pick({host});
  EXPECT_EQ(model.motionTargets(0), QStringList{targets[1]});
  // Where a layout has it, it does what leaves its place alone.
  layers[1]->setPlacement(PhLayerPlacement{});
  placed.clear();
  model.putMotion("flyInTop", {targets[1]}, 0);
  settle();
  EXPECT_TRUE(placed.isEmpty());
  model.putMotion("fadeOut", {targets[1]}, 0);
  settle();
  EXPECT_EQ(placed.size(), 2);
}

// A letter after the other: a Text Animator set up for it, keyed.
TEST_F(PhTimelineModelTest, ATextIsMovedByItsLetters) {
  using Animator = PhTextAnimatorLayerComponent;
  auto composite = std::make_shared<PhSceneComposite>();
  std::vector<PhLayer *> layers;
  for (const char *words : {"Hello World", "Title"}) {
    auto *layer = composite->createLayer(words);
    auto text = std::make_shared<PhTextLayerComponent>();
    layer->addComponent(text);
    text->setText(words);
    text->setFontSize(100);
    layers.push_back(layer);
  }
  layers.push_back(composite->createLayer("Plain"));
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  auto *host = composite->createLayer("Timeline");
  host->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{layers[0]->id(), layers[1]->id(), layers[2]->id(),
                             host->id()},
                 PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  ASSERT_TRUE(model.hasTarget());
  QVariantList placed;
  QObject::connect(&model, &PhTimelineModel::keysPlaced, &model,
                   [&](const QVariantList &keys) { placed = keys; });
  const auto animators = [&](size_t layer) {
    std::vector<Animator *> all;
    runtime->runTaskSync([&](PhScene &) {
      for (PhComponent *each : layers[layer]->nodeComponents())
        if (auto *animator = dynamic_cast<Animator *>(each))
          all.push_back(animator);
    });
    return all;
  };
  const auto at = [&](double time) {
    model.setPlayhead(time);
    settle();
  };
  const QStringList targets = model.motionTargets(-1);
  ASSERT_EQ(targets.size(), 3);
  const size_t steps = commands->cursorPosition();

  // Auto Key has nothing to add.
  model.setAutoKey(true);
  model.putTextMotion("riseIn", "letters", targets);
  settle();
  ASSERT_EQ(animators(0).size(), 1u);
  ASSERT_EQ(animators(1).size(), 1u);
  EXPECT_EQ(layers[2]->nodeComponents().size(), 0u) << "that has no text";
  EXPECT_EQ(commands->cursorPosition(), steps + 1);
  ASSERT_EQ(model.tracks().size(), 2);
  EXPECT_EQ(placed.size(), 4) << "to be staggered as any";
  EXPECT_EQ(model.tracks()[1].toMap()["name"].toString(), "Title › Rise In");
  Animator *first = animators(0)[0];
  EXPECT_EQ(first->unit(), Animator::Unit::Letters);
  EXPECT_FLOAT_EQ(first->position().y(), -60.0f);
  EXPECT_FLOAT_EQ(first->opacity(), 0.0f);
  EXPECT_FLOAT_EQ(first->progress(), 0.0f);
  EXPECT_EQ(model.tracks()[0].toMap()["properties"].toList().size(), 1);
  const auto end = keysOf(model, 0, "progress")[1].toMap()["time"].toDouble();
  EXPECT_NEAR(end, 0.5 + 9 * 0.04, 1e-9);
  EXPECT_LT(keysOf(model, 1, "progress")[1].toMap()["time"].toDouble(), end);
  at(end);
  EXPECT_FLOAT_EQ(first->progress(), 1.0f);
  model.setAutoKey(false);

  commands->undo();
  settle();
  EXPECT_TRUE(animators(0).empty());
  EXPECT_EQ(model.tracks().size(), 0);
  commands->redo();
  settle();
  ASSERT_EQ(animators(0).size(), 1u);
  EXPECT_EQ(animators(0)[0], first);
  EXPECT_EQ(model.tracks().size(), 2);

  // Another in its place, by the words: "Title" has only one.
  at(0.0);
  model.putTextMotion("popIn", "words", targets);
  settle();
  ASSERT_EQ(animators(0).size(), 1u);
  EXPECT_EQ(first->unit(), Animator::Unit::Words);
  EXPECT_FLOAT_EQ(first->position().y(), 0.0f);
  EXPECT_FLOAT_EQ(first->scale().x(), 0.0f);
  EXPECT_FLOAT_EQ(first->opacity(), 1.0f);
  EXPECT_EQ(keysOf(model, 0, "progress").size(), 2);
  EXPECT_EQ(model.tracks()[0].toMap()["name"].toString(),
            "Hello World › Pop In");
  EXPECT_EQ(animators(1)[0]->unit(), Animator::Unit::Letters);
  EXPECT_EQ(placed.size(), 2);
  commands->undo();
  settle();
  EXPECT_EQ(first->unit(), Animator::Unit::Letters);
  EXPECT_FLOAT_EQ(first->position().y(), -60.0f);

  // Out, and in again: each by an animator of its own.
  at(3.0);
  model.putTextMotion("fadeOut", "letters", {targets[0]});
  settle();
  at(6.0);
  model.putTextMotion("fadeIn", "letters", {targets[0]});
  settle();
  const auto all = animators(0);
  ASSERT_EQ(all.size(), 3u);
  const auto progress = [&] {
    std::vector<float> now;
    for (const Animator *each : all)
      now.push_back(each->progress());
    return now;
  };
  EXPECT_EQ(progress(), (std::vector{1.0f, 0.0f, 0.0f}));
  at(2.0);
  EXPECT_EQ(progress(), (std::vector{1.0f, 0.0f, 1.0f})) << "to be seen";
  at(4.0);
  EXPECT_EQ(progress(), (std::vector{1.0f, 1.0f, 1.0f})) << "it is gone";
  at(8.0);
  EXPECT_EQ(progress(), (std::vector{1.0f, 0.0f, 1.0f})) << "and back";
  at(6.0);
  commands->undo();
  settle();
  EXPECT_EQ(animators(0).size(), 2u);
  EXPECT_FLOAT_EQ(all[1]->progress(), 1.0f) << "gone as it was before";

  // Of the track of an animator it is the text that moves.
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{host->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  EXPECT_EQ(model.motionTargets(0), QStringList{targets[0]});
  model.putTextMotion("wave", "letters", {targets[0]});
  settle();
  ASSERT_EQ(animators(0).size(), 3u);
  EXPECT_EQ(animators(0)[2]->selection(), Animator::Selection::Range);
  EXPECT_LT(animators(0)[2]->offset(), 0.0f);

  // Saved with what the layer does itself, it is put on another in one step.
  {
    const OwnUser user("PhTimelineModelTest_OwnLetters");
    at(0.0);
    model.putMotion("fadeIn", {targets[0]});
    settle();
    QVariantList all;
    for (int i = 0; i < model.tracks().size(); ++i)
      for (const char *path : {"progress", "offset", "opacity"})
        if (!model.tracks()[i].toMap()["name"].toString().startsWith("Title"))
          for (const QVariant &key : keysOf(model, i, path))
            all.push_back(keyRef(i, path, key.toMap()["local"].toDouble()));
    ASSERT_GE(all.size(), 8);
    ASSERT_TRUE(model.saveMotion(all, "All of it", true));
    const auto saved = PhOwnMotions::all();
    ASSERT_EQ(saved.size(), 1u);
    const QString id = QString::fromStdString(saved[0].id);
    const size_t before = commands->cursorPosition();
    const auto was = animators(1).size();
    ASSERT_EQ(was, 1u);
    placed.clear();
    model.putOwnMotion(id, {targets[1], targets[2]});
    settle();
    EXPECT_EQ(commands->cursorPosition(), before + 1);
    EXPECT_EQ(animators(1).size(), 3u) << "the one that was there is one";
    EXPECT_TRUE(animators(2).empty());
    EXPECT_FALSE(placed.isEmpty());
    EXPECT_FLOAT_EQ(animators(1)[0]->progress(), 0.0f);
    EXPECT_FLOAT_EQ(layers[1]->opacity(), 0.0f);
    EXPECT_FLOAT_EQ(layers[2]->opacity(), 0.0f);
    at(2.5);
    EXPECT_FLOAT_EQ(layers[2]->opacity(), 1.0f);
    EXPECT_FLOAT_EQ(animators(1)[0]->progress(), 1.0f);
    at(0.0);
    commands->undo();
    commands->undo();
    settle();
    EXPECT_EQ(animators(1).size(), was);
    EXPECT_FLOAT_EQ(layers[1]->opacity(), 1.0f);
  }

  // A locked layer is left alone, and there is nothing to undo.
  runtime->runTaskSync([&](PhScene &) { layers[1]->setLocked(true); });
  const size_t before = commands->cursorPosition();
  placed.clear();
  model.putTextMotion("wave", "letters", {targets[1]});
  model.putTextMotion("none", "letters", targets);
  model.putTextMotion("wave", "none", targets);
  settle();
  EXPECT_EQ(animators(1).size(), 1u);
  EXPECT_EQ(commands->cursorPosition(), before);
  EXPECT_TRUE(placed.isEmpty());
}

// In behind an edge and out behind another: a Wipe for each, in one step with
// its keys.
TEST_F(PhTimelineModelTest, ALayerIsWipedInAndOut) {
  using Wipe = PhWipeLayerComponent;
  auto composite = std::make_shared<PhSceneComposite>();
  auto *canvas = composite->createLayer("Canvas");
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  auto *layer = canvas->createChild("Photo");
  auto *other = canvas->createChild("Other");
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  canvas->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{canvas->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  ASSERT_TRUE(model.hasTarget());
  const auto wipes = [&](PhLayer *on) {
    std::vector<Wipe *> all;
    runtime->runTaskSync([&](PhScene &) {
      for (PhComponent *each : on->nodeComponents())
        if (auto *wipe = dynamic_cast<Wipe *>(each))
          all.push_back(wipe);
    });
    return all;
  };
  const auto at = [&](double time) {
    model.setPlayhead(time);
    settle();
  };
  const auto isSeen = [&] {
    for (const Wipe *each : wipes(layer))
      if (!each->leavesAll())
        return false;
    return true;
  };
  const auto isGone = [&] {
    for (const Wipe *each : wipes(layer))
      if (each->leavesNothing())
        return true;
    return false;
  };
  const QStringList target{QString::fromStdString(layer->id())};
  const size_t steps = commands->cursorPosition();
  model.putWipeMotion("wipeInLeft",
                      {target[0], QString::fromStdString(other->id()),
                       QString::fromStdString(canvas->id())});
  settle();
  EXPECT_EQ(commands->cursorPosition(), steps + 1);
  ASSERT_EQ(wipes(layer).size(), 1u);
  EXPECT_EQ(wipes(other).size(), 1u);
  EXPECT_EQ(wipes(canvas).size(), 0u);
  ASSERT_EQ(model.tracks().size(), 2);
  EXPECT_EQ(model.tracks()[0].toMap()["name"].toString(),
            "Photo › Wipe from Left");
  EXPECT_TRUE(isGone()) << "as it is at the playhead";
  const auto keys = keysOf(model, 0, "progress");
  ASSERT_EQ(keys.size(), 2);
  EXPECT_NEAR(keys[1].toMap()["time"].toDouble(), 0.7, 1e-9);
  at(0.35);
  EXPECT_NEAR(wipes(layer)[0]->progress(), 0.5f, 1e-4f) << "eased both ways";

  // Another in its place keeps how soft it was made.
  Wipe *first = wipes(layer)[0];
  runtime->runTaskSync([&](PhScene &) { first->setSoftness(0.2f); });
  at(0.0);
  model.putWipeMotion("wipeInIris", target);
  settle();
  ASSERT_EQ(wipes(layer).size(), 1u);
  EXPECT_EQ(wipes(layer)[0]->kind(), Wipe::Kind::Iris);
  EXPECT_FLOAT_EQ(wipes(layer)[0]->softness(), 0.2f);
  EXPECT_EQ(keysOf(model, 0, "progress").size(), 2);
  EXPECT_EQ(model.tracks()[0].toMap()["name"].toString(),
            "Photo › Wipe as a Circle");

  at(3.0);
  model.putWipeMotion("wipeOutRight", target);
  settle();
  EXPECT_TRUE(isSeen());
  at(6.0);
  model.putWipeMotion("wipeInTop", target);
  settle();
  ASSERT_EQ(wipes(layer).size(), 3u);
  EXPECT_TRUE(wipes(layer)[1]->leaving());
  for (const auto &[time, seen] : {std::pair{0.0, false},
                                   {2.0, true},
                                   {4.0, false},
                                   {6.0, false},
                                   {7.0, true},
                                   {9.0, true}}) {
    at(time);
    EXPECT_EQ(isSeen(), seen) << time;
    EXPECT_EQ(isGone(), !seen) << time;
  }
  for (int i = 0; i < 4; ++i)
    commands->undo();
  settle();
  EXPECT_TRUE(wipes(layer).empty());
  EXPECT_EQ(model.tracks().size(), 0);
}

// Light goes over it and is gone again, and another time as it was set up.
TEST_F(PhTimelineModelTest, ALayerShines) {
  using Shine = PhShineLayerComponent;
  auto composite = std::make_shared<PhSceneComposite>();
  auto *canvas = composite->createLayer("Canvas");
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  auto *layer = canvas->createChild("Logo");
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  canvas->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{canvas->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  const auto shines = [&] {
    std::vector<Shine *> all;
    runtime->runTaskSync([&](PhScene &) {
      for (PhComponent *each : layer->nodeComponents())
        if (auto *shine = dynamic_cast<Shine *>(each))
          all.push_back(shine);
    });
    return all;
  };
  const auto at = [&](double time) {
    model.setPlayhead(time);
    settle();
  };
  const QStringList target{QString::fromStdString(layer->id())};
  const size_t steps = commands->cursorPosition();
  at(1.0);
  model.putShine({target[0], QString::fromStdString(canvas->id())});
  settle();
  EXPECT_EQ(commands->cursorPosition(), steps + 1);
  ASSERT_EQ(shines().size(), 1u);
  Shine *shine = shines()[0];
  ASSERT_EQ(model.tracks().size(), 1);
  EXPECT_EQ(model.tracks()[0].toMap()["name"].toString(), "Logo › Shine");
  for (const auto &[time, seen] : {std::pair{0.0, false},
                                   {1.0, false},
                                   {1.5, true},
                                   {2.0, false},
                                   {3.0, false}}) {
    at(time);
    EXPECT_EQ(shine->shines(), seen) << time;
  }

  // While it is under way it begins anew.
  runtime->runTaskSync([&](PhScene &) { shine->setWidth(0.1f); });
  at(1.5);
  model.putShine(target);
  settle();
  ASSERT_EQ(shines().size(), 1u);
  EXPECT_FLOAT_EQ(shine->width(), 0.1f);
  at(2.0);
  EXPECT_NEAR(shine->progress(), 0.5f, 1e-3f);

  commands->undo();
  commands->undo();
  settle();
  EXPECT_TRUE(shines().empty());
  EXPECT_EQ(model.tracks().size(), 0);
}

// In a clip it is named by its layer: there is one for each.
TEST_F(PhTimelineModelTest, ATextIsMovedByAnAnimationsClip) {
  using Animator = PhTextAnimatorLayerComponent;
  auto composite = std::make_shared<PhSceneComposite>();
  auto *root = composite->createLayer("Root");
  auto *layer = root->createChild("Title");
  auto text = std::make_shared<PhTextLayerComponent>();
  layer->addComponent(text);
  text->setText("Title");
  auto clip = std::make_shared<PhAnimationClipResource>();
  auto animation = std::make_shared<PhAnimationLayerComponent>();
  animation->setAutoPlay(false);
  root->addComponent(animation);
  animation->setClip(PhRef<PhAnimationResource>(clip));
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{layer->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  ASSERT_TRUE(model.showsClip());

  const QStringList target{QString::fromStdString(layer->id())};
  model.putTextMotion("fadeIn", "letters", target);
  settle();
  auto *animator = layer->getComponent<Animator>();
  ASSERT_NE(animator, nullptr);
  ASSERT_EQ(clip->clip()->tracks().size(), 1u);
  EXPECT_EQ(clip->clip()->tracks()[0].path(),
            "Title#TextAnimatorLayerComponent:progress");
  EXPECT_FLOAT_EQ(animator->progress(), 0.0f) << "as it is shown";
  model.setPreviewing(false);
  settle();
  EXPECT_FLOAT_EQ(animator->progress(), 1.0f) << "the text as it was";
  // Saved from the clip, it is put into it again.
  {
    const OwnUser user("PhTimelineModelTest_OwnClip");
    QVariantList all;
    // The first is that of the layer the Animation is on.
    for (const QVariant &key : keysOf(model, 1, "progress"))
      all.push_back(keyRef(1, "progress", key.toMap()["local"].toDouble()));
    ASSERT_TRUE(model.saveMotion(all, "Mine", true));
    commands->undo();
    settle();
    ASSERT_EQ(layer->getComponent<Animator>(), nullptr);
    model.putOwnMotion(QString::fromStdString(PhOwnMotions::all()[0].id),
                       target);
    settle();
    animator = layer->getComponent<Animator>();
    ASSERT_NE(animator, nullptr);
    ASSERT_EQ(clip->clip()->tracks().size(), 1u);
    EXPECT_FLOAT_EQ(animator->progress(), 0.0f);
    model.setPreviewing(false);
    settle();
    EXPECT_FLOAT_EQ(animator->progress(), 1.0f);
  }

  model.setPlayhead(3.0);
  settle();
  const size_t steps = commands->cursorPosition();
  model.putTextMotion("fadeOut", "letters", target);
  settle();
  EXPECT_EQ(clip->clip()->tracks().size(), 1u);
  EXPECT_EQ(layer->nodeComponents().size(), 2u) << "it cannot name another";
  EXPECT_EQ(commands->cursorPosition(), steps);
  commands->undo();
  settle();
  EXPECT_EQ(layer->getComponent<Animator>(), nullptr);
  EXPECT_TRUE(clip->clip()->tracks().empty());
}

TEST_F(PhTimelineModelTest, ANumberInATextCountsUp) {
  using Counter = PhTextCounterLayerComponent;
  auto composite = std::make_shared<PhSceneComposite>();
  std::vector<PhLayer *> layers;
  for (const char *words : {"In 2026: 1,250,000", "No number"}) {
    layers.push_back(composite->createLayer("Title"));
    auto text = std::make_shared<PhTextLayerComponent>();
    text->setText(words);
    layers.back()->addComponent(text);
  }
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  auto *host = composite->createLayer("Timeline");
  host->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{layers[0]->id(), layers[1]->id(), host->id()},
                 PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  ASSERT_TRUE(model.hasTarget());
  QVariantList placed;
  QObject::connect(&model, &PhTimelineModel::keysPlaced, &model,
                   [&](const QVariantList &keys) { placed = keys; });
  const auto at = [&](double time) {
    model.setPlayhead(time);
    settle();
  };
  const QStringList targets = model.motionTargets(-1);
  ASSERT_EQ(targets.size(), 2);

  at(1.0);
  const size_t steps = commands->cursorPosition();
  model.setAutoKey(true);
  model.putCountUp(2, targets);
  settle();
  model.setAutoKey(false);
  auto *counter = layers[0]->getComponent<Counter>();
  ASSERT_NE(counter, nullptr);
  EXPECT_EQ(layers[1]->getComponent<Counter>(), nullptr);
  EXPECT_EQ(commands->cursorPosition(), steps + 1);
  EXPECT_EQ(counter->number(), 2);
  EXPECT_FLOAT_EQ(counter->progress(), 0.0f);
  ASSERT_EQ(model.tracks().size(), 1);
  EXPECT_EQ(model.tracks()[0].toMap()["name"].toString(), "Title › Count Up");
  EXPECT_EQ(placed.size(), 2);
  const auto keys = keysOf(model, 0, "progress");
  ASSERT_EQ(keys.size(), 2);
  EXPECT_NEAR(keys[0].toMap()["time"].toDouble(), 1.0, 1e-9);
  EXPECT_NEAR(keys[1].toMap()["time"].toDouble(), 3.0, 1e-9);
  at(2.0);
  EXPECT_GT(counter->progress(), 0.5f) << "fast at first";
  at(4.0);
  EXPECT_FLOAT_EQ(counter->progress(), 1.0f);
  // As one of one's own it does so elsewhere, where there are two as well.
  {
    const OwnUser user("PhTimelineModelTest_OwnCount");
    QVariantList all;
    for (const QVariant &key : keys)
      all.push_back(keyRef(0, "progress", key.toMap()["local"].toDouble()));
    ASSERT_TRUE(model.saveMotion(all, "Mine", true));
    const QString id = QString::fromStdString(PhOwnMotions::all()[0].id);
    model.putOwnMotion(id, {targets[1]});
    settle();
    EXPECT_EQ(layers[1]->getComponent<Counter>(), nullptr);
    EXPECT_EQ(commands->cursorPosition(), steps + 1);
    at(6.0);
    model.putOwnMotion(id, {targets[0]});
    settle();
    EXPECT_EQ(layers[0]->getComponent<Counter>(), counter);
    EXPECT_EQ(counter->number(), 2);
    EXPECT_FLOAT_EQ(counter->progress(), 0.0f);
    EXPECT_EQ(keysOf(model, 0, "progress").size(), 4);
    EXPECT_EQ(model.tracks()[0].toMap()["name"].toString(), "Title › Count Up");
    commands->undo();
    settle();
    EXPECT_FLOAT_EQ(counter->progress(), 1.0f);
    EXPECT_EQ(commands->cursorPosition(), steps + 1);
  }

  // Again on the same one, which a text has one of.
  at(5.0);
  model.putCountUp(0, targets);
  settle();
  EXPECT_EQ(layers[0]->nodeComponents().size(), 2u);
  EXPECT_EQ(counter->number(), 0);
  EXPECT_FLOAT_EQ(counter->progress(), 0.0f);
  EXPECT_EQ(model.tracks().size(), 1);
  EXPECT_EQ(keysOf(model, 0, "progress").size(), 4);
  commands->undo();
  settle();
  EXPECT_EQ(counter->number(), 2);
  EXPECT_FLOAT_EQ(counter->progress(), 1.0f);
  commands->undo();
  settle();
  EXPECT_EQ(layers[0]->getComponent<Counter>(), nullptr);
  EXPECT_EQ(model.tracks().size(), 0);

  // There is no third one.
  model.putCountUp(3, targets);
  settle();
  EXPECT_EQ(commands->cursorPosition(), steps);
  EXPECT_EQ(layers[0]->nodeComponents().size(), 1u);
}

// The line of a shape is drawn, and then what is in it comes.
TEST_F(PhTimelineModelTest, AShapeIsDrawnOnAndOff) {
  using Shape = PhShapeLayerComponent;
  auto composite = std::make_shared<PhSceneComposite>();
  auto *canvas = composite->createLayer("Canvas");
  canvas->setSize({1920.0f, 1080.0f});
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f);
  const auto shapeOn = [&](PhLayer *layer) {
    layer->setSize({200.0f, 100.0f});
    auto shape = std::make_shared<Shape>();
    layer->addComponent(shape);
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    shape->setFillColor(red);
    return shape.get();
  };
  auto *lined = canvas->createChild("Lined");
  Shape *line = shapeOn(lined);
  line->setFill(Shape::Fill::None);
  line->setLineWidth(4.0f);
  line->setLineEnd(0.5f);
  auto more = std::make_shared<PhShapeLineLayerComponent>();
  lined->addComponent(more);
  // Two shapes and what is none under one layer, at twice the size.
  auto *logo = canvas->createChild("Logo");
  logo->setScale({2.0f, 2.0f});
  Shape *first = shapeOn(logo->createChild("First"));
  first->setFillOpacity(0.8f);
  logo->createChild("Empty");
  // What a text goes along, and is not drawn itself.
  logo->createChild("Way")->addComponent(std::make_shared<Shape>());
  Shape *second = shapeOn(logo->createChild("Second"));
  auto *hidden = logo->createChild("Hidden");
  shapeOn(hidden);
  hidden->setActive(false);
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  auto *host = composite->createLayer("Timeline");
  host->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{lined->id(), logo->id(), host->id()},
                 PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  ASSERT_TRUE(model.hasTarget());
  QVariantList placed;
  QObject::connect(&model, &PhTimelineModel::keysPlaced, &model,
                   [&](const QVariantList &keys) { placed = keys; });
  const auto at = [&](double time) {
    model.setPlayhead(time);
    settle();
  };
  const QStringList targets = model.motionTargets(-1);
  ASSERT_EQ(targets.size(), 2);

  // A line goes to where it ended, and each of several does.
  at(1.0);
  const size_t steps = commands->cursorPosition();
  model.setAutoKey(true);
  model.putShapeMotion("drawOn", {targets[0]});
  settle();
  EXPECT_EQ(commands->cursorPosition(), steps + 1);
  ASSERT_EQ(model.tracks().size(), 2);
  EXPECT_EQ(placed.size(), 4);
  EXPECT_FLOAT_EQ(line->lineEnd(), 0.0f);
  EXPECT_FLOAT_EQ(more->lineEnd(), 0.0f);
  at(3.0);
  EXPECT_FLOAT_EQ(line->lineEnd(), 0.5f);
  EXPECT_FLOAT_EQ(more->lineEnd(), 1.0f);
  EXPECT_FLOAT_EQ(line->lineWidth(), 4.0f);
  // Off the way it came on, and on again after that.
  model.putShapeMotion("drawOff", {targets[0]});
  settle();
  at(4.0);
  EXPECT_FLOAT_EQ(line->lineStart(), 0.5f);
  EXPECT_FLOAT_EQ(line->lineEnd(), 0.5f);
  at(5.0);
  model.putShapeMotion("drawOn", {targets[0]});
  settle();
  EXPECT_FLOAT_EQ(line->lineStart(), 0.0f);
  EXPECT_FLOAT_EQ(line->lineEnd(), 0.0f);
  at(4.9);
  EXPECT_FLOAT_EQ(line->lineStart(), 0.5f) << "not on its way";
  at(7.0);
  EXPECT_FLOAT_EQ(line->lineEnd(), 0.5f);
  for (int i = 0; i < 3; ++i)
    commands->undo();
  settle();
  EXPECT_EQ(model.tracks().size(), 0);
  EXPECT_FLOAT_EQ(line->lineStart(), 0.0f);
  EXPECT_FLOAT_EQ(line->lineEnd(), 0.5f);

  // Those without one get it for as long as it takes.
  at(1.0);
  model.putShapeMotion("drawOn", {targets[1], targets[1]});
  settle();
  model.setAutoKey(false);
  EXPECT_EQ(commands->cursorPosition(), steps + 1);
  ASSERT_EQ(model.tracks().size(), 2);
  EXPECT_TRUE(keysOf(model, 0, "lineColor").empty());
  EXPECT_EQ(placed.size(), 16);
  EXPECT_NEAR(keysOf(model, 0, "lineEnd")[0].toMap()["time"].toDouble(), 1.0,
              1e-9);
  EXPECT_NEAR(keysOf(model, 1, "lineEnd")[0].toMap()["time"].toDouble(), 1.08,
              1e-9);
  for (Shape *shape : {first, second}) {
    EXPECT_EQ(shape->lineColor(), red);
    EXPECT_FLOAT_EQ(shape->lineWidth(), 1.5f) << "3 pixels of the canvas";
    EXPECT_FLOAT_EQ(shape->lineEnd(), 0.0f);
    EXPECT_FLOAT_EQ(shape->fillOpacity(), 0.0f);
  }
  at(1.6);
  EXPECT_GT(first->lineEnd(), 0.5f);
  EXPECT_FLOAT_EQ(first->fillOpacity(), 0.0f);
  EXPECT_FLOAT_EQ(first->lineWidth(), 1.5f);
  const auto isThere = [&] {
    EXPECT_FLOAT_EQ(first->lineWidth(), 0.0f);
    EXPECT_FLOAT_EQ(first->fillOpacity(), 0.8f);
    EXPECT_FLOAT_EQ(second->fillOpacity(), 1.0f);
  };
  at(3.0);
  isThere();

  // Saved from the one it draws the other as well as those with a line.
  {
    const OwnUser user("PhTimelineModelTest_OwnDrawing");
    QVariantList all;
    for (const char *path : {"lineEnd", "lineWidth", "fillOpacity"})
      for (const QVariant &key : keysOf(model, 0, path))
        all.push_back(keyRef(0, path, key.toMap()["local"].toDouble()));
    ASSERT_EQ(all.size(), 8);
    ASSERT_TRUE(model.saveMotion(all, "Mine", false));
    const QString id = QString::fromStdString(PhOwnMotions::all()[0].id);
    const size_t before = commands->cursorPosition();
    at(6.0);
    model.putOwnMotion(id, targets);
    settle();
    EXPECT_EQ(commands->cursorPosition(), before + 1);
    EXPECT_FLOAT_EQ(line->lineEnd(), 0.0f);
    EXPECT_FLOAT_EQ(line->lineWidth(), 4.0f);
    EXPECT_FLOAT_EQ(more->lineEnd(), 0.0f);
    EXPECT_FLOAT_EQ(first->lineWidth(), 1.5f);
    EXPECT_FLOAT_EQ(first->fillOpacity(), 0.0f);
    at(6.1);
    EXPECT_FLOAT_EQ(second->fillOpacity(), 0.0f);
    at(9.0);
    isThere();
    EXPECT_FLOAT_EQ(line->lineEnd(), 0.5f);
    commands->undo();
    settle();
    EXPECT_EQ(model.tracks().size(), 2);
    at(3.0);
    isThere();
    // Of both layers it is one, which goes on both again.
    for (const char *path : {"lineEnd", "lineWidth", "fillOpacity"})
      for (const QVariant &key : keysOf(model, 1, path))
        all.push_back(keyRef(1, path, key.toMap()["local"].toDouble()));
    ASSERT_TRUE(model.saveMotion(all, "Both"));
    const auto several = PhOwnMotions::read(PhOwnMotions::all()[0].id).value();
    EXPECT_EQ(PhOwnMotions::all()[0].name, "Both");
    ASSERT_EQ(several.layers.size(), 2u);
    EXPECT_NEAR(several.layers[1].after, 0.08, 1e-6);
    at(6.0);
    model.putOwnMotion(QString::fromStdString(PhOwnMotions::all()[0].id),
                       {targets[1]});
    settle();
    EXPECT_EQ(commands->cursorPosition(), before + 1);
    EXPECT_EQ(keysOf(model, 0, "lineEnd").size(), 4);
    EXPECT_EQ(keysOf(model, 1, "lineEnd").size(), 4);
    EXPECT_NEAR(keysOf(model, 1, "lineEnd")[2].toMap()["time"].toDouble(), 6.08,
                1e-6);
    commands->undo();
    settle();
    // The other way round.
    const QString both = QString::fromStdString(PhOwnMotions::all()[0].id);
    const QVariantList layers = model.ownMotionLayers(both, {targets[1]});
    ASSERT_EQ(layers.size(), 2);
    const QVariantMap one = layers[0].toMap(), two = layers[1].toMap();
    EXPECT_EQ(one["name"], "First");
    EXPECT_EQ(one["what"].toString().toStdString(),
              "Line End, Line Width, Fill Opacity");
    const QVariantList choices = one["choices"].toList();
    ASSERT_EQ(choices.size(), 3) << "what is around them has them drawn too";
    EXPECT_EQ(choices[1].toMap()["id"], one["on"]);
    EXPECT_EQ(choices[1].toMap()["name"], "First in Logo");
    model.putOwnMotionLayers(both,
                             {two["on"].toString(), one["on"].toString()});
    settle();
    EXPECT_NEAR(keysOf(model, 0, "lineEnd")[2].toMap()["time"].toDouble(), 6.08,
                1e-6);
    EXPECT_NEAR(keysOf(model, 1, "lineEnd")[2].toMap()["time"].toDouble(), 6.0,
                1e-6);
    EXPECT_TRUE(model.ownMotionLayers(id, targets).isEmpty());
    commands->undo();
    settle();
    at(3.0);
    isThere();
    // What else a shape is keyed for is no such motion.
    EXPECT_FALSE(model.saveMotion({keyRef(9, "lineEnd", 0.0)}, "None", true));
  }

  // Put there again it takes its own place, in the colour it has by now.
  first->setLineColor(PhColor::White);
  at(1.0);
  model.putShapeMotion("drawOnMiddle", {targets[1]});
  settle();
  EXPECT_EQ(first->lineColor(), PhColor::White);
  EXPECT_EQ(keysOf(model, 0, "lineWidth").size(), 3);
  EXPECT_EQ(keysOf(model, 0, "fillOpacity").size(), 3);
  EXPECT_FLOAT_EQ(first->lineStart(), 0.5f);
  EXPECT_FLOAT_EQ(first->lineEnd(), 0.5f);
  at(3.0);
  isThere();
  EXPECT_FLOAT_EQ(first->lineStart(), 0.0f);
  EXPECT_FLOAT_EQ(first->lineEnd(), 1.0f);

  for (const char *motion : {"drawBack", "drawOffMiddle", "drawOff"}) {
    SCOPED_TRACE(motion);
    model.putShapeMotion(motion, {targets[1]});
    settle();
    isThere();
    at(3.3);
    EXPECT_NEAR(first->lineWidth(), 1.5f, 0.01f);
    at(5.0);
    EXPECT_FLOAT_EQ(first->fillOpacity(), 0.0f);
    EXPECT_FLOAT_EQ(first->lineWidth(), 0.0f);
    EXPECT_NEAR(first->lineEnd(), first->lineStart(), 1e-6f);
    // And on once more.
    at(6.0);
    model.putShapeMotion("drawOn", {targets[1]});
    settle();
    EXPECT_FLOAT_EQ(first->lineStart(), 0.0f);
    EXPECT_FLOAT_EQ(first->lineWidth(), 1.5f);
    at(9.0);
    isThere();
    commands->undo();
    settle();
    at(3.0);
  }

  // There is nothing to draw on a layer that shows nothing.
  const size_t now = commands->cursorPosition();
  model.putShapeMotion("drawOn", {QString::fromStdString(host->id())});
  model.putShapeMotion("none", targets);
  settle();
  EXPECT_EQ(commands->cursorPosition(), now);
}

namespace {

// Where the outline of a shape is drawn, and the middle of it.
PhRectf drawnAt(const PhLayer &layer) {
  const PhMatrix4f world = layer.worldMatrix();
  const PhRectf rect = layer.localBounds();
  const auto points =
      layer.getComponent<PhShapeLayerComponent>()->asPath().contour();
  PhVector2f least(1e9f, 1e9f), most(-1e9f, -1e9f);
  for (const PhVector2f &point : points) {
    const float x = rect.min().x() + point.x() * rect.width();
    const float y = rect.min().y() + point.y() * rect.height();
    const PhVector2f at(world(0, 0) * x + world(0, 1) * y + world(0, 3),
                        world(1, 0) * x + world(1, 1) * y + world(1, 3));
    least = {std::min(least.x(), at.x()), std::min(least.y(), at.y())};
    most = {std::max(most.x(), at.x()), std::max(most.y(), at.y())};
  }
  return PhRectf(least, most - least);
}

void expectNear(const PhRectf &is, const PhRectf &should) {
  EXPECT_NEAR(is.min().x(), should.min().x(), 0.3f);
  EXPECT_NEAR(is.min().y(), should.min().y(), 0.3f);
  EXPECT_NEAR(is.max().x(), should.max().x(), 0.3f);
  EXPECT_NEAR(is.max().y(), should.max().y(), 0.3f);
}

std::vector<PhVector2f> outlineOf(PhShapeLayerComponent &shape) {
  const auto lines =
      shape.asPath().path().lines(PhVectorTransforms::kIdentity, 1e-4f);
  return lines.empty() ? std::vector<PhVector2f>() : lines.front().points;
}
// How far a point of the one is from the other at most, both being closed.
float furthestApart(const std::vector<PhVector2f> &one,
                    const std::vector<PhVector2f> &other) {
  float most = one.empty() || other.empty() ? 1e6f : 0.0f;
  for (const PhVector2f &point : one) {
    float least = 1e6f;
    for (size_t i = 0; i < other.size(); ++i) {
      const PhVector2f &a = other[i];
      const PhVector2f way = other[(i + 1) % other.size()] - a;
      const float length = way.squaredNorm();
      const float part =
          length > 0.0f ? std::clamp((point - a).dot(way) / length, 0.0f, 1.0f)
                        : 0.0f;
      least = std::min(least, (point - a - way * part).norm());
    }
    most = std::max(most, least);
  }
  return most;
}

} // namespace

// In the end it is where the other was, as that was, which is hidden.
TEST_F(PhTimelineModelTest, AShapeTurnsIntoAnother) {
  using Shape = PhShapeLayerComponent;
  auto composite = std::make_shared<PhSceneComposite>();
  auto *canvas = composite->createLayer("Canvas");
  canvas->setSize({1920.0f, 1080.0f});
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  const auto shapeOn = [&](PhLayer *layer, Shape::Kind kind) {
    auto shape = std::make_shared<Shape>();
    shape->setKind(kind);
    layer->addComponent(shape);
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    return shape.get();
  };
  auto *group = canvas->createChild("Group");
  group->setScale({2.0f, 2.0f});
  auto *first = group->createChild("First");
  first->setSize({100.0f, 100.0f});
  first->setPosition({-200.0f, 0.0f});
  Shape *shape = shapeOn(first, Shape::Kind::Ellipse);
  shape->setFillColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  // Turned, in a mirror, and about another place.
  auto *mirror = canvas->createChild("Mirror");
  mirror->setScale({-1.0f, 1.0f});
  auto *second = mirror->createChild("Second");
  second->setSize({300.0f, 120.0f});
  second->setPosition({-250.0f, 90.0f});
  second->setPivot({0.0f, 0.2f});
  second->setRotation(30.0f);
  second->setOpacity(0.5f);
  Shape *star = shapeOn(second, Shape::Kind::Star);
  star->setFillColor(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  star->setLineWidth(8.0f);
  star->setLineColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  auto *third = canvas->createChild("Third");
  third->setSize({80.0f, 80.0f});
  Shape *graded = shapeOn(third, Shape::Kind::Rectangle);
  graded->setFill(Shape::Fill::Linear);
  auto *way = canvas->createChild("Way");
  shapeOn(way, Shape::Kind::Path)->setClosed(false);
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  canvas->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{canvas->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  const auto at = [&](double time) {
    model.setPlayhead(time);
    settle();
  };
  const PhRectf before = drawnAt(*first), there = drawnAt(*second);
  const QStringList target{QString::fromStdString(first->id())};
  runtime->runTaskSync([&](PhScene &scene) {
    const auto others = PhMorphMotions::othersFor(scene, {first->id()});
    ASSERT_EQ(others.size(), 2u) << "not itself, and no line";
    EXPECT_EQ(others[0].name, "Second");
    EXPECT_EQ(others[1].id, third->id());
    EXPECT_FALSE(PhMorphMotions::takesPlain(scene, {way->id()}));
  });

  const size_t steps = commands->cursorPosition();
  at(1.0);
  model.putMorph(QString::fromStdString(second->id()), target);
  settle();
  EXPECT_EQ(commands->cursorPosition(), steps + 1);
  EXPECT_EQ(model.tracks().size(), 2) << "the layer and its Shape";
  EXPECT_FALSE(second->isActive());
  EXPECT_EQ(shape->kind(), Shape::Kind::Path);
  expectNear(drawnAt(*first), before);
  at(0.0);
  expectNear(drawnAt(*first), before);
  at(3.0);
  expectNear(drawnAt(*first), there);
  EXPECT_EQ(shape->fillColor(), star->fillColor());
  EXPECT_EQ(shape->lineColor(), star->lineColor());
  EXPECT_FLOAT_EQ(shape->lineWidth(), 4.0f) << "of pixels twice as large";
  EXPECT_FLOAT_EQ(first->opacity(), 0.5f);

  // On from there to one with a gradient, whose colour it has had till then.
  model.putMorph(QString::fromStdString(third->id()), target);
  settle();
  at(2.9);
  expectNear(drawnAt(*first), there);
  EXPECT_EQ(shape->fillColor(), star->fillColor());
  at(5.0);
  expectNear(drawnAt(*first), drawnAt(*third));
  EXPECT_FLOAT_EQ(shape->lineWidth(), 0.0f);
  commands->undo();
  commands->undo();
  settle();
  EXPECT_EQ(model.tracks().size(), 0);
  EXPECT_EQ(shape->kind(), Shape::Kind::Ellipse);
  EXPECT_TRUE(second->isActive());
  EXPECT_TRUE(third->isActive());
  expectNear(drawnAt(*first), before);

  // From one colour into a gradient at once.
  at(1.0);
  model.putMorph(QString::fromStdString(third->id()), target);
  settle();
  EXPECT_EQ(shape->fill(), Shape::Fill::Linear);
  EXPECT_EQ(shape->fillGradient().color(0.3f), PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  at(3.0);
  EXPECT_EQ(shape->fillGradient().color(0.0f),
            graded->fillGradient().color(0.0f));
  commands->undo();
  settle();

  // A plain one is as large, where it is.
  at(1.0);
  model.putMorph("rectangle", target);
  settle();
  ASSERT_EQ(model.tracks().size(), 1);
  at(3.0);
  expectNear(drawnAt(*first), before);
  EXPECT_EQ(shape->asPath().contour().size() > 4u, true);
  at(1.4);
  expectNear(drawnAt(*first), before);

  // Into another while it is on its way, which it goes as it did until then.
  commands->undo();
  settle();
  for (const char *begun : {"rectangle", "star", "triangle"}) {
    at(1.0);
    model.putMorph(begun, target);
    settle();
    std::map<double, std::vector<PhVector2f>> outlines;
    for (const double time : {1.1, 1.2, 1.3, 1.4, 1.5}) {
      at(time);
      outlines[time] = outlineOf(*shape);
    }
    ASSERT_GT(furthestApart(outlines[1.1], outlines[1.5]), 0.03f);
    for (const char *into : {"star", "triangle", "ellipse"}) {
      at(1.5);
      model.putMorph(into, target);
      settle();
      for (const auto &[time, outline] : outlines) {
        SCOPED_TRACE(std::format("{} {} at {}", begun, into, time));
        at(time);
        EXPECT_LE(furthestApart(outlineOf(*shape), outline), 2e-3f);
        EXPECT_LE(furthestApart(outline, outlineOf(*shape)), 2e-3f);
      }
      commands->undo();
      settle();
    }
    commands->undo();
    settle();
  }
  // Nor does anything come of what there is none of.
  const size_t now = commands->cursorPosition();
  model.putMorph("none", target);
  model.putMorph("star", {QString::fromStdString(way->id())});
  model.putMorph(target[0], target);
  settle();
  EXPECT_EQ(commands->cursorPosition(), now);
}

namespace {

// What the shapes under a layer look like from so many places on it, without
// their lines, over what is there.
void paint(PhLayer &group, std::vector<PhColor> &under) {
  constexpr int kAcross = 96, kUp = 54;
  std::vector<PhColor> picture = under;
  const auto draw = [&](PhShapeLayerComponent &shape,
                        const std::vector<PhVectorPath::Line> &lines,
                        const PhVectorTransform &places, const PhVector2f &size,
                        float opacity) {
    const auto back = PhVectorTransforms::inverted(places);
    if (!back)
      return;
    opacity *= shape.fillOpacity() * shape.fillColor().a;
    opacity *= shape.layer()->opacity();
    for (int y = 0; y < kUp; ++y)
      for (int x = 0; x < kAcross; ++x) {
        const PhVector2f place(
            PhVectorTransforms::moved(
                *back, {(x + 0.47f) * 20.0f - 960.0f, (y + 0.53f) * 20 - 540})
                .cwiseProduct(size));
        int turns = 0;
        for (const auto &line : lines)
          for (size_t i = 0; i < line.points.size(); ++i) {
            const PhVector2f &a = line.points[i];
            const PhVector2f &b = line.points[(i + 1) % line.points.size()];
            if ((a.y() <= place.y()) == (b.y() <= place.y()))
              continue;
            const float at =
                a.x() + (b.x() - a.x()) * (place.y() - a.y()) / (b.y() - a.y());
            if (at > place.x())
              turns += b.y() > a.y() ? 1 : -1;
          }
        if (turns == 0)
          continue;
        PhColor &seen = picture[static_cast<size_t>(y * kAcross + x)];
        const PhColor &fill = shape.fillColor();
        seen = {std::lerp(seen.r, fill.r, opacity),
                std::lerp(seen.g, fill.g, opacity),
                std::lerp(seen.b, fill.b, opacity), 1.0f};
      }
  };
  const auto put = [](std::vector<PhColor> &on,
                      const std::vector<PhColor> &what, float opacity) {
    for (size_t i = 0; i < on.size(); ++i)
      on[i] = {std::lerp(on[i].r, what[i].r, opacity),
               std::lerp(on[i].g, what[i].g, opacity),
               std::lerp(on[i].b, what[i].b, opacity), 1.0f};
  };
  // Those in one that is a picture of its own go on together.
  std::vector<PhColor> before = picture;
  const PhLayer *one = nullptr;
  float over = 1.0f;
  const auto end = [&] {
    put(before, picture, over);
    picture = before;
  };
  for (PhLayer *layer : PhMorphPieces::layersOf(group)) {
    const PhLayer *in = nullptr;
    float opacity = 1.0f;
    for (const PhLayer *above = layer->parent();
         layer != &group && above != &group; above = above->parent())
      if (above->isDrawnAsOne()) {
        in = in ? in : above;
        opacity *= above->opacity();
      }
    if (in != one)
      end();
    one = in;
    over = opacity;
    if (!PhMorphPieces::isPicture(*layer)) {
      auto &shape = *layer->getComponent<PhShapeLayerComponent>();
      shape.bringUpToDate();
      draw(shape, shape.insides().lines(PhVectorTransforms::kIdentity, 0.02f),
           PhMorphPieces::placesOf(*layer), layer->size(), 1.0f);
      continue;
    }
    // Its holes go round the other way.
    const auto turned = [](std::vector<PhVector2f> points, bool isHole) {
      double area = 0.0;
      for (size_t i = 0; i < points.size(); ++i)
        area += points[i].cross2D(points[(i + 1) % points.size()]);
      if ((area > 0.0) == isHole)
        std::ranges::reverse(points);
      return PhVectorPath::Line{std::move(points), true};
    };
    const auto drawn = PhMorphPieces::asDrawnIn(*layer);
    for (const PhMorphPieces::Piece &piece : drawn.pieces) {
      std::vector lines{turned(piece.outline.contour(), false)};
      for (const PhVectorShape2d &hole : piece.holes)
        lines.push_back(turned(hole.contour(), true));
      draw(*piece.shape, lines, PhMorphPieces::placesOf(piece), {1.0f, 1.0f},
           layer->isDrawnAsOne() ? 1.0f : layer->opacity());
    }
  }
  end();
  put(under, picture, group.isDrawnAsOne() ? group.opacity() : 1.0f);
}
std::vector<PhColor> pictureOf(PhLayer &canvas) {
  std::vector<PhColor> picture(96 * 54, PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  for (PhLayer *group : canvas.children())
    if (group->isActive())
      paint(*group, picture);
  return picture;
}

// How many of them are another colour.
int apart(const std::vector<PhColor> &a, const std::vector<PhColor> &b) {
  int count = 0;
  for (size_t i = 0; i < a.size(); ++i)
    count += std::abs(a[i].r - b[i].r) + std::abs(a[i].g - b[i].g) +
                 std::abs(a[i].b - b[i].b) >
             0.05f;
  return count;
}

using Shape = PhShapeLayerComponent;

Shape *shapeIn(PhLayer &parent, const char *name, Shape::Kind kind,
               const PhColor &color, const PhVector2f &position,
               const PhVector2f &size) {
  PhLayer *layer = parent.createChild(name);
  layer->setPosition(position);
  layer->setSize(size);
  auto shape = std::make_shared<Shape>();
  shape->setKind(kind);
  shape->setFillColor(color);
  layer->addComponent(shape);
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  return shape.get();
}
void merge(PhLayer &layer, PhShapeMergeLayerComponent::Operation operation) {
  auto merge = std::make_shared<PhShapeMergeLayerComponent>();
  merge->setOperation(operation);
  layer.addComponent(merge);
}
size_t layersUnder(const PhLayer &layer) {
  size_t count = layer.childCount();
  for (const PhLayer *child : layer.children())
    count += layersUnder(*child);
  return count;
}

} // namespace

// All that is in the one is all that was in the other in the end, whatever the
// numbers of shapes and of holes, and is itself until then.
TEST_F(PhTimelineModelTest, ManyShapesTurnIntoMany) {
  using Merge = PhShapeMergeLayerComponent;
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), green(0.0f, 1.0f, 0.0f, 1.0f),
      blue(0.0f, 0.0f, 1.0f, 1.0f), white(1.0f, 1.0f, 1.0f, 1.0f);
  auto composite = std::make_shared<PhSceneComposite>();
  auto *canvas = composite->createLayer("Canvas");
  canvas->setSize({1920.0f, 1080.0f});
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  const auto groupAt = [&](const char *name, float x, float y) {
    auto *group = canvas->createChild(name);
    group->setPosition({x, y});
    return group;
  };
  // A ring and a square.
  auto *few = groupAt("Few", -500, 100);
  few->setScale({2.0f, 2.0f});
  auto *ring =
      shapeIn(*few, "Ring", Shape::Kind::Ellipse, red, {-80, 0}, {120, 120})
          ->layer();
  merge(*ring, Merge::Operation::Subtract);
  shapeIn(*ring, "Hole", Shape::Kind::Ellipse, white, {10, 0}, {60, 60});
  shapeIn(*few, "Square", Shape::Kind::Rectangle, red, {80, 0}, {100, 100});
  // A plate with two holes, two things on it one over the other, a dot.
  auto *many = groupAt("Many", 450, -50);
  many->setRotation(15.0f);
  many->setOpacity(0.5f);
  many->addComponent(std::make_shared<PhGroupLayerComponent>());
  auto *plate =
      shapeIn(*many, "Plate", Shape::Kind::Rectangle, blue, {0, 0}, {600, 400})
          ->layer();
  merge(*plate, Merge::Operation::Subtract);
  shapeIn(*plate, "Hole", Shape::Kind::Star, white, {-200, 100}, {120, 120});
  shapeIn(*plate, "Hole", Shape::Kind::Ellipse, white, {200, -100}, {140, 90});
  shapeIn(*many, "Star", Shape::Kind::Star, red, {0, 0}, {300, 300});
  shapeIn(*many, "Mark", Shape::Kind::Ellipse, green, {40, 20}, {120, 120});
  shapeIn(*many, "Dot", Shape::Kind::Ellipse, white, {-240, -140}, {80, 80});
  // Two apart from one another that are one shape, and what is in both of two.
  auto *made = groupAt("Made", 0, -300);
  auto *both = shapeIn(*made, "Both", Shape::Kind::Rectangle, green, {-200, 0},
                       {200, 200})
                   ->layer();
  both->getComponent<Shape>()->setKind(Shape::Kind::Path);
  merge(*both, Merge::Operation::Union);
  shapeIn(*both, "More", Shape::Kind::Ellipse, white, {400, 60}, {200, 200});
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  canvas->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{canvas->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  const auto at = [&](double time) {
    model.setPlayhead(time);
    settle();
  };
  const std::vector<PhLayer *> groups{few, many, made};
  const auto only = [&](PhLayer *shown) {
    for (PhLayer *group : groups)
      group->setActive(group == shown);
    settle();
    return pictureOf(*canvas);
  };
  std::map<PhLayer *, std::vector<PhColor>> pictures;
  for (PhLayer *group : groups)
    pictures[group] = only(group);
  ASSERT_GT(apart(pictures[few], pictures[many]), 200);
  ASSERT_GT(apart(pictures[few], pictures[made]), 200);

  runtime->runTaskSync([&](PhScene &scene) {
    const auto others = PhMorphMotions::othersFor(scene, {few->id()});
    ASSERT_GE(others.size(), 3u);
    EXPECT_EQ(others[0].name, "Many");
    EXPECT_TRUE(others[0].isGroup);
    EXPECT_EQ(others[1].name, "Plate");
    EXPECT_FALSE(others[1].isGroup);
    for (const auto &each : others) {
      EXPECT_NE(each.name, "Hole");
      EXPECT_NE(each.name, "Square") << "is in it";
    }
    EXPECT_FALSE(PhMorphMotions::takesPlain(scene, {few->id()}));
  });

  const size_t layers = layersUnder(*canvas);
  for (PhLayer *from : groups)
    for (PhLayer *into : groups) {
      if (from == into)
        continue;
      SCOPED_TRACE(from->name() + " into " + into->name());
      only(from);
      const size_t steps = commands->cursorPosition();
      at(1.0);
      into->setActive(true);
      model.putMorph(QString::fromStdString(into->id()),
                     {QString::fromStdString(from->id())});
      settle();
      ASSERT_EQ(commands->cursorPosition(), steps + 1);
      EXPECT_FALSE(into->isActive());
      EXPECT_LE(apart(pictureOf(*canvas), pictures[from]), 3);
      // So it is saved, without what is only shown.
      PhLayer saved("Saved");
      saved.addChild(PhSceneCompositeArchive::instantiateLayer(
          PhSceneCompositeArchive::saveLayer(*from)));
      EXPECT_LE(apart(pictureOf(saved), pictures[from]), 3);
      at(0.0);
      EXPECT_LE(apart(pictureOf(*canvas), pictures[from]), 3);
      at(1.4);
      EXPECT_GT(apart(pictureOf(*canvas), pictures[from]), 60);
      EXPECT_GT(apart(pictureOf(*canvas), pictures[into]), 60);
      at(1.8);
      EXPECT_LE(apart(pictureOf(*canvas), pictures[into]), 3);
      at(3.0);
      EXPECT_LE(apart(pictureOf(*canvas), pictures[into]), 3);

      // On from there.
      PhLayer *next = nullptr;
      for (PhLayer *group : groups)
        if (group != from && group != into)
          next = group;
      model.putMorph(QString::fromStdString(next->id()),
                     {QString::fromStdString(from->id())});
      settle();
      EXPECT_LE(apart(pictureOf(*canvas), pictures[into]), 3);
      at(4.0);
      EXPECT_LE(apart(pictureOf(*canvas), pictures[next]), 3);
      at(2.0);
      EXPECT_LE(apart(pictureOf(*canvas), pictures[into]), 3);
      commands->undo();
      commands->undo();
      settle();
      EXPECT_EQ(layersUnder(*canvas), layers);
      EXPECT_TRUE(model.tracks().empty());
      from->setActive(true);
      into->setActive(false);
      settle();
      EXPECT_LE(apart(pictureOf(*canvas), pictures[from]), 0);
      commands->redo();
      settle();
      at(2.0);
      into->setActive(false);
      settle();
      EXPECT_LE(apart(pictureOf(*canvas), pictures[into]), 3);
      commands->undo();
      settle();
      at(0.0);
    }

  // A ring that becomes a square is none any longer.
  only(few);
  at(1.0);
  model.putMorph("rectangle", {QString::fromStdString(ring->id())});
  settle();
  at(3.0);
  std::vector<PhVector2f> hole =
      ring->getChild(0)->getComponent<Shape>()->asPath().contour();
  for (const PhVector2f &point : hole)
    EXPECT_NEAR((point - hole.front()).norm(), 0.0f, 1e-5f);
  commands->undo();
  settle();

  // One by itself, with a hole or of two that are far apart, takes along all
  // that it became. It comes flying as it did, and no further than by then.
  few->getChild(1)->setActive(false);
  for (PhLayer *one : {ring, both}) {
    SCOPED_TRACE(one->name());
    PhLayer *own = one->parent();
    one->setOpacity(0.6f);
    only(own);
    at(0.8);
    model.putMotion("flyInLeft", {QString::fromStdString(one->id())});
    settle();
    const auto tracks = model.tracks().size();
    at(1.0);
    const auto before = pictureOf(*canvas);
    const PhVector2f place = one->position();
    at(0.9);
    const auto earlier = pictureOf(*canvas);
    ASSERT_GT(apart(before, earlier), 60);
    at(1.0);

    PhLayer *last = own == few ? made : few;
    model.putMorph(QString::fromStdString(many->id()),
                   {QString::fromStdString(one->id())});
    settle();
    EXPECT_LE(apart(pictureOf(*canvas), before), 3);
    at(0.9);
    EXPECT_LE(apart(pictureOf(*canvas), earlier), 3);
    at(3.0);
    EXPECT_LE((one->position() - place).norm(), 1e-3f);
    EXPECT_LE(apart(pictureOf(*canvas), pictures[many]), 3);
    model.putMorph(QString::fromStdString(last->id()),
                   {QString::fromStdString(one->id())});
    settle();
    EXPECT_LE(apart(pictureOf(*canvas), pictures[many]), 3);
    at(5.0);
    last->setActive(true);
    const auto there = only(last);
    only(own);
    EXPECT_LE(apart(pictureOf(*canvas), there), 3);
    commands->undo();
    commands->undo();
    settle();
    EXPECT_EQ(model.tracks().size(), tracks);
    EXPECT_EQ(layersUnder(*canvas), layers);
    at(1.0);
    EXPECT_LE(apart(pictureOf(*canvas), before), 0);
  }
}

// A text and an SVG are of shapes too, each by itself and in a group, from and
// to. Until then they are what they are.
TEST_F(PhTimelineModelTest, TextsAndSvgsTurnIntoShapesAndBack) {
  std::string path;
  for (const char *each : {"C:/Windows/Fonts/arial.ttf",
                           "/System/Library/Fonts/Supplemental/Arial.ttf",
                           "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                           "/usr/share/fonts/TTF/DejaVuSans.ttf",
                           "/usr/share/fonts/dejavu/DejaVuSans.ttf"})
    if (path.empty() && std::filesystem::exists(each))
      path = each;
  if (path.empty())
    GTEST_SKIP() << "no TrueType font available on host";
  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(path);
  const auto file =
      std::filesystem::temp_directory_path() / "PhTimelineModelTest.svg";
  // As much of it as programs write, a clip as large as the page among it.
  std::ofstream(file) << "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 "
                         "100 60'><clipPath id='c'><rect width='100' "
                         "height='60'/></clipPath><g clip-path='url(#c)'>"
                         "<path fill='red' fill-rule='evenodd' d='M5 5H55V55H5Z"
                         "M20 20H40V40H20Z'/><circle cx='78' cy='30' r='18' "
                         "fill='blue'/></g></svg>";
  auto picture = std::make_shared<PhSvgResource>();
  picture->loadSource(file.string());
  picture->load();
  std::filesystem::remove(file);
  ASSERT_TRUE(picture->drawing());

  auto composite = std::make_shared<PhSceneComposite>();
  auto *canvas = composite->createLayer("Canvas");
  canvas->setSize({1920.0f, 1080.0f});
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  const auto textIn = [&](PhLayer &in, const char *text, int size,
                          const PhColor &color, float x, float y) {
    auto *layer = in.createChild(text);
    layer->setPosition({x, y});
    auto on = std::make_shared<PhTextLayerComponent>();
    layer->addComponent(on);
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    on->setText(text);
    on->setFont(PhRef<PhFontResource>(font));
    on->setFontSize(size);
    on->setColor(color);
    return layer;
  };
  const auto svgIn = [&](PhLayer &in, float x, float y, float width) {
    auto *layer = in.createChild("Logo");
    layer->setPosition({x, y});
    layer->setSize({width, width * 0.6f});
    auto on = std::make_shared<PhSvgLayerComponent>();
    layer->addComponent(on);
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    on->setPicture(PhRef<PhSvgResource>(picture));
    return layer;
  };
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), green(0.0f, 1.0f, 0.0f, 1.0f),
      white(1.0f, 1.0f, 1.0f, 1.0f);
  auto *title = textIn(*canvas, "Boil & ll", 300, white, -200, 200);
  title->setOpacity(0.5f);
  title->setRotation(10.0f);
  auto *logo = svgIn(*canvas, 400, -100, 600);
  auto *disc = shapeIn(*canvas, "Disc", Shape::Kind::Ellipse, green,
                       {-400, -250}, {500, 400})
                   ->layer();
  auto *all = canvas->createChild("All");
  all->setScale({1.5f, 1.2f});
  shapeIn(*all, "Plate", Shape::Kind::Rectangle, green, {0, 0}, {900, 500});
  textIn(*all, "Do", 300, red, -200, 0)->setOpacity(0.6f);
  svgIn(*all, 250, 0, 300);
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  canvas->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{canvas->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  const auto at = [&](double time) {
    model.setPlayhead(time);
    settle();
  };
  const std::vector<PhLayer *> things{title, logo, disc, all};
  const auto only = [&](PhLayer *shown) {
    for (PhLayer *each : things)
      each->setActive(each == shown);
    settle();
    return pictureOf(*canvas);
  };
  std::map<PhLayer *, std::vector<PhColor>> pictures;
  for (PhLayer *each : things)
    pictures[each] = only(each);
  for (size_t i = 1; i < things.size(); ++i)
    ASSERT_GT(apart(pictures[things[i]], pictures[things[i - 1]]), 200);

  runtime->runTaskSync([&](PhScene &scene) {
    const auto others = PhMorphMotions::othersFor(scene, {title->id()});
    std::vector<std::string> names;
    for (const auto &each : others) {
      names.push_back(each.name);
      EXPECT_EQ(each.isGroup, each.name == "All") << each.name;
    }
    EXPECT_EQ(names, (std::vector<std::string>{"Logo", "Disc", "All", "Plate",
                                               "Do", "Logo"}));
    EXPECT_EQ(PhMorphMotions::othersFor(scene, {disc->id()}).size(), 6u);
    EXPECT_FALSE(PhMorphMotions::takesPlain(scene, {title->id()}));
  });

  const size_t layers = layersUnder(*canvas);
  for (PhLayer *from : things)
    for (PhLayer *into : things) {
      if (from == into)
        continue;
      SCOPED_TRACE(from->name() + " into " + into->name());
      only(from);
      const size_t steps = commands->cursorPosition();
      at(1.0);
      model.putMorph(QString::fromStdString(into->id()),
                     {QString::fromStdString(from->id())});
      settle();
      ASSERT_EQ(commands->cursorPosition(), steps + 1);
      EXPECT_EQ(layersUnder(*into) > 0, into == all) << "it stays as it is";
      EXPECT_LE(apart(pictureOf(*canvas), pictures[from]), 3);
      if (from == title) {
        EXPECT_FALSE(PhMorphPieces::isPicture(*title));
        // It is saved as the text it is.
        const auto saved = PhSceneCompositeArchive::instantiateLayer(
            PhSceneCompositeArchive::saveLayer(*title));
        EXPECT_TRUE(saved->getEnabledComponent<PhRendererLayerComponent>());
        ASSERT_EQ(saved->childCount(), 1u);
        EXPECT_FALSE(saved->getChild(0)->isActive());
      }
      at(0.9);
      if (from == title) {
        EXPECT_TRUE(PhMorphPieces::isPicture(*title)) << "a text till then";
        EXPECT_EQ(PhMorphPieces::layersOf(*title).size(), 1u);
      }
      EXPECT_LE(apart(pictureOf(*canvas), pictures[from]), 3);
      at(1.4);
      EXPECT_GT(apart(pictureOf(*canvas), pictures[from]), 60);
      EXPECT_GT(apart(pictureOf(*canvas), pictures[into]), 60);
      at(3.0);
      EXPECT_LE(apart(pictureOf(*canvas), pictures[into]), 3);

      // On from there.
      PhLayer *next = nullptr;
      for (PhLayer *each : things)
        if (each != from && each != into)
          next = each;
      model.putMorph(QString::fromStdString(next->id()),
                     {QString::fromStdString(from->id())});
      settle();
      EXPECT_LE(apart(pictureOf(*canvas), pictures[into]), 3);
      at(5.0);
      EXPECT_LE(apart(pictureOf(*canvas), pictures[next]), 3);
      at(0.0);
      EXPECT_LE(apart(pictureOf(*canvas), pictures[from]), 3);
      commands->undo();
      at(3.0);
      EXPECT_LE(apart(pictureOf(*canvas), pictures[into]), 3);
      commands->undo();
      settle();
      EXPECT_EQ(layersUnder(*canvas), layers);
      EXPECT_TRUE(model.tracks().empty());
      EXPECT_EQ(apart(pictureOf(*canvas), pictures[from]), 0);
      at(0.0);
    }

  // More letters than there can be shapes: nothing comes of it, nor is anything
  // left behind.
  only(title);
  title->getComponent<PhTextLayerComponent>()->setText(std::string(400, 'o'));
  settle();
  const size_t steps = commands->cursorPosition();
  model.putMorph(QString::fromStdString(disc->id()),
                 {QString::fromStdString(title->id())});
  settle();
  EXPECT_EQ(commands->cursorPosition(), steps);
  EXPECT_EQ(layersUnder(*canvas), layers);
  EXPECT_TRUE(PhMorphPieces::isPicture(*title));
}

// No line turns into what is closed: the one goes and the other comes.
TEST_F(PhTimelineModelTest, ALineAmongShapesFades) {
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f);
  auto composite = std::make_shared<PhSceneComposite>();
  auto *canvas = composite->createLayer("Canvas");
  canvas->setSize({1920.0f, 1080.0f});
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  auto *first = canvas->createChild("First");
  shapeIn(*first, "Square", Shape::Kind::Rectangle, red, {-600, 0}, {200, 200});
  Shape *way =
      shapeIn(*first, "Way", Shape::Kind::Path, red, {-300, 0}, {200, 200});
  way->setClosed(false);
  way->setLineWidth(5.0f);
  auto *second = canvas->createChild("Second");
  shapeIn(*second, "Disc", Shape::Kind::Ellipse, red, {300, 0}, {200, 200});
  shapeIn(*second, "Star", Shape::Kind::Star, red, {600, 0}, {200, 200});
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  canvas->addComponent(timeline);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{canvas->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  const auto at = [&](double time) {
    model.setPlayhead(time);
    settle();
  };
  second->setActive(false);
  const auto before = pictureOf(*canvas);
  second->setActive(true);
  first->setActive(false);
  const auto after = pictureOf(*canvas);
  first->setActive(true);

  const size_t steps = commands->cursorPosition();
  model.putMorph(QString::fromStdString(second->id()),
                 {QString::fromStdString(first->id())});
  settle();
  ASSERT_EQ(commands->cursorPosition(), steps + 1);
  EXPECT_EQ(apart(pictureOf(*canvas), before), 0);
  EXPECT_FLOAT_EQ(way->layer()->opacity(), 1.0f);
  at(2.0);
  EXPECT_LE(apart(pictureOf(*canvas), after), 3);
  EXPECT_FLOAT_EQ(way->layer()->opacity(), 0.0f);
  EXPECT_FALSE(way->closed());
  commands->undo();
  settle();
  EXPECT_EQ(first->childCount(), 2u);

  // And the other way round the line comes.
  at(0.0);
  model.putMorph(QString::fromStdString(first->id()),
                 {QString::fromStdString(second->id())});
  settle();
  EXPECT_EQ(apart(pictureOf(*canvas), after), 0);
  at(2.0);
  EXPECT_LE(apart(pictureOf(*canvas), before), 3);
  int lines = 0;
  for (PhLayer *layer : PhMorphPieces::layersOf(*second))
    lines +=
        !layer->getComponent<Shape>()->closed() && layer->opacity() == 1.0f;
  EXPECT_EQ(lines, 1);
}

// In a clip it is only shown, over a shape that stays as it is.
TEST_F(PhTimelineModelTest, AShapeIsDrawnOnInAnAnimationsClip) {
  auto composite = std::make_shared<PhSceneComposite>();
  auto *host = composite->createLayer("Host");
  auto clip = std::make_shared<PhAnimationClipResource>();
  auto animation = std::make_shared<PhAnimationLayerComponent>();
  animation->setAutoPlay(false);
  animation->setClip(PhRef<PhAnimationClipResource>(clip));
  host->addComponent(animation);
  std::vector<PhShapeLayerComponent *> shapes;
  for (const char *name : {"One", "Two"}) {
    auto *layer = host->createChild(name);
    auto shape = std::make_shared<PhShapeLayerComponent>();
    layer->addComponent(shape);
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    shapes.push_back(shape.get());
  }
  shapes[1]->setLocked(true);
  ASSERT_TRUE(scenes->registerScene(sceneName, composite));
  registered = true;
  runtime = scenes->findRuntimeForSceneId(composite->id());
  ASSERT_NE(runtime, nullptr);
  model.setCommandServer(commands);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector{host->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  ASSERT_TRUE(model.showsClip());

  for (const char *motion : {"drawOn", "drawOnMiddle", "drawOn"}) {
    model.putShapeMotion(motion, {QString::fromStdString(host->id())});
    settle();
  }
  std::set<std::string> paths;
  for (const auto &track : clip->clip()->tracks())
    paths.insert(track.path());
  EXPECT_EQ(paths.size(), 4u);
  for (const std::string &path : paths)
    EXPECT_EQ(path.find("Two"), std::string::npos) << path << " is locked";
  // Saved from the clip, it is put into it again.
  {
    const OwnUser user("PhTimelineModelTest_OwnClipDrawing");
    QVariantList all;
    for (int i = 0; i < model.tracks().size(); ++i)
      for (const char *path : {"lineEnd", "lineWidth", "fillOpacity"})
        for (const QVariant &key : keysOf(model, i, path))
          all.push_back(keyRef(i, path, key.toMap()["local"].toDouble()));
    ASSERT_TRUE(model.saveMotion(all, "Mine", true));
    for (int i = 0; i < 3; ++i)
      commands->undo();
    settle();
    ASSERT_TRUE(clip->clip()->tracks().empty());
    model.putOwnMotion(QString::fromStdString(PhOwnMotions::all()[0].id),
                       {QString::fromStdString(host->id())});
    settle();
    EXPECT_EQ(clip->clip()->tracks().size(), 3u);
  }
  EXPECT_TRUE(model.previewing());
  EXPECT_FLOAT_EQ(shapes[0]->fillOpacity(), 0.0f);
  EXPECT_FLOAT_EQ(shapes[0]->lineStart(), 0.0f);
  EXPECT_FLOAT_EQ(shapes[0]->lineWidth(), 3.0f);
  model.setPreviewing(false);
  settle();
  EXPECT_FLOAT_EQ(shapes[0]->fillOpacity(), 1.0f);
  EXPECT_FLOAT_EQ(shapes[0]->lineWidth(), 0.0f);
  EXPECT_FLOAT_EQ(shapes[0]->lineEnd(), 1.0f);

  // One that has it be another colour and another shape for a while.
  const OwnUser user("PhTimelineModelTest_OwnClipLooks");
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 1.0f);
  PhShapeLayerComponent star;
  star.setKind(PhShapeLayerComponent::Kind::Star);
  const auto variant = [](const auto &value) {
    return PhVariant(std::make_shared<std::decay_t<decltype(value)>>(value));
  };
  PhOwnMotions::Motion looks;
  auto &keyed = looks.looks.emplace().keys;
  auto &track = keyed.addTrack(PhTimelineTrackKind::Animation, "starts");
  track.target = "shape 0";
  auto &saved = track.clips.emplace_back().animation;
  const auto key = [&](const char *path, const char *type,
                       std::vector<PhVariant> values) {
    const auto &adapter = *PhAnimationAdapterRegistry::find(type);
    auto &property = saved.track(path, type);
    property.ensureChannels(static_cast<size_t>(adapter.channelCount()));
    for (size_t i = 0; i < values.size(); ++i) {
      const auto made =
          adapter.keysOf(adapter.numbersOf(values[i]), static_cast<double>(i),
                         PhKeyInterp::Linear);
      for (size_t c = 0; c < made.size(); ++c)
        property.channel(c).insertKey(made[c]);
    }
  };
  const PhVectorShape2d box = PhShapeLayerComponent().asPath();
  key("fillColor", "Color",
      {variant(red), variant(PhColor(1.0f, 1.0f, 1.0f, 1.0f))});
  key("vectorShape", "VectorShape2d",
      {variant(box), variant(star.asPath()), variant(box)});
  std::string error;
  const std::string id = PhOwnMotions::save(looks, "Looks", error);
  ASSERT_FALSE(id.empty()) << error;
  shapes[0]->setFillColor(blue);
  const size_t before = clip->clip()->tracks().size();
  model.setPlayhead(5.0);
  settle();
  model.putOwnMotion(QString::fromStdString(id),
                     {QString::fromStdString(host->id())});
  settle();
  EXPECT_EQ(clip->clip()->tracks().size(), before + 2);
  EXPECT_EQ(shapes[0]->kind(), PhShapeLayerComponent::Kind::Path);
  EXPECT_EQ(shapes[0]->fillColor(), blue);
  model.setPlayhead(6.0);
  settle();
  EXPECT_EQ(shapes[0]->fillColor(), PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  EXPECT_GT(shapes[0]->vectorShape().outline().knotCount(), 4u);
  // Its keys are a motion again.
  QVariantList all;
  for (int i = 0; i < model.tracks().size(); ++i)
    for (const char *path : {"fillColor", "vectorShape"})
      for (const QVariant &each : keysOf(model, i, path))
        all.push_back(keyRef(i, path, each.toMap()["local"].toDouble()));
  EXPECT_EQ(all.size(), 5);
  EXPECT_TRUE(model.saveMotion(all, "Again", false));
  model.setPreviewing(false);
  settle();
  EXPECT_EQ(shapes[0]->fillColor(), blue);
  EXPECT_EQ(shapes[0]->vectorShape().outline().knotCount(), 4u);
  commands->undo();
  settle();
  EXPECT_EQ(clip->clip()->tracks().size(), before);
  EXPECT_NE(shapes[0]->kind(), PhShapeLayerComponent::Kind::Path);

  // One that trims it brings what does so.
  PhShapeTrimLayerComponent trim;
  PhArchive component = PhReflectionArchive::save(&trim, trim.typeInfo());
  component.remove("id");
  looks.looks->keys = {};
  looks.looks->modifiers = {{"trim 0", component}};
  auto &trimmed =
      looks.looks->keys.addTrack(PhTimelineTrackKind::Animation, "comes");
  trimmed.target = "trim 0";
  trimmed.clips.emplace_back().animation.track("end", "float").channel(0) = [] {
    PhAnimationChannel channel;
    channel.insertKey({0.0, 0.0, PhKeyInterp::Linear});
    channel.insertKey({1.0, 1.0, PhKeyInterp::Linear});
    return channel;
  }();
  const std::string trims = PhOwnMotions::save(looks, "Trims", error);
  ASSERT_FALSE(trims.empty()) << error;
  auto *layer = static_cast<PhLayer *>(shapes[0]->ownerNode());
  model.setPlayhead(5.0);
  settle();
  for (int i = 0; i < 2; ++i) {
    model.putOwnMotion(QString::fromStdString(trims),
                       {QString::fromStdString(host->id())});
    settle();
    EXPECT_EQ(clip->clip()->tracks().size(), before + 1);
    auto *given = layer->getComponent<PhShapeTrimLayerComponent>();
    ASSERT_NE(given, nullptr);
    EXPECT_FLOAT_EQ(given->end(), 0.0f) << "it is shown";
    if (i == 0) {
      commands->undo();
      settle();
      EXPECT_EQ(layer->getComponent<PhShapeTrimLayerComponent>(), nullptr);
      EXPECT_EQ(clip->clip()->tracks().size(), before);
    }
  }
  all.clear();
  for (int i = 0; i < model.tracks().size(); ++i)
    for (const QVariant &each : keysOf(model, i, "end"))
      all.push_back(keyRef(i, "end", each.toMap()["local"].toDouble()));
  EXPECT_EQ(all.size(), 2);
  EXPECT_TRUE(model.saveMotion(all, "Trims Again", true));
  model.setPreviewing(false);
  settle();
  EXPECT_FLOAT_EQ(layer->getComponent<PhShapeTrimLayerComponent>()->end(),
                  1.0f);
}

// A 3D node has no opacity: it pops, turns and hops, by its own way up.
TEST_F(PhTimelineModelTest, AMotionIsPutOnANodeAndInAnAnimationsClip) {
  auto *arm = cube->createChild("Arm");
  cube->transform().setScale(PhVector3f(2.0f, 2.0f, 2.0f));
  auto clip = std::make_shared<PhAnimationClipResource>();
  auto *animation = static_cast<PhAnimationComponent3d *>(
      cube->createComponent("AnimationComponent3d"));
  animation->setAutoPlay(false);
  animation->setClip(PhRef<PhAnimationResource>(clip));
  open();
  select(cube);
  ASSERT_TRUE(model.showsClip());
  const QStringList armId{QString::fromStdString(arm->id())};
  model.putMotion("fadeIn", armId);
  settle();
  EXPECT_TRUE(clip->clip()->tracks().empty());

  model.putMotion("popIn", armId);
  settle();
  ASSERT_EQ(clip->clip()->tracks().size(), 1u);
  EXPECT_EQ(clip->clip()->tracks()[0].path(), "Arm:scale");
  model.putMotion("hop", armId);
  settle();
  // It is one unit high where nothing is drawn, half a one in its parent.
  const Keys none;
  EXPECT_NE(keysIn(clip->clip()->tracks(), "Arm:position"), none);
  const auto &height = clip->clip()->tracks()[1].channels()[1].keys();
  ASSERT_EQ(height.size(), 3u);
  EXPECT_NEAR(height[1].value, 0.2, 1e-6);
  // It is shown popping in, and the scene is what it was.
  EXPECT_TRUE(model.previewing());
  EXPECT_FLOAT_EQ(arm->transform().scale().x(), 0.0f);
  model.setPreviewing(false);
  settle();
  EXPECT_FLOAT_EQ(arm->transform().scale().x(), 1.0f);

  // What the clip does not reach is left as it is.
  model.putMotion("popIn", {QString::fromStdString(other->id())});
  settle();
  EXPECT_EQ(clip->clip()->tracks().size(), 2u);
}
