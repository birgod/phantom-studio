// A timeline played while its scene is stopped, to try it.

#include <animation/PhKeyframe.hpp>
#include <animation/PhTimeline.hpp>
#include <command/PhCommandServer.hpp>
#include <core/PhTransport.hpp>
#include <math/PhVector.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhTimelineComponent2d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhAnimationPreview.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>
#include "PhGraphAssetsTest.hpp"

#include <memory>
#include <string>
#include <vector>

namespace {

// What a timeline asks of a player.
struct HeardTransport : PhTransport {
  int starts = 0;
  PhPlaybackState state = PhPlaybackState::Stopped;

  void play() override { state = PhPlaybackState::Playing; }
  void pause() override { state = PhPlaybackState::Paused; }
  void stop() override { state = PhPlaybackState::Stopped; }
  void seek(double) override {}
  PhPlaybackState playbackState() const override { return state; }
  double position() const override { return 0.0; }
  double duration() const override { return 0.0; }
  void setLoop(bool) override {}
  bool loop() const override { return false; }
  void setRate(double) override {}
  double rate() const override { return 1.0; }
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }
  void cue(double) override { state = PhPlaybackState::Paused; }
  bool isCued() const override { return true; }
  void playAt(double, double) override {
    ++starts;
    state = PhPlaybackState::Playing;
  }
};

// From 0 to 10 in a second.
PhAnimationClip slide(const char *path, const char *typeName) {
  PhAnimationClip clip;
  auto &track = clip.track(path, typeName);
  track.ensureChannels(typeName[6] == '3' ? 3 : 2);
  track.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Linear});
  track.channel(0).insertKey({1.0, 10.0, PhKeyInterp::Linear});
  return clip;
}

class PhTimelineTrialTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    scene = std::make_shared<PhScene3d>();
    node = scene->createNode("Moved");
    timeline = addTimeline("Timeline", node->id());
  }
  void TearDown() override {
    runtime.reset();
    if (runs)
      scenes().unregisterScene(kName);
    PhGraphAssetsTest::TearDown();
  }

  static PhSceneServer &scenes() {
    return PhEngine::instance().getSubsystem<PhSceneServer>();
  }

  PhTimelineComponent3d *addTimeline(const char *name,
                                     const std::string &target) {
    auto *made = static_cast<PhTimelineComponent3d *>(
        scene->createNode(name)->createComponent("TimelineComponent3d"));
    made->setAutoPlay(false);
    PhTimeline tl;
    auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
    track.target = target;
    track.clips.emplace_back().animation = slide("position", "Vector3f");
    made->setTimeline(tl);
    return made;
  }
  void open(const std::shared_ptr<PhScene> &opened) {
    ASSERT_TRUE(scenes().registerScene(kName, opened));
    runs = true;
    runtime = scenes().findRuntimeForSceneId(opened->id());
    ASSERT_NE(runtime, nullptr);
    runtime->load();
    runtime->flush();
  }
  // On a clock of the test's, not on the sound's.
  void open() {
    open(scene);
    timeline->player().setClock([this] { return clock; });
  }
  void pass(double seconds) {
    for (int i = 0; i < 10; ++i) {
      clock += seconds / 10.0;
      runtime->flush();
    }
  }
  float x() const { return node->transform().position().x(); }

  static constexpr const char *kName = "timeline-trial-test";
  std::shared_ptr<PhScene3d> scene;
  std::shared_ptr<PhSceneRuntime> runtime;
  PhNode3d *node = nullptr;
  PhTimelineComponent3d *timeline = nullptr;
  double clock = 100.0;
  bool runs = false;
};

} // namespace

