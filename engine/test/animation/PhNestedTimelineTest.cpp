// A timeline played by a clip of another: where it is, how fast it goes, when
// it is over, and what it leaves alone while it is not its turn.

#include <PhEngine.hpp>
#include <animation/PhAnimationClip.hpp>
#include <animation/PhKeyframe.hpp>
#include <animation/PhTimeline.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <core/PhTransport.hpp>
#include <math/PhVector.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

// Keeps the clock's times it was started and paused at.
struct FakePlayer : PhTransport {
  struct Start {
    double mixTime;
    double position;
  };
  const double *clock = nullptr;
  std::vector<Start> starts;
  std::vector<double> pauses;
  bool playing = false;

  void play() override { playing = true; }
  void pause() override {
    if (playing)
      pauses.push_back(*clock);
    playing = false;
  }
  void stop() override { pause(); }
  void seek(double) override {}
  PhPlaybackState playbackState() const override {
    return playing ? PhPlaybackState::Playing : PhPlaybackState::Paused;
  }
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
  void playAt(double mixTime, double position) override {
    starts.push_back({mixTime, position});
    playing = true;
  }
};

PhTimelineClip clipOf(const std::string &reference, double start,
                      double duration) {
  PhTimelineClip clip;
  clip.reference = reference;
  clip.start = start;
  clip.duration = duration;
  return clip;
}

// Position.x of `target` from -> to over `length` seconds.
PhTimeline ramp(const std::string &target, double from, double to,
                double length) {
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  track.target = target;
  auto &keys =
      track.clips.emplace_back().animation.track("position", "Vector3f");
  keys.ensureChannels(3);
  keys.channel(0).insertKey({0.0, from, PhKeyInterp::Linear});
  keys.channel(0).insertKey({length, to, PhKeyInterp::Linear});
  keys.channel(1).insertKey({0.0, 0.0});
  keys.channel(2).insertKey({0.0, 0.0});
  return tl;
}

void addMarker(PhTimeline &tl, const std::string &name, double at,
               PhTimelineMarkerAction action = PhTimelineMarkerAction::None) {
  PhTimelineClip clip = clipOf(name, at, 0.0);
  clip.action = action;
  tl.addTrack(PhTimelineTrackKind::Marker).clips.push_back(clip);
}

// A show that plays two scenes of it, "a" and "b", all on one clock. As the
// components of a scene do, each looks once a step -- before the show, or
// after it.
class PhNestedTimelineTest : public ::testing::TestWithParam<bool> {
protected:
  void SetUp() override {
    node = scene.createNode("Moved");
    node->setId("moved");
    for (PhTimelinePlayer *player : {&show, &a, &b})
      player->setClock([this] { return clock; });
    show.setTransport("a", &a);
    show.setTransport("b", &b);
    show.setTimeline(clips({}));
    // As a component whose timeline another plays has it when it starts.
    a.rest();
    b.rest();
  }
  static PhTimeline clips(std::vector<PhTimelineClip> clips) {
    PhTimeline tl;
    tl.addTrack(PhTimelineTrackKind::Timeline).clips = std::move(clips);
    return tl;
  }
  void look() {
    if (GetParam()) {
      a.evaluate(&scene);
      b.evaluate(&scene);
    }
    show.evaluate(&scene);
    if (!GetParam()) {
      a.evaluate(&scene);
      b.evaluate(&scene);
    }
  }
  void play() {
    show.play();
    look();
  }
  // Until the show is at `time`, in steps of a frame.
  void until(double time) {
    while (show.time() < time - 1e-9 && show.isPlaying()) {
      clock += 1.0 / 60.0;
      look();
    }
  }
  double x() const { return node->transform().position().x(); }
  void put(double x) {
    node->transform().setPosition(PhVector3f(static_cast<float>(x), 0, 0));
  }

  PhScene3d scene;
  PhNode3d *node = nullptr;
  double clock = 100.0;
  PhTimelinePlayer a, b, show;
};

INSTANTIATE_TEST_SUITE_P(WhoeverLooksFirst, PhNestedTimelineTest,
                         ::testing::Bool());

} // namespace

TEST_P(PhNestedTimelineTest, ItIsWhereItsClipHasGotTo) {
  a.setTimeline(ramp("moved", 0.0, 10.0, 10.0));
  show.setTimeline(clips({clipOf("a", 2.0, 4.0)}));
  put(-1.0);
  play();
  until(1.0);
  EXPECT_NEAR(x(), -1.0, 1e-6) << "it is not its turn";
  EXPECT_TRUE(a.resting());
  until(4.0);
  EXPECT_NEAR(a.time(), show.time() - 2.0, 1e-6);
  EXPECT_NEAR(x(), show.time() - 2.0, 1e-3);
  until(7.0);
  EXPECT_NEAR(x(), 4.0, 1e-4) << "to its end, not to the last look before it";
  EXPECT_FALSE(a.isPlaying());
  put(-1.0);
  until(8.0);
  EXPECT_NEAR(x(), -1.0, 1e-6) << "somebody else's now";
}

