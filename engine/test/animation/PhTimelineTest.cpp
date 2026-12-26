#include <animation/PhAnimationClip.hpp>
#include <animation/PhAnimationValueAdapter.hpp>
#include <animation/PhKeyframe.hpp>
#include <animation/PhTimeline.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <animation/PhTimelineTake.hpp>
#include <core/PhTransport.hpp>
#include <core/PhTransportProvider.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphPort.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <render/PhVectorShape2d.hpp>
#include <resource/animation/PhTimelineResource.hpp>
#include <resource/media/PhMediaResource.hpp>
#include <resource/media/PhMovieResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMediaPlayerComponent3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/scene/PhTimelineMarkerNode.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

// position.x ramps from -> to over 1 second.
PhAnimationClip clipX(double from, double to) {
  PhAnimationClip clip;
  auto &track = clip.track("position", "Vector3f");
  track.ensureChannels(3);
  track.channel(0).insertKey({0.0, from, PhKeyInterp::Linear});
  track.channel(0).insertKey({1.0, to, PhKeyInterp::Linear});
  track.channel(1).insertKey({0.0, 0.0});
  track.channel(2).insertKey({0.0, 0.0});
  return clip;
}

PhAnimationClip constClip(const std::string &path, double v) {
  PhAnimationClip c;
  c.setKeyframe(path, "double", 0, PhKeyframe(0.0, v));
  return c;
}

// Scalar "path" ramps from -> to over 1 second.
PhAnimationClip rampClip(const std::string &path, double from, double to) {
  PhAnimationClip c;
  c.setKeyframe(path, "double", 0, PhKeyframe(0.0, from, PhKeyInterp::Linear));
  c.setKeyframe(path, "double", 0, PhKeyframe(1.0, to, PhKeyInterp::Linear));
  return c;
}

void addAnimClip(PhTimelineTrack &track, PhAnimationClip clip,
                 double start = 0.0, double timeScale = 1.0) {
  PhTimelineClip c;
  c.start = start;
  c.timeScale = timeScale;
  c.animation = std::move(clip);
  track.clips.push_back(std::move(c));
}

// `path` as track `track` samples it at `t`, or NaN.
double sampleP(const PhTimeline &tl, double t, const std::string &path,
               size_t track = 0) {
  for (const auto &s : tl.sampleTrack(track, t))
    if (s.path == path)
      return s.value.isBool() ? (s.value.toBool() ? 1.0 : 0.0)
                              : s.value.toReal();
  return std::numeric_limits<double>::quiet_NaN();
}

// Records what a timeline asks of a player (no decode thread / device).
struct FakeTransport : PhTransport {
  struct Start {
    double mixTime;
    double position;
  };
  bool ready = true;
  int pauseCount = 0;
  std::vector<double> cues;
  std::vector<Start> starts;
  PhPlaybackState state = PhPlaybackState::Stopped;

  void play() override { state = PhPlaybackState::Playing; }
  void pause() override {
    ++pauseCount;
    state = PhPlaybackState::Paused;
  }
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
  void cue(double position) override {
    cues.push_back(position);
    state = PhPlaybackState::Paused;
  }
  bool isCued() const override { return ready; }
  void playAt(double mixTime, double position) override {
    starts.push_back({mixTime, position});
    state = PhPlaybackState::Playing;
  }
};

PhTimelineClip conducted(const std::string &reference, double start,
                         double duration) {
  PhTimelineClip clip;
  clip.start = start;
  clip.duration = duration;
  clip.reference = reference;
  return clip;
}

} // namespace

TEST(PhTimelineTest, SequentialClipsWithinTrack) {
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  addAnimClip(track, constClip("x", 1.0), 0.0);
  addAnimClip(track, constClip("x", 2.0), 1.0);
  EXPECT_DOUBLE_EQ(tl.effectiveDuration(), 1.0);
  EXPECT_NEAR(sampleP(tl, 0.0, "x"), 1.0, 1e-6);
  EXPECT_NEAR(sampleP(tl, 1.0, "x"), 2.0, 1e-6);
}

TEST(PhTimelineTest, TimeScaleShortensFootprint) {
  PhTimeline tl;
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation),
              rampClip("x", 0.0, 10.0), 0.0, 2.0); // 2x -> 0.5s
  EXPECT_NEAR(tl.effectiveDuration(), 0.5, 1e-6);
  EXPECT_NEAR(sampleP(tl, 0.25, "x"), 5.0, 1e-6); // local 0.5 -> 5
}

TEST(PhTimelineTest, MutedTrackSamplesNothing) {
  PhTimeline tl;
  auto &muted = tl.addTrack(PhTimelineTrackKind::Animation, "A");
  addAnimClip(muted, constClip("x", 2.0));
  muted.muted = true;
  EXPECT_TRUE(tl.sampleTrack(0, 0.0).empty());
}

// Each track keeps its own paths: the same one on two tracks is two values.
TEST(PhTimelineTest, TracksSampleTheirOwnPaths) {
  PhTimeline tl;
  auto &a = tl.addTrack(PhTimelineTrackKind::Animation);
  addAnimClip(a, constClip("x", 1.0));
  addAnimClip(a, constClip("y", 9.0));
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation), constClip("x", 2.0));
  EXPECT_EQ(tl.sampleTrack(0, 0.0).size(), 2u);
  EXPECT_NEAR(sampleP(tl, 0.0, "x", 0), 1.0, 1e-6);
  EXPECT_NEAR(sampleP(tl, 0.0, "x", 1), 2.0, 1e-6);
  // Not an Animation track, or not a track at all: nothing.
  tl.addTrack(PhTimelineTrackKind::Audio);
  EXPECT_TRUE(tl.sampleTrack(2, 0.0).empty());
  EXPECT_TRUE(tl.sampleTrack(3, 0.0).empty());
}

// What a clip came to is there after it too, though it was seen last a while
// before its end, or not at all.
TEST(PhTimelinePlayerTest, AClipLeavesItsTargetAsItEnds) {
  PhScene3d scene;
  auto *target = scene.createNode("Cube");
  target->setId("cube");
  const auto x = [&] { return target->transform().position().x(); };
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  track.target = "cube";
  addAnimClip(track, clipX(0.0, 10.0), 1.0);
  addAnimClip(track, clipX(20.0, 30.0), 4.0);
  // Another for the same, listed later, that ends before the second does.
  auto &other = tl.addTrack(PhTimelineTrackKind::Animation);
  other.target = "cube";
  addAnimClip(other, clipX(50.0, 60.0), 2.5);
  tl.setDuration(10.0);
  PhTimelinePlayer p;
  p.setTimeline(tl);

  p.play();
  p.advance(1.9);
  p.evaluate(&scene);
  EXPECT_NEAR(x(), 9.0, 1e-4);
  p.advance(0.2);
  p.evaluate(&scene);
  EXPECT_NEAR(x(), 10.0, 1e-4);
  // Then it is whoever's sets it.
  target->transform().setPosition(PhVector3f(7.0f, 0.0f, 0.0f));
  p.advance(0.2);
  p.evaluate(&scene);
  EXPECT_NEAR(x(), 7.0, 1e-4);
  p.pause();

  // Put past some, before them, and back between them.
  const auto at = [&](double time) {
    p.setTime(time);
    p.evaluate(&scene);
    return x();
  };
  EXPECT_NEAR(at(9.0), 30.0, 1e-4);
  EXPECT_NEAR(at(3.8), 60.0, 1e-4);
  EXPECT_NEAR(at(2.2), 10.0, 1e-4);
  EXPECT_NEAR(at(4.5), 25.0, 1e-4) << "one is playing";
  target->transform().setPosition(PhVector3f(7.0f, 0.0f, 0.0f));
  EXPECT_NEAR(at(0.5), 7.0, 1e-4) << "before all of them";

  // Another timeline is seen for the first time where it is.
  EXPECT_NEAR(at(9.0), 30.0, 1e-4);
  auto tracks = tl.tracks();
  tracks[0].clips[1].animation = clipX(20.0, 40.0);
  tl.setTracks(tracks);
  p.setTimeline(tl);
  p.evaluate(&scene);
  EXPECT_NEAR(x(), 40.0, 1e-4);
  tracks[0].clips[1].animation.setLoop(true);
  tl.setTracks(tracks);
  p.setTimeline(tl);
  p.evaluate(&scene);
  EXPECT_NEAR(x(), 40.0, 1e-3) << "not at its beginning again";
  tracks[0].muted = true;
  tl.setTracks(tracks);
  p.setTimeline(tl);
  p.evaluate(&scene);
  EXPECT_NEAR(x(), 60.0, 1e-4);
}