TEST_F(PhTimelineTrialTest, ItPlaysInASceneThatIsStopped) {
  open();
  pass(1.0);
  EXPECT_FALSE(scene->hasLiveContent());
  timeline->play();
  EXPECT_TRUE(scene->hasLiveContent()) << "to be drawn";
  runtime->flush();
  pass(0.5);
  EXPECT_NEAR(x(), 5.0f, 1e-3f);
  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Stopped);

  // Held still it leaves things to whoever moves them.
  timeline->pause();
  runtime->flush();
  runtime->flush();
  EXPECT_FALSE(scene->hasLiveContent());
  node->transform().setPosition(PhVector3f(7.0f, 0.0f, 0.0f));
  runtime->postTask([](PhScene &) {});
  pass(1.0);
  EXPECT_FLOAT_EQ(x(), 7.0f);

  timeline->play();
  runtime->flush();
  pass(0.25);
  EXPECT_NEAR(x(), 7.5f, 1e-3f) << "from where it was paused";
  pass(1.0);
  EXPECT_FALSE(timeline->playing()) << "over";
  EXPECT_FLOAT_EQ(x(), 10.0f);
  EXPECT_FALSE(scene->hasLiveContent());
}

TEST_F(PhTimelineTrialTest, ItIsOverWhenTheSceneStarts) {
  open();
  timeline->play();
  runtime->flush();
  pass(0.5);
  runtime->start();
  runtime->flush();
  EXPECT_FALSE(timeline->playing()) << "it is not to play with the scene";
  runtime->stop();
  runtime->flush();

  timeline->setAutoPlay(true);
  runtime->start();
  runtime->flush();
  EXPECT_TRUE(timeline->playing());
  timeline->player().setClock([this] { return clock; });
  scene->update(0.0);
  runtime->pause();
  runtime->flush();
  const double time = timeline->time();
  runtime->postTask([](PhScene &) {});
  pass(0.25);
  EXPECT_EQ(timeline->time(), time) << "nothing moves in a paused scene";
}

TEST_F(PhTimelineTrialTest, WhatItPlaysStopsWithIt) {
  HeardTransport movie;
  PhTimeline tl;
  auto &clip = tl.addTrack(PhTimelineTrackKind::Media).clips.emplace_back();
  clip.duration = 5.0;
  clip.reference = "movie";
  timeline->setTimeline(tl);
  open();
  timeline->player().setTransport("movie", &movie);
  timeline->play();
  runtime->flush();
  pass(0.5);
  EXPECT_EQ(movie.starts, 1);
  EXPECT_TRUE(movie.isPlaying());
  timeline->pause();
  EXPECT_FALSE(movie.isPlaying());

  timeline->play();
  runtime->flush();
  pass(0.5);
  EXPECT_TRUE(movie.isPlaying());
  timeline->setEnabled(false);
  EXPECT_FALSE(movie.isPlaying());
  timeline->setEnabled(true);

  timeline->play();
  runtime->flush();
  pass(0.5);
  EXPECT_TRUE(movie.isPlaying());
  timeline->node()->removeComponent(timeline);
  EXPECT_FALSE(movie.isPlaying());
}

TEST_F(PhTimelineTrialTest, ATimelineOfItPlaysToo) {
  auto *inner = addTimeline("Inner", node->id());
  PhTimeline tl;
  auto &clip = tl.addTrack(PhTimelineTrackKind::Timeline).clips.emplace_back();
  clip.start = 0.5;
  clip.duration = 1.0;
  clip.reference = inner->id();
  timeline->setTimeline(tl);
  open();
  inner->player().setClock([this] { return clock; });
  timeline->play();
  runtime->flush();
  pass(0.4);
  EXPECT_FLOAT_EQ(x(), 0.0f);
  pass(0.6);
  EXPECT_GT(x(), 4.0f);
  EXPECT_NEAR(x(), (timeline->time() - 0.5) * 10.0, 1e-3);
  pass(1.0);
  EXPECT_FALSE(timeline->playing());
  EXPECT_FALSE(inner->playing());
}

