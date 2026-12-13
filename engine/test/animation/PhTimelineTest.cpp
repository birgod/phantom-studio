#include <animation/PhAnimationClip.hpp>
#include <animation/PhKeyframe.hpp>
#include <animation/PhTimeline.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <core/PhTransport.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/animation/PhTimelineResource.hpp>
#include <resource/media/PhMediaResource.hpp>
#include <resource/media/PhMovieResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMediaPlayerComponent3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <limits>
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
      return s.value.toReal();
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
  auto tracks = tl.getTracks();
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
  ASSERT_EQ(res.timeline().tracks().size(), 1u);
  EXPECT_NEAR(sampleP(res.timeline(), 0.5, "x"), 5.0, 1e-6);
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
  media->sceneLoad();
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