// Without a clock of its own, a timeline counts what it is advanced by.
TEST(PhTimelinePlayerTest, AdvanceClampsThenLoops) {
  PhScene3d scene;
  PhTimeline tl;
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation), clipX(0.0, 10.0));
  PhTimelinePlayer p;
  p.setTimeline(tl);
  EXPECT_NEAR(p.duration(), 1.0, 1e-6);

  p.play();
  p.advance(0.5);
  p.evaluate(&scene);
  EXPECT_NEAR(p.time(), 0.5, 1e-6);
  p.advance(1.0); // past the end -> clamp + stop
  p.evaluate(&scene);
  EXPECT_NEAR(p.time(), 1.0, 1e-6);
  EXPECT_FALSE(p.isPlaying());

  p.setLoop(true);
  p.setTime(0.0);
  p.play();
  p.advance(1.5); // wraps
  p.evaluate(&scene);
  EXPECT_NEAR(p.time(), 0.5, 1e-6);
  EXPECT_TRUE(p.isPlaying());
}

TEST(PhTimelinePlayerTest, EvaluateDrivesTheTracksTarget) {
  PhScene3d scene;
  auto *target = scene.createNode("Cube");
  target->setId("cube");

  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  track.target = "cube";
  addAnimClip(track, clipX(0.0, 10.0));
  PhTimelinePlayer player;
  player.setTimeline(tl);

  player.setTime(0.5);
  player.evaluate(&scene);
  EXPECT_NEAR(target->transform().position().x(), 5.0f, 1e-4);

  player.setTime(1.0);
  player.evaluate(&scene);
  EXPECT_NEAR(target->transform().position().x(), 10.0f, 1e-4);
}

// Each track animates its own object: the same path on two of them; one
// without a target animates nothing.
TEST(PhTimelinePlayerTest, TracksDriveTheirOwnObjects) {
  PhScene3d scene;
  auto *a = scene.createNode("A");
  a->setId("a");
  auto *b = scene.createNode("B");
  b->setId("b");

  PhTimeline tl;
  auto &ta = tl.addTrack(PhTimelineTrackKind::Animation, "A");
  ta.target = "a";
  addAnimClip(ta, clipX(0.0, 10.0));
  auto &tb = tl.addTrack(PhTimelineTrackKind::Animation, "B");
  tb.target = "b";
  addAnimClip(tb, clipX(0.0, -4.0), 0.5);
  // No target: its keys go nowhere (and do not reach A or B).
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation, "None"),
              clipX(100.0, 100.0));

  PhTimelinePlayer player;
  player.setTimeline(tl);

  player.setTime(1.0);
  player.evaluate(&scene);
  EXPECT_NEAR(a->transform().position().x(), 10.0f, 1e-4);
  EXPECT_NEAR(b->transform().position().x(), -2.0f, 1e-4);

  // Muted, a track leaves its object where it is.
  auto tracks = tl.tracks();
  tracks[1].muted = true;
  tl.setTracks(tracks);
  player.setTimeline(tl);
  player.setTime(0.5);
  player.evaluate(&scene);
  EXPECT_NEAR(a->transform().position().x(), 5.0f, 1e-4);
  EXPECT_NEAR(b->transform().position().x(), -2.0f, 1e-4);
}

TEST(PhTimelineTest, RoundTripsThroughReflection) {
  PhTimeline tl;
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation, "A"),
              rampClip("x", 0.0, 10.0));
  auto &media = tl.addTrack(PhTimelineTrackKind::Media, "video");
  PhTimelineClip mc;
  mc.start = 1.0;
  mc.reference = "vid-1";
  media.clips.push_back(mc);
  tl.addTrack(PhTimelineTrackKind::Animation, "B").target = "node-7";

  auto *ti = PhTypeRegistry::getType<PhTimeline>();
  ASSERT_NE(ti, nullptr);
  PhArchive node = PhReflectionArchive::save(&tl, ti);

  PhTimeline restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, ti, node));
  ASSERT_EQ(restored.tracks().size(), 3u);
  EXPECT_EQ(restored.tracks()[0].name, "A");
  EXPECT_EQ(restored.tracks()[2].target, "node-7");
  EXPECT_EQ(restored.tracks()[1].kind, PhTimelineTrackKind::Media);
  ASSERT_EQ(restored.tracks()[1].clips.size(), 1u);
  EXPECT_EQ(restored.tracks()[1].clips[0].reference, "vid-1");
  EXPECT_NEAR(sampleP(restored, 0.5, "x"), 5.0, 1e-6);
}

TEST(PhTimelineResourceTest, RegisteredAndHoldsTimeline) {
  EXPECT_NE(PhTypeRegistry::getType<PhTimelineResource>(), nullptr);

  PhTimelineResource res;
  PhTimeline tl;
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation),
              rampClip("x", 0.0, 10.0));
  res.setTimeline(tl);
  EXPECT_NEAR(res.duration(), 1.0, 1e-6);
  ASSERT_EQ(res.timeline()->tracks().size(), 1u);
  EXPECT_NEAR(sampleP(*res.timeline(), 0.5, "x"), 5.0, 1e-6);
}

TEST(PhTimelineComponent3dTest, PlaysAndDrivesTheTracksTarget) {
  EXPECT_NE(PhTypeRegistry::getType<PhTimelineComponent3d>(), nullptr);

  PhScene3d scene;
  auto *target = scene.createNode("Cube");
  target->setId("cube");
  auto *host = scene.createNode("TL");
  auto *comp = static_cast<PhTimelineComponent3d *>(
      host->createComponent("TimelineComponent3d"));
  ASSERT_NE(comp, nullptr);

  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  track.target = "cube";
  addAnimClip(track, clipX(0.0, 10.0));
  comp->setTimeline(tl);

  comp->setTime(0.5);
  comp->evaluateNow();
  EXPECT_NEAR(target->transform().position().x(), 5.0f, 1e-4);

  comp->setTime(1.0);
  comp->evaluateNow();
  EXPECT_NEAR(target->transform().position().x(), 10.0f, 1e-4);
}

TEST(PhTimelinePlayerTest, ActivationTogglesObjectOverRange) {
  PhScene3d scene;
  auto *target = scene.createNode("Cube");
  target->setId("cube");
  target->setActive(true);

  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Activation, "act");
  PhTimelineClip c;
  c.start = 0.5;
  c.duration = 0.5; // active over [0.5, 1.0]
  c.reference = "cube";
  track.clips.push_back(c);

  PhTimelinePlayer p;
  p.setTimeline(tl);

  p.setTime(0.0);
  p.evaluate(&scene);
  EXPECT_FALSE(target->isActive()); // before the clip

  p.setTime(0.75);
  p.evaluate(&scene);
  EXPECT_TRUE(target->isActive()); // inside the clip

  p.setTime(1.5);
  p.evaluate(&scene);
  EXPECT_FALSE(target->isActive()); // after the clip
}

