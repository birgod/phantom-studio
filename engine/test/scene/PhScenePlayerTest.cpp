#include "scene/PhScenePlayer.hpp"

#include "animation/PhTimelinePlayer.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhTimelineLayerComponent.hpp"

#include <memory>

#include <gtest/gtest.h>

namespace {

using Action = PhScenePlayer::Action;
using State = PhScene::SceneState;

TEST(PhScenePlayerTest, BeginsOnItsMoment) {
  PhScenePlayer player;
  EXPECT_EQ(player.take(State::Stopped, 0.0).action, Action::None);
  player.playAt(5.0, 0.0);
  EXPECT_EQ(player.take(State::Stopped, 4.99).action, Action::None);
  const auto step = player.take(State::Stopped, 5.01);
  EXPECT_EQ(step.action, Action::Start);
  EXPECT_NEAR(step.late, 0.01, 1e-9);
  EXPECT_EQ(player.take(State::Running, 5.02).action, Action::None);
}

TEST(PhScenePlayerTest, CountsFromItsOwnBeginning) {
  PhScenePlayer player;
  // Started by somebody else, it shows what all scenes do.
  player.started(false);
  EXPECT_DOUBLE_EQ(player.contentTime(40.0, 0.1, State::Running), 40.0);
  player.started(true);
  EXPECT_NEAR(player.contentTime(50.0, 0.1, State::Running), 0.1, 1e-9);
  EXPECT_NEAR(player.contentTime(50.5, 0.5, State::Running), 0.6, 1e-9);
  // Held, no time passes.
  EXPECT_NEAR(player.contentTime(52.0, 0.0, State::Paused), 0.6, 1e-9);
  EXPECT_NEAR(player.contentTime(52.1, 0.1, State::Running), 0.7, 1e-9);
  player.stopped();
  EXPECT_DOUBLE_EQ(player.contentTime(60.0, 0.1, State::Stopped), 60.0);
}

TEST(PhScenePlayerTest, EndsOnItsMoment) {
  PhScenePlayer player;
  player.started(true, 5.0);
  player.setSpan({.begin = 5.0, .end = 8.0});
  EXPECT_EQ(player.take(State::Running, 7.99).action, Action::None);
  EXPECT_EQ(player.take(State::Running, 8.0).action, Action::Stop);
  // Begun again at once, that is no end of the new run.
  player.started(true, 8.0);
  player.setSpan({.begin = 5.0, .end = 8.0});
  EXPECT_EQ(player.take(State::Running, 8.1).action, Action::None);
}

TEST(PhScenePlayerTest, IsHeardAsItsClipSays) {
  PhScenePlayer player;
  player.playAt(5.0, 0.0,
                {.begin = 5.0, .end = 8.0, .fadeIn = 0.5, .fadeOut = 1.0});
  EXPECT_EQ(player.take(State::Stopped, 5.0).action, Action::Start);
  player.started(true, 5.0);
  EXPECT_DOUBLE_EQ(player.sound()->fade().fadeIn, 0.5);
  EXPECT_DOUBLE_EQ(player.sound()->fade().end, 8.0);
  // Moved, as the timeline is.
  player.setSpan({.begin = 5.0, .end = 7.0});
  player.take(State::Running, 6.0);
  EXPECT_DOUBLE_EQ(player.sound()->fade().end, 7.0);
  // Silent until all of it is out, and then for whoever plays in it.
  player.stopped(7.0);
  EXPECT_GT(player.sound()->fade().open, 7.0);
  EXPECT_LT(player.sound()->fade().open, 8.0);
  // Started by hand, it is no clip's.
  player.started(false);
  EXPECT_EQ(player.sound()->fade(), PhAudioStem::Fade{});
}

// Silent before it plays, then let in, by whoever has the scenes of a show come
// and go; and nobody's fade is left on it after.
TEST(PhScenePlayerTest, IsHeardAsTheShowSays) {
  PhScenePlayer player;
  player.setFade(PhAudioStem::Fade{.end = -PhAudioStem::kNever});
  player.started(false);
  EXPECT_LT(player.sound()->fade().end, 0.0) << "through being started";
  player.setFade(PhAudioStem::Fade{.begin = 3.0, .fadeIn = 2.0});
  player.take(State::Running, 2.9);
  EXPECT_DOUBLE_EQ(player.sound()->fade().begin, 3.0);
  EXPECT_DOUBLE_EQ(player.sound()->fade().fadeIn, 2.0);
  player.setFade(std::nullopt);
  player.take(State::Running, 8.0);
  EXPECT_GT(player.sound()->fade().open, 8.0);
  EXPECT_LT(player.sound()->fade().open, 9.0);
  player.started(false);
  EXPECT_EQ(player.sound()->fade(), PhAudioStem::Fade{});
}

TEST(PhScenePlayerTest, GoesOnWhereItWasHeld) {
  PhScenePlayer player;
  player.playAt(1.0, 0.0);
  ASSERT_EQ(player.take(State::Stopped, 1.0).action, Action::Start);
  player.started(true, 1.0);
  // Told again what it does already.
  player.playAt(1.0, 0.0);
  EXPECT_EQ(player.take(State::Running, 4.0).action, Action::None);
  player.cue(3.0);
  EXPECT_FALSE(player.isCued());
  EXPECT_EQ(player.take(State::Running, 4.0).action, Action::Pause);
  EXPECT_TRUE(player.isCued());
  player.playAt(9.0, 3.0);
  EXPECT_EQ(player.take(State::Paused, 9.0).action, Action::Resume);
  // Elsewhere it cannot be put: from its beginning.
  player.playAt(9.5, 20.0);
  const auto step = player.take(State::Running, 9.5);
  EXPECT_EQ(step.action, Action::Restart);
  EXPECT_DOUBLE_EQ(step.late, 0.0);
  player.cue(0.0);
  EXPECT_EQ(player.take(State::Running, 9.6).action, Action::Stop);
}

// Under load what it shows and the mix clock part, and a pause is seen late.
TEST(PhScenePlayerTest, GoesOnWhereItsClipWasPaused) {
  PhScenePlayer player;
  player.playAt(1.0, 0.0);
  ASSERT_EQ(player.take(State::Stopped, 1.0).action, Action::Start);
  player.started(true, 1.0);
  player.contentTime(1.0, 0.0, State::Running);
  player.contentTime(9.0, 8.0, State::Running);
  player.pauseAtPosition(3.0);
  EXPECT_EQ(player.take(State::Running, 4.3).action, Action::Pause);
  EXPECT_DOUBLE_EQ(player.position(), 3.0);
  EXPECT_EQ(player.take(State::Paused, 6.0).action, Action::None);
  player.cue(3.0);
  EXPECT_EQ(player.take(State::Paused, 7.0).action, Action::None);
  player.playAt(8.0, 3.0);
  EXPECT_EQ(player.take(State::Paused, 8.0).action, Action::Resume);
  player.take(State::Running, 9.0);
  EXPECT_DOUBLE_EQ(player.position(), 4.0);
}

// A scene with nothing but a player, as its runtime puts it on the board.
class PhSceneTrackTest : public ::testing::Test {
protected:
  void SetUp() override {
    for (const auto *id : {"one", "two"})
      PhSceneBoard::publishScene(
          {.id = id, .player = id == std::string("one") ? one : two});
    PhTimeline cuts;
    auto &clips = cuts.addTrack(PhTimelineTrackKind::Scene).clips;
    clips.push_back({.start = 0.0, .duration = 5.0, .reference = "one"});
    clips.push_back({.start = 4.0, .duration = 5.0, .reference = "two"});
    timeline.setTimeline(cuts);
    timeline.setClock([this] { return clock; });
  }
  void TearDown() override {
    PhSceneBoard::forgetScene("one");
    PhSceneBoard::forgetScene("two");
  }
  Action take(PhScenePlayer &player, State state) {
    return player.take(state, clock).action;
  }
  // Plays, up to `time`.
  void playTo(double time) {
    timeline.play();
    for (int i = 0; i < 3; ++i) {
      timeline.evaluate(&scene);
      take(*one, State::Stopped);
    }
    clock = time;
  }