TEST_P(PhNestedTimelineTest, ItIsShownWhereThePlayheadIsPut) {
  a.setTimeline(ramp("moved", 0.0, 10.0, 10.0));
  b.setTimeline(ramp("moved", 100.0, 110.0, 10.0));
  show.setTimeline(clips({clipOf("a", 0.0, 5.0), clipOf("b", 6.0, 5.0)}));
  show.setTime(3.0);
  show.evaluate(&scene); // the editor's, which looks at no other
  EXPECT_NEAR(x(), 3.0, 1e-4);
  show.setTime(8.0);
  show.evaluate(&scene);
  EXPECT_NEAR(x(), 102.0, 1e-3);
  put(-1.0);
  show.setTime(5.5);
  show.evaluate(&scene);
  EXPECT_NEAR(x(), 5.0, 1e-3) << "as the one before left it";
  put(-1.0);
  show.evaluate(&scene);
  look();
  EXPECT_NEAR(x(), -1.0, 1e-6) << "somebody else's now";
}

TEST_P(PhNestedTimelineTest, OneAfterAnotherMoveTheSameThing) {
  a.setTimeline(ramp("moved", 0.0, 2.0, 2.0));
  b.setTimeline(ramp("moved", 50.0, 52.0, 2.0));
  show.setTimeline(clips({clipOf("a", 0.0, 2.0), clipOf("b", 2.0, 2.0)}));
  play();
  EXPECT_NEAR(x(), 0.0, 1e-3);
  while (show.time() < 3.95) {
    clock += 1.0 / 60.0;
    look();
    const double t = show.time();
    EXPECT_NEAR(x(), t < 2.0 ? t : 50.0 + (t - 2.0), 2e-2) << t;
  }
}

TEST_P(PhNestedTimelineTest, ItGoesAsFastAsTheShowAndItsClip) {
  a.setTimeline(ramp("moved", 0.0, 100.0, 100.0));
  a.setRate(7.0); // its own, for when it plays by itself
  PhTimelineClip clip = clipOf("a", 0.0, 20.0);
  clip.timeScale = 2.0;
  show.setTimeline(clips({clip}));
  play();
  until(1.0);
  EXPECT_NEAR(x(), 2.0 * show.time(), 1e-3);
  show.setRate(3.0);
  until(5.0);
  EXPECT_NEAR(x(), 2.0 * show.time(), 1e-3);
  show.setRate(0.5);
  until(6.0);
  EXPECT_NEAR(x(), 2.0 * show.time(), 1e-3);
  until(20.0);
  look();
  EXPECT_NEAR(x(), 40.0, 1e-2) << "over with its clip, however long that took";
  EXPECT_EQ(a.rate(), 7.0);
}

TEST_P(PhNestedTimelineTest, ItStopsAndGoesOnWithTheShow) {
  a.setTimeline(ramp("moved", 0.0, 10.0, 10.0));
  show.setTimeline(clips({clipOf("a", 1.0, 8.0)}));
  play();
  until(3.0);
  show.pause();
  look();
  const double held = show.time();
  clock += 5.0;
  look();
  EXPECT_NEAR(show.time(), held, 1e-9);
  EXPECT_NEAR(x(), held - 1.0, 1e-3);
  show.play();
  look();
  until(5.0);
  EXPECT_NEAR(x(), show.time() - 1.0, 1e-3);
  show.stop();
  look();
  put(-1.0);
  look();
  EXPECT_NEAR(x(), -1.0, 1e-6) << "back at 0, before its clip";
}

TEST_P(PhNestedTimelineTest, EveryPassOfALoopPlaysAllOfIt) {
  PhTimeline scene = ramp("moved", 0.0, 1.0, 1.0);
  addMarker(scene, "begins", 0.0);
  addMarker(scene, "nearly over", 0.99);
  a.setTimeline(scene);
  PhTimeline tl = clips({clipOf("a", 0.0, 1.0)});
  tl.setDuration(1.0);
  show.setTimeline(tl);
  show.setLoop(true);
  play();
  for (int i = 0; i < 60 * 4 + 10; ++i) {
    clock += 1.0 / 60.0;
    look();
    EXPECT_NEAR(x(), show.time(), 2e-2);
  }
  EXPECT_EQ(a.markerCount(), 9u) << "five beginnings, four ends";
}