// play() cues every player the playhead is over, waits until they are ready,
// and then starts them all on one moment of the clock -- not each in the frame
// it happened to be noticed.
TEST(PhTimelinePlayerTest, PlayCuesThenStartsEveryClipOnOneMoment) {
  PhScene3d scene;
  PhTimeline tl;
  tl.addTrack(PhTimelineTrackKind::Media)
      .clips.push_back(conducted("video", 0.0, 2.0));
  tl.addTrack(PhTimelineTrackKind::Audio)
      .clips.push_back(conducted("sound", 0.0, 2.0));

  FakeTransport video, sound;
  sound.ready = false; // still filling up
  double clock = 10.0;
  PhTimelinePlayer p;
  p.setTimeline(tl);
  p.setClock([&] { return clock; });
  p.setTransport("video", &video);
  p.setTransport("sound", &sound);

  p.play();
  p.evaluate(&scene);
  EXPECT_EQ(video.cues, std::vector<double>{0.0});
  EXPECT_EQ(sound.cues, std::vector<double>{0.0});
  EXPECT_TRUE(video.starts.empty()) << "waits for the one not ready";
  EXPECT_TRUE(p.isPlaying()) << "but is on its way";

  clock = 10.2;
  sound.ready = true;
  p.evaluate(&scene);
  ASSERT_EQ(video.starts.size(), 1u);
  ASSERT_EQ(sound.starts.size(), 1u);
  EXPECT_EQ(video.starts[0].mixTime, sound.starts[0].mixTime);
  EXPECT_GT(video.starts[0].mixTime, clock) << "a moment still to come";
  EXPECT_EQ(video.starts[0].position, 0.0);
}

// A clip further along is handed its start before it is due, on the same
// clock the timeline counts -- so it lands exactly where it was placed.
TEST(PhTimelinePlayerTest, AClipAheadIsHandedItsMomentBeforeItIsDue) {
  PhScene3d scene;
  PhTimeline tl;
  tl.addTrack(PhTimelineTrackKind::Audio)
      .clips.push_back(conducted("sound", 1.0, 1.0));
  FakeTransport sound;
  double clock = 0.0;
  PhTimelinePlayer p;
  p.setTimeline(tl);
  p.setClock([&] { return clock; });
  p.setTransport("sound", &sound);

  p.play();
  p.evaluate(&scene);
  EXPECT_EQ(sound.cues, std::vector<double>{0.0}) << "cued ahead of its clip";
  EXPECT_TRUE(sound.starts.empty());

  clock = 0.5;
  p.evaluate(&scene);
  EXPECT_TRUE(sound.starts.empty()) << "not yet";

  clock = 0.98;
  p.evaluate(&scene);
  ASSERT_EQ(sound.starts.size(), 1u);
  // Started at clock 0.05 (the lead), so timeline 1.0 is clock 1.05.
  EXPECT_NEAR(sound.starts[0].mixTime, 1.05, 1e-9);
  EXPECT_EQ(sound.starts[0].position, 0.0);
}

// A looping timeline hands a clip its start again in the next pass.
TEST(PhTimelinePlayerTest, ALoopHandsClipsTheirNextStart) {
  PhScene3d scene;
  PhTimeline tl;
  tl.setDuration(2.0);
  tl.addTrack(PhTimelineTrackKind::Audio)
      .clips.push_back(conducted("sound", 0.0, 1.0));
  FakeTransport sound;
  double clock = 0.0;
  PhTimelinePlayer p;
  p.setTimeline(tl);
  p.setLoop(true);
  p.setClock([&] { return clock; });
  p.setTransport("sound", &sound);

  p.play();
  p.evaluate(&scene);
  ASSERT_EQ(sound.starts.size(), 1u);

  clock = 2.0;
  p.evaluate(&scene);
  ASSERT_EQ(sound.starts.size(), 2u);
  EXPECT_NEAR(sound.starts[1].mixTime, sound.starts[0].mixTime + 2.0, 1e-9);
}

// A player whose clip is over is paused; the others play on.
TEST(PhTimelinePlayerTest, APlayerIsPausedWhenItsClipEnds) {
  PhScene3d scene;
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Audio);
  track.clips.push_back(conducted("short", 0.0, 1.0));
  track.clips.push_back(conducted("long", 0.0, 3.0));
  FakeTransport shortOne, longOne;
  double clock = 0.0;
  PhTimelinePlayer p;
  p.setTimeline(tl);
  p.setClock([&] { return clock; });
  p.setTransport("short", &shortOne);
  p.setTransport("long", &longOne);

  p.play();
  p.evaluate(&scene);
  clock = 0.6;
  p.evaluate(&scene);
  EXPECT_EQ(shortOne.state, PhPlaybackState::Playing);

  clock = 1.2;
  p.evaluate(&scene);
  EXPECT_EQ(shortOne.state, PhPlaybackState::Paused);
  EXPECT_EQ(longOne.state, PhPlaybackState::Playing);
}

// A timeline that is not playing keeps its players cued where the playhead
// is, so that starting has nothing to wait for -- and scrubbing shows the
// right moment of each.
TEST(PhTimelinePlayerTest, AStoppedTimelineKeepsItsPlayersCuedWhereItIs) {
  PhScene3d scene;
  PhTimeline tl;
  tl.addTrack(PhTimelineTrackKind::Media)
      .clips.push_back(conducted("video", 1.0, 2.0));
  FakeTransport video;
  PhTimelinePlayer p;
  p.setTimeline(tl);
  p.setTransport("video", &video);

  p.setTime(2.0);
  p.evaluate(&scene);
  EXPECT_EQ(video.cues, std::vector<double>{1.0});
  p.evaluate(&scene);
  EXPECT_EQ(video.cues.size(), 1u) << "once per place, not once per frame";

  p.setTime(2.5);
  p.evaluate(&scene);
  EXPECT_EQ(video.cues.back(), 1.5);
}

TEST(PhTimelineComponent3dTest, ConductsPlacedMediaTransport) {
  PhScene3d scene;
  auto *videoNode = scene.createNode("Video");
  videoNode->setId("vid");
  auto *media = static_cast<PhMediaPlayerComponent3d *>(
      videoNode->createComponent("MediaPlayerComponent3d"));
  ASSERT_NE(media, nullptr);
  // Nothing to play yet, so nothing to position: a component with no source
  // offers no transport, the same answer a camera or a stream gives.
  EXPECT_EQ(media->transport(), nullptr);

  // A movie has a playhead whether or not the file opens, and the playhead is
  // what a timeline conducts -- no decoding is involved in this test.
  auto movie = std::make_shared<PhMovieResource>();
  movie->setSourcePath("conducted-by-a-timeline.mp4");
  media->setSource(std::static_pointer_cast<PhResource>(movie));
  media->loadNode();
  ASSERT_NE(media->transport(), nullptr);
  EXPECT_EQ(media->transport()->playbackState(), PhPlaybackState::Stopped);

  auto *host = scene.createNode("TL");
  auto *comp = static_cast<PhTimelineComponent3d *>(
      host->createComponent("TimelineComponent3d"));
  ASSERT_NE(comp, nullptr);

  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Media, "video");
  PhTimelineClip c;
  c.start = 0.0;
  c.duration = 2.0; // covers [0, 2]
  c.reference = "vid";
  track.clips.push_back(c);
  comp->setTimeline(tl);

  comp->setTime(1.0);
  comp->evaluateNow();
  // The timeline found the placed media component and cued it there.
  EXPECT_EQ(media->transport()->playbackState(), PhPlaybackState::Paused);
}

// ── Chasing an outside clock ───────────────────────────────────────────────