  double clock = 0.0;
  PhSceneComposite scene;
  PhTimelinePlayer timeline;
  std::shared_ptr<PhScenePlayer> one = std::make_shared<PhScenePlayer>();
  std::shared_ptr<PhScenePlayer> two = std::make_shared<PhScenePlayer>();
};

TEST_F(PhSceneTrackTest, EachIsStartedAheadAndStoppedAtItsEnd) {
  timeline.play();
  timeline.evaluate(&scene); // cued
  EXPECT_EQ(take(*one, State::Stopped), Action::None);
  timeline.evaluate(&scene); // and started, a little from now
  EXPECT_EQ(take(*one, State::Stopped), Action::None);
  clock = 0.06;
  EXPECT_EQ(take(*one, State::Stopped), Action::Start);
  EXPECT_EQ(take(*two, State::Stopped), Action::None);

  clock = 3.99;
  timeline.evaluate(&scene);
  EXPECT_EQ(take(*two, State::Stopped), Action::None);
  clock = 4.06;
  EXPECT_EQ(take(*two, State::Stopped), Action::Start);
  // Both, while they overlap.
  timeline.evaluate(&scene);
  EXPECT_EQ(take(*one, State::Running), Action::None);
  clock = 5.1;
  timeline.evaluate(&scene);
  EXPECT_EQ(take(*one, State::Running), Action::Stop);
  EXPECT_EQ(take(*two, State::Running), Action::None);
}

TEST_F(PhSceneTrackTest, StoppedItStopsWhatItPlayed) {
  playTo(1.0);
  timeline.evaluate(&scene);
  timeline.stop();
  EXPECT_EQ(take(*one, State::Running), Action::Stop);
}

TEST_F(PhSceneTrackTest, AtItsEndTheLastIsHeld) {
  playTo(3.99);
  timeline.evaluate(&scene);
  take(*two, State::Stopped);
  clock = 4.06;
  ASSERT_EQ(take(*two, State::Stopped), Action::Start);
  two->started(true, 4.05);
  // The end is seen late.
  clock = 9.5;
  timeline.evaluate(&scene);
  EXPECT_EQ(timeline.playbackState(), PhPlaybackState::Ended);
  timeline.evaluate(&scene);
  EXPECT_EQ(take(*two, State::Running), Action::Pause);
}

// At the tempo of the music a clip is over sooner, and paused in the middle its
// scene goes on from there.
TEST_F(PhSceneTrackTest, AtTwiceTheTempoItIsOverInHalfTheTime) {
  PhTimeline cuts = timeline.timeline();
  cuts.setTempo(60.0);
  timeline.setTimeline(cuts);
  timeline.setMusicCount([](double at) { return at * 2.0; });
  playTo(0.06);
  ASSERT_EQ(take(*one, State::Stopped), Action::Start);
  one->started(true, 0.05);
  clock = 1.0;
  timeline.evaluate(&scene);
  take(*one, State::Running);
  const auto fade = one->sound()->fade();
  EXPECT_NEAR(fade.end - fade.begin, 2.5, 1e-6);

  timeline.pause();
  EXPECT_EQ(take(*one, State::Running), Action::Pause);
  EXPECT_NEAR(one->position(), 0.95, 1e-6);
  clock = 8.0;
  timeline.play();
  for (int i = 0; i < 3; ++i) {
    timeline.evaluate(&scene);
    EXPECT_EQ(take(*one, State::Paused), Action::None);
  }
  clock = 8.06;
  timeline.evaluate(&scene);
  EXPECT_EQ(take(*one, State::Paused), Action::Resume);
}

TEST_F(PhSceneTrackTest, ATimelineOfAnotherSceneIsNoPart) {
  PhSceneComposite other;
  auto part = std::make_shared<PhTimelineLayerComponent>();
  other.rootLayer()->addComponent(part);
  PhTimeline cuts;
  cuts.addTrack(PhTimelineTrackKind::Timeline)
      .clips.push_back({.duration = 5.0, .reference = part->id()});
  timeline.setTimeline(cuts);
  timeline.play();
  timeline.evaluate(&scene);
  timeline.evaluate(&scene);
  EXPECT_EQ(part->player().playbackState(), PhPlaybackState::Stopped);
}

TEST_F(PhSceneTrackTest, AScenePlayingThisOneIsNotPlayed) {
  PhSceneBoard::publishScene({.id = "two", .plays = {scene.id()}});
  PhSceneBoard::publishScene({.id = "one", .player = one, .plays = {"two"}});
  EXPECT_TRUE(PhSceneBoard::plays("one", scene.id()));
  EXPECT_FALSE(PhSceneBoard::plays("two", "one"));
  playTo(0.1);
  EXPECT_EQ(take(*one, State::Stopped), Action::None);
}

TEST_F(PhSceneTrackTest, TheScenesItPlaysAreKnown) {
  auto component = std::make_shared<PhTimelineLayerComponent>();
  component->setTimeline(timeline.timeline());
  scene.rootLayer()
      ->addChild(std::make_unique<PhLayer>("Timeline"))
      ->addComponent(component);
  EXPECT_EQ(PhTimelinePlayer::scenesPlayedIn(scene),
            (std::vector<std::string>{"one", "two"}));
  EXPECT_DOUBLE_EQ(PhTimelinePlayer::longestIn(scene), 9.0);

  PhSceneBoard::publishScene({.id = "film", .plays = {"one"}});
  PhSceneBoard::refreshDependencies();
  const auto upstreams = PhSceneBoard::upstreamsOf("film");
  PhSceneBoard::forgetScene("film");
  ASSERT_EQ(upstreams.size(), 1u);
  EXPECT_EQ(upstreams[0].upstreamSceneId, "one");
  EXPECT_EQ(upstreams[0].kind, PhSceneDependencyKind::Timeline);
  EXPECT_EQ(upstreams[0].policy, PhSceneSyncPolicy::Latest);
}

} // namespace