TEST_P(PhNestedTimelineTest, APlayerIsHandedOnAtTheMomentOneEnds) {
  FakePlayer movie;
  movie.clock = &clock;
  PhTimeline scene;
  scene.addTrack(PhTimelineTrackKind::Media).clips = {
      clipOf("movie", 0.0, 10.0)};
  for (PhTimelinePlayer *player : {&a, &b}) {
    player->setTransport("movie", &movie);
    player->setTimeline(scene);
  }
  show.setTimeline(clips({clipOf("a", 0.0, 2.0), clipOf("b", 2.0, 2.0)}));
  play();
  look();
  ASSERT_EQ(movie.starts.size(), 1u);
  const double began = movie.starts[0].mixTime;
  until(1.95);
  EXPECT_TRUE(movie.playing);
  EXPECT_EQ(movie.pauses.size(), 0u) << "nobody else touches it before";
  until(3.0);
  EXPECT_TRUE(movie.playing);
  ASSERT_EQ(movie.starts.size(), 2u);
  EXPECT_NEAR(movie.starts[1].mixTime, began + 2.0, 1e-6);
  EXPECT_EQ(movie.starts[1].position, 0.0);
  until(4.5);
  EXPECT_FALSE(movie.playing);
}

TEST_P(PhNestedTimelineTest, OneWithPlayersOfItsOwnIsHandedItsMomentAhead) {
  FakePlayer movie;
  movie.clock = &clock;
  PhTimeline scene;
  scene.addTrack(PhTimelineTrackKind::Media).clips = {
      clipOf("movie", 0.0, 10.0)};
  b.setTransport("movie", &movie);
  b.setTimeline(scene);
  a.setTimeline(ramp("moved", 0.0, 2.0, 2.0));
  show.setTimeline(clips({clipOf("a", 0.0, 2.0), clipOf("b", 2.0, 2.0)}));
  play();
  while (movie.starts.empty() && show.isPlaying()) {
    clock += 1.0 / 60.0;
    look();
  }
  ASSERT_FALSE(movie.starts.empty());
  EXPECT_GT(movie.starts[0].mixTime, clock) << "still to come";
  EXPECT_LT(show.time(), 2.0);
}

TEST_P(PhNestedTimelineTest, WhatItActivatesIsActiveInItsTurnOnly) {
  PhTimeline scene;
  scene.addTrack(PhTimelineTrackKind::Activation).clips = {
      clipOf("moved", 0.0, 10.0)};
  a.setTimeline(scene);
  b.setTimeline(scene);
  show.setTimeline(clips(
      {clipOf("a", 1.0, 1.0), clipOf("b", 2.0, 1.0), clipOf("a", 4.0, 1.0)}));
  play();
  EXPECT_FALSE(node->isActive());
  until(0.99);
  EXPECT_FALSE(node->isActive());
  until(1.2);
  while (show.time() < 2.9) {
    EXPECT_TRUE(node->isActive()) << show.time() << ": from one to the other";
    clock += 1.0 / 60.0;
    look();
  }
  until(3.5);
  EXPECT_FALSE(node->isActive());
  until(4.5);
  EXPECT_TRUE(node->isActive());
}

TEST_P(PhNestedTimelineTest, AMarkerInItStopsItAndNotTheShow) {
  PhTimeline scene = ramp("moved", 0.0, 10.0, 10.0);
  addMarker(scene, "hold", 1.0, PhTimelineMarkerAction::Pause);
  a.setTimeline(scene);
  show.setTimeline(clips({clipOf("a", 0.0, 3.0), clipOf("a", 5.0, 3.0)}));
  play();
  until(2.0);
  EXPECT_TRUE(show.isPlaying());
  EXPECT_NEAR(x(), 1.0, 1e-3);
  until(4.0);
  EXPECT_TRUE(a.resting()) << "its clip is over all the same";
  until(5.5);
  EXPECT_NEAR(x(), show.time() - 5.0, 1e-3) << "from its beginning again";
}

TEST_P(PhNestedTimelineTest, AJumpTakesItAlong) {
  a.setTimeline(ramp("moved", 0.0, 10.0, 10.0));
  b.setTimeline(ramp("moved", 100.0, 110.0, 10.0));
  PhTimeline tl = clips({clipOf("a", 0.0, 2.0), clipOf("b", 4.0, 4.0)});
  addMarker(tl, "there", 5.0);
  PhTimelineClip jump = clipOf("go", 1.0, 0.0);
  jump.action = PhTimelineMarkerAction::Jump;
  jump.jumpTo = "there";
  tl.addTrack(PhTimelineTrackKind::Marker).clips = {jump};
  show.setTimeline(tl);
  play();
  until(5.5);
  look();
  EXPECT_NEAR(x(), 100.0 + show.time() - 4.0, 1e-2);
  EXPECT_TRUE(a.resting());
}