// The code says where the timeline is: started there, left alone while they
// agree, put back where the code is when it jumps, parked when it stops.
TEST(PhTimelinePlayerTest, AChasingTimelineGoesWhereTheCodeIs) {
  PhScene3d scene;
  PhTimeline tl;
  tl.addTrack(PhTimelineTrackKind::Media)
      .clips.push_back(conducted("video", 0.0, 60.0));
  FakeTransport video;
  double clock = 10.0;
  PhTimelinePlayer::Chase code{5.0, 10.0, 1.0, true};
  PhTimelinePlayer p;
  p.setTimeline(tl);
  p.setClock([&] { return clock; });
  p.setTransport("video", &video);
  p.setChase([&] { return std::optional(code); }, 0.1);

  p.evaluate(&scene);
  ASSERT_EQ(video.starts.size(), 1u);
  EXPECT_NEAR(video.starts[0].mixTime, 10.05, 1e-9);
  EXPECT_NEAR(video.starts[0].position, 5.05, 1e-9);
  EXPECT_EQ(p.chaseStatus(), "Following the code.");

  // Running together: nothing to do.
  clock = 11.0;
  p.evaluate(&scene);
  EXPECT_EQ(video.starts.size(), 1u);
  EXPECT_NEAR(p.time(), 6.0, 1e-9);

  // A drift within the tolerance is let be; past it, a locate.
  code = {6.05, 11.0, 1.0, true};
  p.evaluate(&scene);
  EXPECT_EQ(video.starts.size(), 1u);
  code = {20.0, 11.0, 1.0, true};
  p.evaluate(&scene);
  ASSERT_EQ(video.starts.size(), 2u);
  EXPECT_NEAR(video.starts[1].mixTime, 11.05, 1e-9);
  EXPECT_NEAR(video.starts[1].position, 20.05, 1e-9);

  // Stopped: parked where the code is, the player cued there.
  clock = 12.0;
  code = {20.5, 12.0, 0.0, false};
  p.evaluate(&scene);
  EXPECT_FALSE(p.isPlaying());
  EXPECT_NEAR(p.time(), 20.5, 1e-9);
  EXPECT_NEAR(video.cues.back(), 20.5, 1e-9);
  EXPECT_EQ(p.chaseStatus(), "Parked where the code stopped.");
}

// A code before the timeline's beginning: it waits, then starts on the moment
// the code gets there rather than at the next look.
TEST(PhTimelinePlayerTest, AChasingTimelineStartsWhenTheCodeReachesIt) {
  PhScene3d scene;
  PhTimeline tl;
  tl.addTrack(PhTimelineTrackKind::Audio)
      .clips.push_back(conducted("sound", 0.0, 10.0));
  FakeTransport sound;
  double clock = 0.0;
  PhTimelinePlayer p;
  p.setTimeline(tl);
  p.setClock([&] { return clock; });
  p.setTransport("sound", &sound);
  p.setChase([&] {
    return std::optional(
        PhTimelinePlayer::Chase{clock - 1.0, clock, 1.0, true});
  });

  p.evaluate(&scene);
  EXPECT_TRUE(sound.starts.empty());
  EXPECT_EQ(p.chaseStatus(), "Waiting for the code to reach the start.");
  clock = 0.95;
  p.evaluate(&scene);
  ASSERT_EQ(sound.starts.size(), 1u);
  EXPECT_NEAR(sound.starts[0].mixTime, 1.0, 1e-9);
  EXPECT_NEAR(sound.starts[0].position, 0.0, 1e-9);
}

TEST(PhTimelinePlayerTest, NoCodeLeavesTheTimelineWhereItIs) {
  PhScene3d scene;
  PhTimelinePlayer p;
  double clock = 0.0;
  p.setClock([&] { return clock; });
  p.setChase([] { return std::optional<PhTimelinePlayer::Chase>(); });
  p.evaluate(&scene);
  EXPECT_FALSE(p.isPlaying());
  EXPECT_EQ(p.chaseStatus(), "Waiting for the code.");
}

// ── Following itself elsewhere ─────────────────────────────────────────────

class PhTimelineLeadTest : public ::testing::Test {
protected:
  struct NudgedTransport : FakeTransport {
    double nudged = 0.0;
    void nudge(double seconds) override { nudged += seconds; }
  };

  void begin(PhTimeline timeline) {
    player.setTimeline(std::move(timeline));
    player.setClock([this] { return clock; });
    player.setTransport("video", &video);
    player.setLead([this] { return lead; });
  }
  void look(double at) {
    clock = at;
    player.evaluate(&scene);
  }
  static PhTimeline withVideo() {
    PhTimeline tl;
    tl.addTrack(PhTimelineTrackKind::Media)
        .clips.push_back(conducted("video", 0.0, 60.0));
    return tl;
  }

  PhScene3d scene;
  NudgedTransport video;
  double clock = 10.0;
  std::optional<PhTimelinePlayer::Lead> lead;
  PhTimelinePlayer player;
};

TEST_F(PhTimelineLeadTest, ItIsWhereTheOtherIs) {
  begin(withVideo());
  // Ready there, for when it plays.
  lead = {PhPlaybackState::Paused, 5.0, 10.0, 1.0, false};
  look(10.0);
  EXPECT_FALSE(player.isPlaying());
  EXPECT_NEAR(player.time(), 5.0, 1e-9);
  ASSERT_EQ(video.cues.size(), 1u);
  EXPECT_NEAR(video.cues[0], 5.0, 1e-9);

  lead = {PhPlaybackState::Playing, 5.0, 10.0, 1.0, false};
  look(10.0);
  ASSERT_EQ(video.starts.size(), 1u);
  EXPECT_NEAR(video.starts[0].position - video.starts[0].mixTime, -5.0, 1e-9);
  look(12.0);
  EXPECT_NEAR(player.time(), 7.0, 1e-9);
  EXPECT_EQ(video.starts.size(), 1u) << "left alone while they agree";

  // Taken elsewhere.
  lead = {PhPlaybackState::Playing, 40.0, 12.0, 1.0, false};
  look(12.0);
  ASSERT_EQ(video.starts.size(), 2u);
  EXPECT_NEAR(video.starts[1].position - video.starts[1].mixTime, 28.0, 1e-9);

  lead = {PhPlaybackState::Stopped, 0.0, 12.5, 1.0, false};
  look(12.5);
  EXPECT_EQ(player.playbackState(), PhPlaybackState::Stopped);
  EXPECT_NEAR(player.time(), 0.0, 1e-9);
}

TEST_F(PhTimelineLeadTest, OneToldBeforeItBeginsStartsOnThatMoment) {
  begin(withVideo());
  lead = {PhPlaybackState::Playing, -0.08, 10.0, 1.0, false};
  look(10.0);
  ASSERT_EQ(video.starts.size(), 1u);
  EXPECT_NEAR(video.starts[0].mixTime, 10.08, 1e-9);
  EXPECT_NEAR(video.starts[0].position, 0.0, 1e-9);
}

TEST_F(PhTimelineLeadTest, WhatDriftsIsMadeUpForWithoutABreak) {
  begin(withVideo());
  // The other's clock is a thousandth faster, and what is heard of it wavers.
  const auto there = [](double at) { return (at - 10.0) * 1.001; };
  double worst = 0.0;
  for (int i = 0; i < 60 * 40; ++i) {
    const double at = 10.0 + i / 60.0;
    lead = {PhPlaybackState::Playing, there(at) + (i % 3 - 1) * 0.004, at, 1.0,
            false};
    look(at);
    if (i > 60)
      worst = std::max(worst, std::abs(player.time() - there(at)));
  }
  EXPECT_LT(worst, 0.005);
  EXPECT_EQ(video.starts.size(), 1u);
  EXPECT_NEAR(video.nudged, 0.04, 0.005) << "and its players with it";
}

TEST_F(PhTimelineLeadTest, MarkersTakeItElsewhereOnlyOverThere) {
  PhTimeline tl;
  tl.setDuration(10.0);
  auto hold = conducted("Hold", 1.0, 0.0);
  hold.action = PhTimelineMarkerAction::Pause;
  tl.addTrack(PhTimelineTrackKind::Marker).clips.push_back(hold);
  begin(tl);
  lead = {PhPlaybackState::Playing, 0.0, 10.0, 1.0, false};
  look(10.0);
  look(11.5);
  EXPECT_TRUE(player.isPlaying());
  EXPECT_NEAR(player.time(), 1.5, 1e-9);
  EXPECT_EQ(player.lastMarker(), "Hold") << "played through all the same";

  // The other is gone: it goes on, and its markers are its own again.
  lead.reset();
  look(12.0);
  EXPECT_TRUE(player.isPlaying());
  EXPECT_NEAR(player.time(), 2.0, 1e-9);
  player.seek(0.5);
  look(12.0);
  look(14.0);
  EXPECT_FALSE(player.isPlaying());
  EXPECT_NEAR(player.time(), 1.0, 1e-9);
}

