#include <PhAnimationClip.hpp>
#include <PhArchive.hpp>
#include <PhKeyframe.hpp>
#include <PhMediaPlayerComponent3d.hpp>
#include <PhMediaResource.hpp>
#include <PhMovieResource.hpp>
#include <PhNode3d.hpp>
#include <PhReflectionArchive.hpp>
#include <PhScene3d.hpp>
#include <PhTimeline.hpp>
#include <PhTimelineComponent3d.hpp>
#include <PhTimelinePlayer.hpp>
#include <PhTimelineResource.hpp>
#include <PhTransport.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVector.hpp>
#include <gtest/gtest.h>
#include <limits>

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

double sampleP(const PhTimeline &tl, double t, const std::string &path) {
  for (const auto &s : tl.sampleAll(t))
    if (s.path == path)
      return s.value.toReal();
  return std::numeric_limits<double>::quiet_NaN();
}

// Minimal transport for dispatch tests (no decode thread / device).
struct FakeTransport : PhTransport {
  double ext = -1.0;
  PhClockMode mode = PhClockMode::Internal;
  int pauseCount = 0;
  void play() override {}
  void pause() override { ++pauseCount; }
  void stop() override {}
  void seek(double) override {}
  PhPlaybackState playbackState() const override {
    return PhPlaybackState::Playing;
  }
  double position() const override { return ext; }
  double duration() const override { return 0.0; }
  void setLoop(bool) override {}
  bool loop() const override { return false; }
  void setRate(double) override {}
  double rate() const override { return 1.0; }
  void setMute(bool) override {}
  bool mute() const override { return false; }
  void setVolume(float) override {}
  float volume() const override { return 1.0f; }
  void setClockMode(PhClockMode m) override { mode = m; }
  PhClockMode clockMode() const override { return mode; }
  void setExternalTime(double s) override { ext = s; }
};

} // namespace

TEST(PhTimelineTest, LaterTrackOverridesByPath) {
  PhTimeline tl;
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation, "A"),
              constClip("x", 1.0));
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation, "B"),
              constClip("x", 2.0)); // later track wins
  EXPECT_NEAR(sampleP(tl, 0.0, "x"), 2.0, 1e-6);
}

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

TEST(PhTimelineTest, MutedTrackIgnored) {
  PhTimeline tl;
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation, "A"),
              constClip("x", 1.0));
  auto &muted = tl.addTrack(PhTimelineTrackKind::Animation, "B");
  addAnimClip(muted, constClip("x", 2.0));
  muted.muted = true;
  EXPECT_NEAR(sampleP(tl, 0.0, "x"), 1.0, 1e-6); // muted override ignored
}

TEST(PhTimelineTest, DistinctPathsCoexistAcrossTracks) {
  PhTimeline tl;
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation), constClip("x", 1.0));
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation), constClip("y", 9.0));
  EXPECT_EQ(tl.sampleAll(0.0).size(), 2u);
}

TEST(PhTimelinePlayerTest, AdvanceClampsThenLoops) {
  PhTimeline tl;
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation), clipX(0.0, 10.0));
  PhTimelinePlayer p;
  p.setTimeline(tl);
  EXPECT_NEAR(p.duration(), 1.0, 1e-6);

  p.play();
  p.advance(0.5);
  EXPECT_NEAR(p.time(), 0.5, 1e-6);
  p.advance(1.0); // past the end -> clamp + stop
  EXPECT_NEAR(p.time(), 1.0, 1e-6);
  EXPECT_FALSE(p.playing());

  p.setLoop(true);
  p.setTime(0.0);
  p.play();
  p.advance(1.5); // wraps
  EXPECT_NEAR(p.time(), 0.5, 1e-6);
  EXPECT_TRUE(p.playing());
}

TEST(PhTimelinePlayerTest, EvaluateDrivesBoundNode) {
  PhScene3d scene;
  auto *target = scene.createNode("Cube");
  target->setId("cube");

  PhTimeline tl;
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation), clipX(0.0, 10.0));
  PhTimelinePlayer player;
  player.setTimeline(tl);
  player.setTargetAll("cube");

  player.setTime(0.5);
  player.evaluate(&scene);
  EXPECT_NEAR(target->transform().position().x(), 5.0f, 1e-4);

  player.setTime(1.0);
  player.evaluate(&scene);
  EXPECT_NEAR(target->transform().position().x(), 10.0f, 1e-4);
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

  auto *ti = PhTypeRegistry::getType<PhTimeline>();
  ASSERT_NE(ti, nullptr);
  PhArchive node = PhReflectionArchive::save(&tl, ti);

  PhTimeline restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, ti, node));
  ASSERT_EQ(restored.tracks().size(), 2u);
  EXPECT_EQ(restored.tracks()[0].name, "A");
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

TEST(PhTimelineComponent3dTest, PlaysAndDrivesBoundNode) {
  EXPECT_NE(PhTypeRegistry::getType<PhTimelineComponent3d>(), nullptr);

  PhScene3d scene;
  auto *target = scene.createNode("Cube");
  target->setId("cube");
  auto *host = scene.createNode("TL");
  auto *comp = static_cast<PhTimelineComponent3d *>(
      host->createComponent("TimelineComponent3d"));
  ASSERT_NE(comp, nullptr);

  PhTimeline tl;
  addAnimClip(tl.addTrack(PhTimelineTrackKind::Animation), clipX(0.0, 10.0));
  comp->setTimeline(tl);
  comp->setTargetId("cube");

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

TEST(PhTimelinePlayerTest, DrivesMediaTransportUnderExternalClock) {
  PhScene3d scene;
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Media, "video");
  PhTimelineClip c;
  c.start = 1.0;
  c.duration = 2.0; // active over [1.0, 3.0]
  c.reference = "vid";
  track.clips.push_back(c);

  FakeTransport fake;
  PhTimelinePlayer p;
  p.setTimeline(tl);
  p.setTransport("vid", &fake);

  p.setTime(0.0);
  p.evaluate(&scene);
  EXPECT_EQ(fake.mode, PhClockMode::Internal); // before the clip: untouched
  EXPECT_LT(fake.ext, 0.0);

  p.setTime(2.0); // inside the clip -> local time 1.0
  p.evaluate(&scene);
  EXPECT_EQ(fake.mode, PhClockMode::External);
  EXPECT_NEAR(fake.ext, 1.0, 1e-6);
  EXPECT_EQ(fake.pauseCount, 0);

  p.setTime(4.0); // past the clip end -> paused once
  p.evaluate(&scene);
  EXPECT_EQ(fake.pauseCount, 1);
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
  media->setSource(std::static_pointer_cast<PhMediaResource>(movie));
  media->load();
  ASSERT_NE(media->transport(), nullptr);
  EXPECT_EQ(media->transport()->clockMode(), PhClockMode::Internal);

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
  // The timeline resolved the placed media component and conducts it.
  EXPECT_EQ(media->transport()->clockMode(), PhClockMode::External);
}
