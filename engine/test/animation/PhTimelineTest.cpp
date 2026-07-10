#include <PhAnimationClip.hpp>
#include <PhKeyframe.hpp>
#include <PhNode3d.hpp>
#include <PhScene3d.hpp>
#include <PhTimeline.hpp>
#include <PhTimelinePlayer.hpp>
#include <PhVector.hpp>
#include <gtest/gtest.h>

namespace {

// position.x ramps from -> to over 1 second.
PhAnimationClip clipX(double from, double to) {
  PhAnimationClip clip;
  auto &track = clip.track("position", "PhVector3f");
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
  return 0.0 / 0.0; // NaN when absent
}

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