TEST_F(PhTimelineLeadTest, RoundALoopTheyStayTogether) {
  PhTimeline tl;
  tl.setDuration(4.0);
  begin(tl);
  // Never wound back by whoever follows it.
  for (int i = 0; i <= 600; ++i) {
    const double at = 10.0 + i / 60.0;
    lead = {PhPlaybackState::Playing, std::fmod(at - 10.0, 4.0), at, 1.0, true};
    look(at);
    ASSERT_NEAR(std::remainder(player.time() - (at - 10.0), 4.0), 0.0, 1e-6)
        << at;
  }
  EXPECT_TRUE(player.loop());
  // Told as it goes on, not as a jump each time round.
  EXPECT_NEAR(player.leads().time, 10.0, 1e-6);
}

TEST_F(PhTimelineLeadTest, ItsEndIsTheEndOfBoth) {
  PhTimeline tl;
  tl.setDuration(2.0);
  begin(tl);
  lead = {PhPlaybackState::Playing, 0.0, 10.0, 1.0, false};
  look(10.0);
  look(11.98);
  lead = {PhPlaybackState::Ended, 2.0, 11.98, 1.0, false};
  look(11.985);
  EXPECT_TRUE(player.isPlaying()) << "a moment short of it";
  look(12.01);
  EXPECT_EQ(player.playbackState(), PhPlaybackState::Ended);
  look(12.5);
  EXPECT_EQ(player.playbackState(), PhPlaybackState::Ended);
}

// ── Markers ────────────────────────────────────────────────────────────────

TEST(PhTimelinePlayerTest, MarkersFireWhenPlayedThroughNotWhenSkipped) {
  PhScene3d scene;
  PhTimeline tl;
  tl.setDuration(4.0);
  auto &markers = tl.addTrack(PhTimelineTrackKind::Marker);
  markers.clips.push_back(conducted("Start", 0.0, 0.0));
  markers.clips.push_back(conducted("Doors", 1.0, 0.0));
  markers.clips.push_back(conducted("Bow", 3.0, 0.0));
  double clock = 0.0;
  PhTimelinePlayer p;
  p.setTimeline(tl);
  p.setClock([&] { return clock; });
  std::vector<std::string> heard;
  p.setMarkerListener(
      [&](const PhTimelinePlayer::Marker &m) { heard.push_back(m.name); });

  p.play();
  p.evaluate(&scene);
  EXPECT_EQ(heard, std::vector<std::string>{"Start"}) << "the one it starts on";
  for (clock = 0.0; clock < 1.5; clock += 0.1)
    p.evaluate(&scene);
  EXPECT_EQ(heard, (std::vector<std::string>{"Start", "Doors"}));

  // Put past "Bow": not played through.
  p.seek(3.5);
  p.evaluate(&scene);
  clock += 0.3;
  p.evaluate(&scene);
  EXPECT_EQ(heard.size(), 2u);

  // Looping, they come round again.
  p.setLoop(true);
  clock += 1.0;
  p.evaluate(&scene);
  EXPECT_EQ(heard.back(), "Start");
  const auto log = p.markersSince(1);
  ASSERT_GE(log.size(), 2u);
  EXPECT_EQ(log.front().name, "Doors");
  EXPECT_EQ(p.markerSequence(), log.back().sequence);
}

namespace {

PhTimelineClip turning(const std::string &name, double start,
                       PhTimelineMarkerAction action,
                       const std::string &jumpTo = {}) {
  PhTimelineClip clip = conducted(name, start, 0.0);
  clip.action = action;
  clip.jumpTo = jumpTo;
  return clip;
}

// A timeline on a clock that is stepped by hand, and what its markers said:
// "Doors", and "-Doors" as a range ends.
class PhTimelineMarkerTest : public ::testing::Test {
protected:
  void begin(const PhTimeline &timeline) {
    player.setTimeline(timeline);
    player.setClock([this] { return clock; });
    player.setMarkerListener([this](const PhTimelinePlayer::Marker &marker) {
      heard.push_back((marker.ends ? "-" : "") + marker.name);
    });
    player.play();
    player.evaluate(&scene);
  }
  void look(double at) {
    clock = at;
    player.evaluate(&scene);
  }
  using Names = std::vector<std::string>;
  Names said() { return std::exchange(heard, {}); }

  PhScene3d scene;
  PhTimelinePlayer player;
  double clock = 0.0;
  Names heard;
};

} // namespace

TEST_F(PhTimelineMarkerTest, OneMayStopItUntilItIsPlayedOn) {
  PhTimeline tl;
  tl.setDuration(10.0);
  auto &track = tl.addTrack(PhTimelineTrackKind::Marker);
  track.clips.push_back(turning("Hold", 1.0, PhTimelineMarkerAction::Pause));
  track.clips.push_back(conducted("After", 1.02, 0.0));
  auto &sound = tl.addTrack(PhTimelineTrackKind::Audio);
  sound.clips.push_back(conducted("before", 0.0, 1.0));
  sound.clips.push_back(conducted("next", 1.0, 5.0));
  FakeTransport before, next;
  player.setTransport("before", &before);
  player.setTransport("next", &next);
  begin(tl);
  look(0.1); // past the lead
  const double began = clock - player.time();

  look(began + 0.97);
  EXPECT_TRUE(player.isPlaying());
  EXPECT_TRUE(next.starts.empty()) << "it would sound while it is stopped";
  look(began + 1.05);
  EXPECT_EQ(player.playbackState(), PhPlaybackState::Paused);
  EXPECT_DOUBLE_EQ(player.time(), 1.0) << "on it, not where the look came";
  EXPECT_EQ(said(), Names{"Hold"}) << "and nothing that comes after";
  EXPECT_EQ(before.state, PhPlaybackState::Paused);
  EXPECT_TRUE(next.starts.empty());
  look(began + 5.0);
  EXPECT_DOUBLE_EQ(player.time(), 1.0);
  EXPECT_EQ(next.cues.back(), 0.0) << "ready for it to go on";

  player.play();
  look(began + 5.01);
  ASSERT_EQ(next.starts.size(), 1u);
  look(began + 5.5);
  EXPECT_TRUE(player.isPlaying());
  EXPECT_GT(player.time(), 1.3);
  EXPECT_EQ(said(), Names{"After"}) << "the one it stopped at has been";

  // Started on it, it is heard but does not stop what was just started.
  player.seek(1.0);
  look(began + 6.0);
  look(began + 6.5);
  EXPECT_TRUE(player.isPlaying());
  EXPECT_EQ(said(), (Names{"Hold", "After"}));
}