TEST_F(PhTimelineTrialTest, WhatIsMovedMeanwhileIsRecorded) {
  PhTimeline tl = timeline->timeline();
  tl.setDuration(2.0);
  auto tracks = tl.tracks();
  tracks[0].record = true;
  tl.setTracks(tracks);
  timeline->setTimeline(tl);
  open();
  const auto keys = [this] {
    return timeline->timeline()
        .tracks()[0]
        .clips[0]
        .animation.findTrack("position")
        ->channels()[0]
        .keyCount();
  };
  ASSERT_EQ(keys(), 2u);
  timeline->setRecording(true);
  timeline->play();
  runtime->flush();
  pass(0.2);
  for (int i = 0; i < 20; ++i) {
    node->transform().setPosition(
        PhVector3f(static_cast<float>(i % 5), 0.0f, 0.0f));
    pass(0.02);
  }
  timeline->pause();
  runtime->flush();
  runtime->flush();
  EXPECT_GT(keys(), 4u);
  PhEngine::instance().getSubsystem<PhCommandServer>().undo();
  runtime->flush();
  EXPECT_EQ(keys(), 2u);
}

// On the clock it has itself, which runs whether there is anything to hear or
// not.
TEST_F(PhTimelineTrialTest, OnALayerItPlaysToo) {
  auto composite = std::make_shared<PhSceneComposite>();
  auto *layer = composite->createLayer("Moved");
  auto component = std::make_shared<PhTimelineLayerComponent>();
  component->setAutoPlay(false);
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  track.target = layer->id();
  track.clips.emplace_back().animation = slide("position", "Vector2f");
  component->setTimeline(tl);
  composite->createLayer("Timeline")->addComponent(component);
  open(composite);
  component->play();
  EXPECT_TRUE(composite->hasLiveContent());
  EXPECT_TRUE(eventually([&] {
    runtime->flush();
    return !component->playing();
  }));
  EXPECT_FLOAT_EQ(layer->position().x(), 10.0f);
}

// In a 2D scene, where one timeline plays another as well.
TEST_F(PhTimelineTrialTest, OnA2dNodeItPlaysToo) {
  auto flat = std::make_shared<PhScene2d>();
  auto *moved = flat->createNode("Moved");
  const auto add = [&](const char *name, const PhTimeline &tl) {
    auto component = std::make_shared<PhTimelineComponent2d>();
    component->setAutoPlay(false);
    component->setTimeline(tl);
    flat->createNode(name)->addComponent(component);
    return component;
  };
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  track.target = moved->id();
  track.clips.emplace_back().animation = slide("position", "Vector2f");
  const auto part = add("Part", tl);
  PhTimeline whole;
  auto &clip =
      whole.addTrack(PhTimelineTrackKind::Timeline).clips.emplace_back();
  clip.start = 1.0;
  clip.duration = 1.0;
  clip.reference = part->node()->id();
  const auto show = add("Show", whole);
  open(flat);
  for (const auto &each : {part, show})
    each->player().setClock([this] { return clock; });

  show->setTime(1.5);
  show->evaluateNow();
  EXPECT_NEAR(moved->position().x(), 5.0f, 1e-3f);
  flat->animationPreview().end();
  EXPECT_FLOAT_EQ(moved->position().x(), 0.0f);

  show->setTime(0.0);
  show->play();
  runtime->flush();
  EXPECT_TRUE(flat->hasLiveContent());
  pass(1.5);
  EXPECT_NEAR(moved->position().x(), 5.0f, 0.6f);
  show->stop();
  pass(0.1);
  EXPECT_FLOAT_EQ(moved->position().x(), 0.0f);

  runtime->start();
  for (const auto &each : {part, show})
    each->player().setClock([this] { return clock; });
  show->play();
  for (int i = 0; i < 30; ++i) {
    clock += 0.1;
    runtime->flush();
    flat->update(0.1);
  }
  EXPECT_FLOAT_EQ(moved->position().x(), 10.0f);
}