TEST_P(PhNestedTimelineTest, ThreeDeepIsStillOneClock) {
  b.setTimeline(ramp("moved", 0.0, 10.0, 10.0));
  a.setTransport("b", &b);
  PhTimelineClip twice = clipOf("b", 1.0, 1.0);
  twice.timeScale = 2.0;
  a.setTimeline(clips({twice}));
  PhTimelineClip slow = clipOf("a", 1.0, 6.0);
  slow.timeScale = 0.5;
  show.setTimeline(clips({slow}));
  put(-1.0);
  play();
  until(2.9);
  EXPECT_NEAR(x(), -1.0, 1e-6);
  until(4.0); // a at 1.5, b at 1
  EXPECT_NEAR(x(), show.time() - 3.0, 2e-2);
  until(5.5);
  EXPECT_NEAR(x(), 2.0, 1e-3);
  EXPECT_FALSE(b.resting()) << "a has ended, and stays where it did";
  PhTimeline longer = show.timeline();
  longer.setDuration(9.0);
  show.setTimeline(longer);
  until(7.5);
  EXPECT_TRUE(a.resting());
  EXPECT_TRUE(b.resting());
}

namespace {

class PhNestedTimelineSceneTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    scene = std::make_shared<PhScene3d>();
    scene->createNode("Moved")->setId("moved");
  }
  PhTimelineComponent3d *addTimeline(const char *id) {
    auto *component = static_cast<PhTimelineComponent3d *>(
        scene->createNode(id)->createComponent("TimelineComponent3d"));
    component->setId(id);
    return component;
  }
  static PhTimeline playing(const std::string &id) {
    PhTimeline tl;
    tl.addTrack(PhTimelineTrackKind::Timeline).clips = {clipOf(id, 1.0, 2.0)};
    return tl;
  }
  double x() const {
    return static_cast<PhNode3d *>(scene->findObjectById("moved"))
        ->transform()
        .position()
        .x();
  }
  std::shared_ptr<PhScene3d> scene;
};

} // namespace

// Whichever of them is made, and so started, first.
TEST_F(PhNestedTimelineSceneTest, OneThatIsPlayedDoesNotStartByItself) {
  for (const bool first : {true, false}) {
    PhTimelineComponent3d *show = nullptr;
    const std::string id = first ? "part1" : "part2";
    if (!first)
      show = addTimeline("show2");
    auto *part = addTimeline(id.c_str());
    if (first)
      show = addTimeline("show1");
    PhTimeline tl = ramp("moved", 5.0, 6.0, 1.0);
    addMarker(tl, "begins", 0.0);
    part->setTimeline(tl);
    show->setTimeline(playing(id));
    ASSERT_TRUE(part->autoPlay());
    EXPECT_TRUE(PhTimelinePlayer::isConducted(scene.get(), part->player()));
    EXPECT_FALSE(PhTimelinePlayer::isConducted(scene.get(), show->player()));
  }
  scene->start();
  for (int i = 0; i < 5; ++i)
    scene->update(1.0 / 60.0);
  for (const char *id : {"part1", "part2"}) {
    auto &part = static_cast<PhTimelineComponent3d *>(scene->findObjectById(id))
                     ->player();
    EXPECT_FALSE(part.isPlaying());
    EXPECT_EQ(part.markerCount(), 0u);
  }
  EXPECT_NEAR(x(), 0.0, 1e-6);
  scene->stop();
}

TEST_F(PhNestedTimelineSceneTest, GoingRoundInCirclesIsNotPlayed) {
  auto *a = addTimeline("a");
  auto *b = addTimeline("b");
  auto *c = addTimeline("c");
  a->setTimeline(playing("b"));
  b->setTimeline(playing("c"));
  c->setTimeline(playing("a"));
  EXPECT_TRUE(
      PhTimelinePlayer::conducts(scene.get(), a->player(), c->player()));
  EXPECT_FALSE(PhTimelinePlayer::isConducted(scene.get(), a->player()));
  for (auto *each : {a, b, c}) {
    each->setTime(1.5);
    each->evaluateNow();
  }
  // Itself, too.
  a->setTimeline(playing("a"));
  a->setTime(1.5);
  a->evaluateNow();
  scene->start();
  for (int i = 0; i < 5; ++i)
    scene->update(1.0 / 60.0);
  EXPECT_TRUE(b->playing()) << "nobody plays it any more";
  EXPECT_FALSE(a->playing()) << "c does, and that is no circle now";
  scene->stop();

  // One link less, and the rest of them play.
  c->setTimeline(ramp("moved", 5.0, 6.0, 1.0));
  b->setTime(1.5);
  b->evaluateNow();
  EXPECT_NEAR(x(), 5.5, 1e-3);
}