TEST_F(PhTimelineMarkerTest, OneMayGoOnFromAnother) {
  PhTimeline tl;
  tl.setDuration(10.0);
  auto &track = tl.addTrack(PhTimelineTrackKind::Marker);
  track.clips.push_back(conducted("Again", 1.0, 0.0));
  track.clips.push_back(
      turning("Back", 2.0, PhTimelineMarkerAction::Jump, "Again"));
  auto &sound = tl.addTrack(PhTimelineTrackKind::Audio);
  sound.clips.push_back(conducted("whole", 0.0, 10.0));
  sound.clips.push_back(conducted("middle", 1.0, 0.5));
  sound.clips.push_back(conducted("late", 1.8, 0.2));
  sound.clips.push_back(conducted("never", 2.0, 1.0));
  FakeTransport whole, middle, late, never;
  player.setTransport("whole", &whole);
  player.setTransport("middle", &middle);
  player.setTransport("late", &late);
  player.setTransport("never", &never);
  begin(tl);
  look(0.1);
  const double began = clock - player.time();
  for (double t = 0.2; t < 1.95; t += 0.05)
    look(began + t);
  EXPECT_EQ(said(), Names{"Again"});
  const size_t cues = middle.cues.size();
  EXPECT_GT(cues, 1u);
  EXPECT_EQ(middle.cues.back(), 0.0) << "ready again before it goes back";
  EXPECT_EQ(late.state, PhPlaybackState::Playing);

  look(began + 2.03);
  EXPECT_NEAR(player.time(), 1.03, 1e-9) << "not a moment lost";
  EXPECT_EQ(said(), (Names{"Back", "Again"}));
  EXPECT_NEAR(whole.starts.back().mixTime, began + 2.0, 1e-9);
  EXPECT_NEAR(whole.starts.back().position, 1.0, 1e-9);
  EXPECT_NEAR(middle.starts.back().mixTime, began + 2.0, 1e-9);
  EXPECT_EQ(late.state, PhPlaybackState::Paused);
  EXPECT_TRUE(never.starts.empty()) << "it never gets there";

  // Round and round, also when nobody looked for a while.
  look(began + 5.5);
  EXPECT_NEAR(player.time(), 1.5, 1e-9);
  EXPECT_EQ(said(), (Names{"Back", "Again", "Back", "Again", "Back", "Again"}));

  // To one that is not there it does not go.
  PhTimeline other = tl;
  auto tracks = other.tracks();
  tracks[0].clips[1].jumpTo = "Gone";
  other.setTracks(tracks);
  player.setTimeline(other);
  look(began + 6.5);
  EXPECT_NEAR(player.time(), 2.5, 1e-9);
}

TEST_F(PhTimelineMarkerTest, OneThatJumpsToItselfOrAtOnceEnds) {
  PhTimeline tl;
  tl.setDuration(10.0);
  auto &track = tl.addTrack(PhTimelineTrackKind::Marker);
  track.clips.push_back(
      turning("Self", 1.0, PhTimelineMarkerAction::Jump, "Self"));
  track.clips.push_back(conducted("Near", 3.0, 0.0));
  track.clips.push_back(
      turning("Tiny", 3.0001, PhTimelineMarkerAction::Jump, "Near"));
  begin(tl);
  look(0.1);
  const double began = clock - player.time();
  look(began + 1.5);
  EXPECT_NEAR(player.time(), 1.5, 1e-9) << "back where it is, and on";
  EXPECT_EQ(said(), (Names{"Self", "Self"}));
  look(began + 4.0);
  EXPECT_TRUE(player.isPlaying());
  EXPECT_NEAR(player.time(), 3.0, 0.001);
  EXPECT_LT(said().size(), 100u);
}

TEST_F(PhTimelineMarkerTest, ThoseOfAMutedTrackAndACodeTurnNothing) {
  PhTimeline tl;
  tl.setDuration(10.0);
  auto &track = tl.addTrack(PhTimelineTrackKind::Marker);
  track.clips.push_back(turning("Hold", 1.0, PhTimelineMarkerAction::Pause));
  track.muted = true;
  begin(tl);
  look(2.0);
  EXPECT_TRUE(player.isPlaying());
  EXPECT_TRUE(said().empty());

  player.stop();
  auto tracks = tl.tracks();
  tracks[0].muted = false;
  tl.setTracks(tracks);
  player.setTimeline(tl);
  player.setChase([this] {
    return std::optional(
        PhTimelinePlayer::Chase{clock - 10.0, clock, 1.0, true});
  });
  look(10.0);
  look(10.5);
  look(11.5);
  EXPECT_TRUE(player.isPlaying()) << "the code goes on";
  EXPECT_NEAR(player.time(), 1.5, 0.1);
  EXPECT_EQ(said(), Names{"Hold"});
}

TEST_F(PhTimelineMarkerTest, OneWithALengthIsInOrNot) {
  PhTimeline tl;
  tl.setDuration(10.0);
  auto &track = tl.addTrack(PhTimelineTrackKind::Marker);
  track.clips.push_back(conducted("Verse", 1.0, 1.0));
  track.clips.push_back(conducted("Chorus", 2.0, 1.0));
  track.clips.push_back(conducted("Blink", 4.0, 0.001));
  track.clips.push_back(conducted("Coda", 9.0, 5.0));
  begin(tl);
  look(0.5);
  EXPECT_TRUE(player.markersInside().empty());
  look(1.5);
  EXPECT_EQ(said(), Names{"Verse"});
  EXPECT_EQ(player.markersInside(), Names{"Verse"});
  look(2.5);
  EXPECT_EQ(said(), (Names{"-Verse", "Chorus"}));

  // It holds while it is paused, and ends when the playhead is taken out.
  player.pause();
  look(3.0);
  EXPECT_TRUE(said().empty());
  EXPECT_EQ(player.markersInside(), Names{"Chorus"});
  player.seek(1.5);
  look(3.1);
  EXPECT_EQ(said(), Names{"-Chorus"}) << "looked at, the other is not played";
  player.play();
  look(3.2);
  look(3.4);
  EXPECT_EQ(said(), Names{"Verse"}) << "played into from the middle";
  player.seek(3.9);
  look(3.5);
  look(4.0);
  EXPECT_EQ(said(), (Names{"-Verse", "Blink", "-Blink"}))
      << "one shorter than a look is not missed";
  player.seek(9.5);
  look(4.1);
  look(4.3);
  EXPECT_EQ(said(), Names{"Coda"});
  look(6.0);
  EXPECT_EQ(player.playbackState(), PhPlaybackState::Ended);
  EXPECT_EQ(said(), Names{"-Coda"}) << "with the timeline";
  look(7.0);
  EXPECT_TRUE(said().empty());

  player.stop();
  player.seek(1.2);
  player.play();
  look(7.1);
  look(7.3);
  player.stop();
  EXPECT_EQ(said(), (Names{"Verse", "-Verse"})) << "nobody may look after it";
  look(7.4);
  EXPECT_TRUE(said().empty());
}

// Counted by passes while it looped, what lies ahead has to be found again.
TEST_F(PhTimelineMarkerTest, WhatLiesAheadIsStillThereOnceItLoopsNoMore) {
  PhTimeline tl;
  tl.setDuration(2.0);
  tl.addTrack(PhTimelineTrackKind::Marker)
      .clips.push_back(conducted("Late", 1.5, 0.0));
  tl.addTrack(PhTimelineTrackKind::Audio)
      .clips.push_back(conducted("sound", 1.0, 0.5));
  FakeTransport sound;
  player.setTransport("sound", &sound);
  player.setLoop(true);
  begin(tl);
  for (double t = 0.0; t < 6.5; t += 0.05)
    look(t);
  EXPECT_EQ(said(), (Names{"Late", "Late", "Late"}));
  const size_t starts = sound.starts.size();
  player.setLoop(false);
  for (double t = 6.5; t < 7.8; t += 0.05)
    look(t);
  EXPECT_EQ(said(), Names{"Late"});
  EXPECT_EQ(sound.starts.size(), starts + 1);
}

namespace {
// A graph node that is a timeline.
class HeldTimeline : public PhGraphNode, public PhTransportProvider {
public:
  HeldTimeline() { setName("Held"); }
  void process() override {}
  PhTransport *transport() override { return &player; }

  PhTimelinePlayer player;
};
} // namespace

TEST_F(PhTimelineMarkerTest, AGraphHearsOneBeginAndEnd) {
  PhTimeline tl;
  tl.setDuration(10.0);
  auto &track = tl.addTrack(PhTimelineTrackKind::Marker);
  track.clips.push_back(conducted("Verse", 1.0, 1.0));
  track.clips.push_back(conducted("Other", 1.0, 5.0));
  PhGraphScene graph;
  auto held = std::make_shared<HeldTimeline>();
  auto node = std::make_shared<PhTimelineMarkerNode>();
  node->setTargetId(held->id());
  node->setMarkerName("Verse");
  graph.graph().addNode(held);
  graph.graph().addNode(node);
  held->player.setTimeline(tl);
  held->player.setClock([this] { return clock; });
  held->player.play();
  const auto at = [&](double time) {
    clock = time;
    held->player.evaluate(&scene);
    graph.update(1.0 / 60.0);
  };
  const auto pulses = [&](const char *pin) {
    return node->findOutput(pin)->revision();
  };
  const auto inside = [&] {
    return node->findOutput("inside")->value().toBool();
  };
  graph.start();
  at(0.0);
  at(0.5);
  const auto fired = pulses("fired");
  const auto ended = pulses("ended");
  EXPECT_FALSE(inside());
  at(1.5);
  EXPECT_TRUE(inside());
  EXPECT_NE(pulses("fired"), fired);
  EXPECT_EQ(pulses("ended"), ended);
  at(2.5);
  EXPECT_FALSE(inside()) << "the other one is not meant";
  EXPECT_NE(pulses("ended"), ended);
  graph.stop();
}

TEST(PhTimelineTest, ItKeepsTheMusicItIsArrangedTo) {
  PhTimeline tl;
  auto *type = PhTypeRegistry::getType<PhTimeline>();
  EXPECT_EQ(tl.tempo(), 0.0) << "to none";
  tl.setTempo(128.0);
  tl.setBeatsPerBar(6);
  tl.setBeatUnit(8);
  tl.setFirstBar(0.75);
  const PhArchive file = PhReflectionArchive::save(&tl, type);
  PhTimeline read;
  ASSERT_TRUE(PhReflectionArchive::load(&read, type, file));
  EXPECT_EQ(read.tempo(), 128.0);
  EXPECT_EQ(read.beatsPerBar(), 6);
  EXPECT_EQ(read.beatUnit(), 8);
  EXPECT_EQ(read.firstBar(), 0.75);

  // Held to what can be ruled.
  tl.setTempo(1e9);
  EXPECT_EQ(tl.tempo(), 999.0);
  tl.setTempo(0.001);
  EXPECT_EQ(tl.tempo(), 1.0);
  tl.setTempo(std::numeric_limits<double>::quiet_NaN());
  EXPECT_EQ(tl.tempo(), 1.0);
  tl.setTempo(-5.0);
  EXPECT_EQ(tl.tempo(), 0.0);
  tl.setBeatsPerBar(0);
  tl.setBeatUnit(-4);
  tl.setFirstBar(-1.0);
  EXPECT_EQ(tl.beatsPerBar(), 1);
  EXPECT_EQ(tl.beatUnit(), 1);
  EXPECT_EQ(tl.firstBar(), 0.0);
}

TEST(PhTimelineTest, AMarkerKeepsWhatItDoes) {
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Marker);
  track.clips.push_back(
      turning("Back", 2.0, PhTimelineMarkerAction::Jump, "Again"));
  auto *type = PhTypeRegistry::getType<PhTimeline>();
  const PhArchive file = PhReflectionArchive::save(&tl, type);
  PhTimeline read;
  ASSERT_TRUE(PhReflectionArchive::load(&read, type, file));
  ASSERT_EQ(read.tracks().size(), 1u);
  ASSERT_EQ(read.tracks()[0].clips.size(), 1u);
  EXPECT_EQ(read.tracks()[0].clips[0].action, PhTimelineMarkerAction::Jump);
  EXPECT_EQ(read.tracks()[0].clips[0].jumpTo, "Again");
}

// ── Recording ───────────────────────────────────────────────────────────────

namespace {

PhTimelineTake takeOf(const std::string &path,
                      const std::function<double(double)> &at, double from,
                      double to) {
  PhTimelineTake take{"node", path, "double", {}};
  const int count = static_cast<int>(std::lround((to - from) * 60.0));
  for (int i = 0; i <= count; ++i) {
    const double time = from + i / 60.0;
    take.samples.push_back({time, {at(time)}});
  }
  return take;
}

size_t keyCount(const PhTimelineClip &clip, size_t path = 0) {
  return clip.animation.tracks()[path].channels()[0].keyCount();
}

} // namespace

TEST(PhTimelineTakeTest, ItIsAsFewKeysAsShowIt) {
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  track.target = "node";
  addAnimClip(track, rampClip("level", 0.0, 4.0));
  // Up in a straight line, and held.
  const auto shape = [](double t) { return std::min(t * 2.0, 3.0); };
  ASSERT_TRUE(takeOf("level", shape, 0.0, 10.0).writeTo(tl));
  EXPECT_EQ(keyCount(tl.tracks()[0].clips[0]), 3u);
  for (double t = 0.0; t < 10.0; t += 0.1)
    EXPECT_NEAR(sampleP(tl, t, "level"), shape(t), 0.02) << t;

  // A curve takes more, and far fewer than it was taken down with.
  const auto wave = [](double t) { return std::sin(t * 3.0); };
  ASSERT_TRUE(takeOf("level", wave, 0.0, 10.0).writeTo(tl));
  EXPECT_LT(keyCount(tl.tracks()[0].clips[0]), 200u);
  for (double t = 0.0; t < 10.0; t += 0.1)
    EXPECT_NEAR(sampleP(tl, t, "level"), wave(t), 0.02) << t;

  EXPECT_FALSE(takeOf("other", wave, 0.0, 1.0).writeTo(tl));
}

TEST(PhTimelineTakeTest, WhatWasThereBeforeAndAfterItStays) {
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  track.target = "node";
  PhAnimationClip clip;
  for (int i = 0; i <= 10; ++i)
    clip.setKeyframe("level", "double", 0,
                     PhKeyframe(i, i * 10.0, PhKeyInterp::Linear));
  addAnimClip(track, clip, 1.0, 2.0); // twice as fast: from 1 to 6
  ASSERT_TRUE(
      takeOf("level", [](double) { return -5.0; }, 3.0, 4.0).writeTo(tl));
  EXPECT_NEAR(sampleP(tl, 2.0, "level"), 20.0, 1e-6);
  EXPECT_NEAR(sampleP(tl, 3.5, "level"), -5.0, 1e-6);
  EXPECT_NEAR(sampleP(tl, 4.5, "level"), 70.0, 1e-6);
  EXPECT_NEAR(sampleP(tl, 5.5, "level"), 90.0, 1e-6);
}

TEST(PhTimelineTakeTest, ItGoesIntoTheClipsThatAreThere) {
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  track.target = "node";
  addAnimClip(track, rampClip("level", 0.0, 1.0), 0.0);
  addAnimClip(track, rampClip("level", 0.0, 1.0), 5.0);
  ASSERT_TRUE(
      takeOf("level", [](double t) { return t; }, 0.0, 5.5).writeTo(tl));
  const auto &clips = tl.tracks()[0].clips;
  EXPECT_LT(clips[0].footprint(), 5.0);
  EXPECT_GT(clips[0].footprint(), 4.9);
  EXPECT_NEAR(sampleP(tl, 4.0, "level"), 4.0, 0.03);
  EXPECT_NEAR(sampleP(tl, 5.25, "level"), 5.25, 0.03);
  EXPECT_NEAR(sampleP(tl, 6.0, "level"), 1.0, 1e-6) << "its own key";

  // Before them all, the first is drawn back.
  PhTimeline late;
  auto &only = late.addTrack(PhTimelineTrackKind::Animation);
  only.target = "node";
  addAnimClip(only, rampClip("level", 0.0, 1.0), 5.0);
  ASSERT_TRUE(
      takeOf("level", [](double) { return 9.0; }, 1.0, 2.0).writeTo(late));
  EXPECT_NEAR(late.tracks()[0].clips[0].start, 1.0, 1e-9);
  EXPECT_NEAR(sampleP(late, 1.5, "level"), 9.0, 1e-6);
  EXPECT_NEAR(sampleP(late, 6.0, "level"), 1.0, 1e-6);
}

TEST(PhTimelineTakeTest, AnAnimationsOwnLengthReachesToItsEnd) {
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  track.target = "node";
  PhAnimationClip clip = rampClip("level", 0.0, 1.0);
  clip.setDuration(1.0);
  addAnimClip(track, clip, 1.0);
  track.clips[0].duration = 1.0;
  ASSERT_TRUE(
      takeOf("level", [](double t) { return t; }, 1.5, 4.0).writeTo(tl));
  EXPECT_NEAR(tl.tracks()[0].clips[0].duration, 3.0, 1e-9);
  EXPECT_NEAR(tl.tracks()[0].clips[0].animation.duration(), 3.0, 1e-9);
  EXPECT_NEAR(sampleP(tl, 3.75, "level"), 3.75, 0.03);
}

TEST(PhTimelineTakeTest, ASwitchIsKeyedWhereItSwitches) {
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  track.target = "node";
  PhAnimationClip clip;
  clip.recordValue("on", "bool", 0.0, PhVariant(false));
  addAnimClip(track, clip);
  PhTimelineTake take = takeOf(
      "on", [](double t) { return t > 1.0 && t < 2.0 ? 1.0 : 0.0; }, 0.0, 3.0);
  take.typeName = "bool";
  ASSERT_TRUE(take.writeTo(tl));
  EXPECT_EQ(keyCount(tl.tracks()[0].clips[0]), 3u);
  tl.setDuration(5.0);
  EXPECT_EQ(sampleP(tl, 0.99, "on"), 0.0);
  EXPECT_EQ(sampleP(tl, 1.5, "on"), 1.0);
  EXPECT_EQ(sampleP(tl, 1.95, "on"), 1.0);
}

// A path that was drawn on for a while: keys of all of it, where it got another
// point one after the other.
TEST(PhTimelineTakeTest, APathIsTakenAsAWhole) {
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
  track.target = "node";
  PhAnimationClip clip;
  PhVectorShape2d shape;
  clip.recordValue("path", "VectorShape2d", 0.0,
                   PhVariant(std::make_shared<PhVectorShape2d>(shape)));
  addAnimClip(track, clip);
  const auto *adapter = PhAnimationAdapterRegistry::find("VectorShape2d");
  ASSERT_NE(adapter, nullptr);
  PhTimelineTake take{"node", "path", "VectorShape2d", {}};
  for (int i = 0; i <= 200; ++i) {
    if (i == 100)
      shape.addPoint({0.1f, 0.5f});
    shape.setPoint(0, {0.001f * i, 0.2f});
    take.samples.push_back(
        {i / 100.0, adapter->numbersOf(PhVariant::fromReference(shape))});
  }
  ASSERT_TRUE(take.writeTo(tl));
  const PhAnimationTrack &made = tl.tracks()[0].clips[0].animation.tracks()[0];
  ASSERT_EQ(made.channels().size(), 1u);
  EXPECT_EQ(made.channels()[0].keyCount(), 4u);
  const auto at = [&](double time) {
    return made.sample(time).getAs<PhVectorShape2d>();
  };
  EXPECT_EQ(at(0.5)->pointCount(), 4u);
  EXPECT_NEAR(at(0.5)->point(0).x(), 0.05f, 1e-4f);
  EXPECT_EQ(at(1.5)->pointCount(), 5u);
  EXPECT_NEAR(at(1.5)->point(0).x(), 0.15f, 1e-4f);
}

namespace {

// A timeline that keys a node's position and scale, on a clock stepped by hand.
class PhTimelineRecordingTest : public ::testing::Test {
protected:
  void SetUp() override {
    node = scene.createNode("Moved");
    auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
    track.target = node->id();
    track.record = true;
    PhAnimationClip clip = clipX(0.0, 0.0);
    clip.recordValue("scale", "Vector3f", 0.0,
                     PhVariant(std::make_shared<PhVector3f>(1, 1, 1)));
    clip.recordValue("scale", "Vector3f", 1.0,
                     PhVariant(std::make_shared<PhVector3f>(2, 2, 2)));
    addAnimClip(track, clip);
    player.setClock([this] { return clock; });
  }
  void play() {
    player.setTimeline(tl);
    player.play();
    player.evaluate(&scene);
  }
  void step(int times = 1) {
    while (times-- > 0) {
      clock += 1.0 / 60.0;
      player.evaluate(&scene);
    }
  }
  void put(double x) {
    node->transform().setPosition(
        PhVector3f(static_cast<float>(x), 0.0f, 0.0f));
  }
  double x() const { return node->transform().position().x(); }

  PhScene3d scene;
  PhNode3d *node = nullptr;
  PhTimeline tl;
  PhTimelinePlayer player;
  double clock = 0.0;
};

} // namespace

TEST_F(PhTimelineRecordingTest, WhatIsMovedIsTakenAndTheRestPlays) {
  tl.setDuration(4.0);
  player.setRecording(true);
  play();
  step(30);
  EXPECT_NEAR(node->transform().scale().x(), 1.5, 0.02);
  for (int i = 1; i <= 60; ++i) {
    put(i / 60.0);
    step();
    EXPECT_NEAR(x(), i / 60.0, 1e-6) << "the keys let it be";
  }
  step(30); // held
  EXPECT_NEAR(x(), 1.0, 1e-6);
  EXPECT_FALSE(player.hasRecorded()) << "it is still going on";
  player.pause();
  step();
  ASSERT_TRUE(player.hasRecorded());
  EXPECT_NEAR(x(), 1.0, 1e-3) << "and stays where it was left";
  const auto takes = player.takeRecorded();
  ASSERT_EQ(takes.size(), 1u) << "nobody touched the scale";
  EXPECT_EQ(takes[0].path, "position");
  EXPECT_EQ(takes[0].target, node->id());
  ASSERT_TRUE(takes[0].writeTo(tl));
  player.setTimeline(tl);
  player.seek(1.0);
  step();
  EXPECT_NEAR(x(), 0.5, 0.03);
}

TEST_F(PhTimelineRecordingTest, APassIsHeardInTheNext) {
  tl.setDuration(1.0);
  player.setLoop(true);
  player.setRecording(true);
  play();
  step(20);
  put(5.0);
  step(45); // past the end, and round
  EXPECT_TRUE(player.hasRecorded());
  EXPECT_NEAR(x(), 0.0, 0.5) << "what was there before it was touched";
  step(40);
  EXPECT_NEAR(x(), 5.0, 1e-3);
  player.setRecording(false);
  EXPECT_EQ(player.takeRecorded().size(), 1u);
}

TEST_F(PhTimelineRecordingTest, NothingIsTakenOfOneThatDoesNotRecord) {
  tl.setDuration(4.0);
  play();
  step(10);
  put(5.0);
  step();
  EXPECT_NEAR(x(), 0.0, 1e-6) << "it plays";
  auto tracks = tl.tracks();
  tracks[0].record = false;
  tl.setTracks(tracks);
  player.setTimeline(tl);
  player.setRecording(true);
  step(10);
  put(5.0);
  step(10);
  player.setRecording(false);
  EXPECT_FALSE(player.hasRecorded());
}

// Its length is that of its keys, and there are no more of those yet.
TEST_F(PhTimelineRecordingTest, ItGoesOnPastTheKeysThereAre) {
  player.setRecording(true);
  play();
  step(90);
  EXPECT_TRUE(player.isPlaying());
  put(2.0);
  step(60);
  EXPECT_TRUE(player.isPlaying());
  EXPECT_GT(player.time(), 2.4);
  player.pause();
  step();
  for (const auto &take : player.takeRecorded())
    take.writeTo(tl);
  EXPECT_GT(tl.effectiveDuration(), 2.4);
}
