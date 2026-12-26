#include "timeline/PhTimelineEdits.hpp"

#include "PhEditor.hpp"
#include "PhEngine.hpp"
#include "timeline/PhKeyEdits.hpp"
#include <animation/PhTimeline.hpp>
#include <reflection/PhVariant.hpp>

#include <cmath>
#include <string>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);
} // namespace

namespace {

using PhKeyEdits::Keys;

PhTimelineClip clipAt(double start, double duration,
                      const std::string &reference = {}) {
  PhTimelineClip clip;
  clip.start = start;
  clip.duration = duration;
  clip.reference = reference;
  return clip;
}

// One Audio track holding the given clips, in that stored order.
PhTimeline audioTimeline(std::initializer_list<PhTimelineClip> clips) {
  PhTimeline timeline;
  auto &track = timeline.addTrack(PhTimelineTrackKind::Audio, "Audio");
  track.clips = clips;
  return timeline;
}

const PhTimelineClip &clipOf(const PhTimeline &timeline, int track, int clip) {
  return timeline.tracks()[static_cast<size_t>(track)]
      .clips[static_cast<size_t>(clip)];
}

// An Animation track whose one clip keys position (x, y, z) at 0 and 1, and
// opacity at 1.
PhTimeline animatedTimeline() {
  PhTimeline timeline;
  auto &track = timeline.addTrack(PhTimelineTrackKind::Animation, "Cube");
  track.target = "cube";
  PhTimelineClip clip;
  auto &position = clip.animation.track("position", "Vector3f");
  position.ensureChannels(3);
  for (size_t c = 0; c < 3; ++c) {
    position.channel(c).insertKey({0.0, 0.0, PhKeyInterp::Linear});
    position.channel(c).insertKey(
        {1.0, static_cast<double>(c + 1), PhKeyInterp::Linear});
  }
  clip.animation.setKeyframe("opacity", "float", 0, PhKeyframe(1.0, 0.5));
  track.clips.push_back(std::move(clip));
  return timeline;
}

const PhAnimationChannel &channelOf(const PhTimeline &timeline,
                                    const std::string &path, size_t channel) {
  auto &animation =
      const_cast<PhAnimationClip &>(clipOf(timeline, 0, 0).animation);
  return animation.findTrack(path)->channels()[channel];
}

} // namespace

TEST(PhTimelineEdits, ClipsEndIsWhereTheLastClipOfAnyTrackEnds) {
  PhTimeline timeline =
      audioTimeline({clipAt(0.0, 562.56), clipAt(562.56, 562.56)});
  auto &media = timeline.addTrack(PhTimelineTrackKind::Media);
  media.clips.push_back(clipAt(10.0, 5.0));

  EXPECT_DOUBLE_EQ(PhTimelineEdits::clipsEnd(timeline), 1125.12);
  EXPECT_DOUBLE_EQ(PhTimelineEdits::clipEnd(timeline, 1, 0), 15.0);
  EXPECT_DOUBLE_EQ(PhTimelineEdits::clipEnd(timeline, 3, 0), 0.0);
  EXPECT_DOUBLE_EQ(PhTimelineEdits::clipsEnd(PhTimeline{}), 0.0);
}

TEST(PhTimelineEdits, SetClipKeepsTimesOnTheTimelineAndSaysWhenNothingChanged) {
  PhTimeline timeline = audioTimeline({clipAt(1.0, 2.0, "a")});

  EXPECT_TRUE(PhTimelineEdits::setClip(timeline, 0, 0, -3.0, -1.0, "b"));
  EXPECT_DOUBLE_EQ(clipOf(timeline, 0, 0).start, 0.0);
  EXPECT_DOUBLE_EQ(clipOf(timeline, 0, 0).duration, 0.0);
  EXPECT_EQ(clipOf(timeline, 0, 0).reference, "b");

  EXPECT_FALSE(PhTimelineEdits::setClip(timeline, 0, 0, 0.0, 0.0, "b"));
  EXPECT_FALSE(PhTimelineEdits::setClip(timeline, 0, 1, 0.0, 0.0, "b"));
  EXPECT_FALSE(PhTimelineEdits::setClip(timeline, 1, 0, 0.0, 0.0, "b"));
}

TEST(PhTimelineEdits, DuplicateAppendsACopyRightAfterTheClip) {
  PhTimeline timeline =
      audioTimeline({clipAt(0.0, 562.56, "file1"), clipAt(900.0, 1.0)});

  ASSERT_TRUE(PhTimelineEdits::duplicateClip(timeline, 0, 0));
  ASSERT_EQ(timeline.tracks()[0].clips.size(), 3u);
  const PhTimelineClip &copy = clipOf(timeline, 0, 2);
  EXPECT_DOUBLE_EQ(copy.start, 562.56);
  EXPECT_DOUBLE_EQ(copy.duration, 562.56);
  EXPECT_EQ(copy.reference, "file1");

  EXPECT_FALSE(PhTimelineEdits::duplicateClip(timeline, 0, 3));
}

TEST(PhTimelineEdits, PackMovesAClipToWhereTheOneBeforeItEnds) {
  // Stored out of time order: "before" is by start, not by index.
  PhTimeline timeline =
      audioTimeline({clipAt(20.0, 1.0), clipAt(3.0, 5.0), clipAt(600.0, 3.0)});

  ASSERT_TRUE(PhTimelineEdits::packClip(timeline, 0, 2));
  EXPECT_DOUBLE_EQ(clipOf(timeline, 0, 2).start, 21.0);

  // The first clip in time closes up to the start.
  ASSERT_TRUE(PhTimelineEdits::packClip(timeline, 0, 1));
  EXPECT_DOUBLE_EQ(clipOf(timeline, 0, 1).start, 0.0);
  EXPECT_FALSE(PhTimelineEdits::packClip(timeline, 0, 1));
}

TEST(PhTimelineEdits, PackOfTwoClipsStartingTogetherFollowsTheOneStoredFirst) {
  PhTimeline timeline = audioTimeline({clipAt(5.0, 2.0), clipAt(5.0, 4.0)});

  ASSERT_TRUE(PhTimelineEdits::packClip(timeline, 0, 1));
  EXPECT_DOUBLE_EQ(clipOf(timeline, 0, 1).start, 7.0);
}

TEST(PhTimelineEdits, TracksAreRenamedMovedAndDeleted) {
  PhTimeline timeline;
  timeline.addTrack(PhTimelineTrackKind::Audio, "A");
  timeline.addTrack(PhTimelineTrackKind::Media, "B");
  timeline.addTrack(PhTimelineTrackKind::Marker, "C");

  EXPECT_TRUE(PhTimelineEdits::renameTrack(timeline, 1, "Video"));
  EXPECT_FALSE(PhTimelineEdits::renameTrack(timeline, 1, "Video"));
  EXPECT_EQ(timeline.tracks()[1].name, "Video");

  ASSERT_TRUE(PhTimelineEdits::moveTrack(timeline, 0, 2));
  EXPECT_EQ(timeline.tracks()[0].name, "Video");
  EXPECT_EQ(timeline.tracks()[1].name, "C");
  EXPECT_EQ(timeline.tracks()[2].name, "A");
  EXPECT_FALSE(PhTimelineEdits::moveTrack(timeline, 2, 3));
  EXPECT_FALSE(PhTimelineEdits::moveTrack(timeline, 1, 1));

  ASSERT_TRUE(PhTimelineEdits::deleteTrack(timeline, 1));
  ASSERT_EQ(timeline.tracks().size(), 2u);
  EXPECT_EQ(timeline.tracks()[1].kind, PhTimelineTrackKind::Audio);
  EXPECT_FALSE(PhTimelineEdits::deleteTrack(timeline, 2));

  EXPECT_TRUE(PhTimelineEdits::setTrackTarget(timeline, 0, "cube"));
  EXPECT_FALSE(PhTimelineEdits::setTrackTarget(timeline, 0, "cube"));
  EXPECT_EQ(timeline.tracks()[0].target, "cube");
}

TEST(PhTimelineEdits, AnEmptyTracksKeysAllGoInOneClipFromTheStart) {
  PhTimeline timeline;
  timeline.addTrack(PhTimelineTrackKind::Animation, "Cube");

  ASSERT_TRUE(PhTimelineEdits::addKey(timeline, 0, 2.0, "opacity", "float",
                                      PhVariant(0.25)));
  ASSERT_EQ(timeline.tracks()[0].clips.size(), 1u);
  EXPECT_DOUBLE_EQ(clipOf(timeline, 0, 0).start, 0.0);

  // Its length unset, the clip reaches the later key and takes it, and the
  // earlier one too.
  ASSERT_TRUE(PhTimelineEdits::addKey(timeline, 0, 3.5, "opacity", "float",
                                      PhVariant(1.0)));
  ASSERT_TRUE(PhTimelineEdits::addKey(timeline, 0, 0.5, "opacity", "float",
                                      PhVariant(0.0)));
  ASSERT_EQ(timeline.tracks()[0].clips.size(), 1u);
  const auto &keys = channelOf(timeline, "opacity", 0).keys();
  ASSERT_EQ(keys.size(), 3u);
  EXPECT_DOUBLE_EQ(keys[0].time, 0.5);
  EXPECT_DOUBLE_EQ(keys[1].time, 2.0);
  EXPECT_DOUBLE_EQ(keys[2].time, 3.5);
  EXPECT_DOUBLE_EQ(clipOf(timeline, 0, 0).footprint(), 3.5);
  EXPECT_EQ(PhTimelineEdits::clipForKey(timeline, 0, 0.75), 0);
}

TEST(PhTimelineEdits, AKeyBeforeEveryClipDrawsTheFirstOneBackToIt) {
  PhTimeline timeline;
  auto &track = timeline.addTrack(PhTimelineTrackKind::Animation);
  PhTimelineClip later;
  later.start = 8.0;
  track.clips.push_back(later);
  PhTimelineClip first;
  first.start = 2.0;
  first.duration = 1.0;
  first.timeScale = 2.0;
  first.animation.setKeyframe("opacity", "float", 0, PhKeyframe(0.0, 0.5));
  track.clips.push_back(first);

  ASSERT_EQ(PhTimelineEdits::clipForKey(timeline, 0, 1.0), -1);
  ASSERT_TRUE(PhTimelineEdits::addKey(timeline, 0, 1.0, "opacity", "float",
                                      PhVariant(1.0)));
  ASSERT_EQ(timeline.tracks()[0].clips.size(), 2u);
  const PhTimelineClip &drawn = clipOf(timeline, 0, 1);
  EXPECT_DOUBLE_EQ(drawn.start, 1.0);
  EXPECT_DOUBLE_EQ(drawn.duration, 2.0);
  // The key that was there is still at 2s on the timeline: 2s into the clip,
  // at twice the speed; the new one is at its start.
  auto &animation = const_cast<PhAnimationClip &>(drawn.animation);
  const auto &keys = animation.findTrack("opacity")->channels()[0].keys();
  ASSERT_EQ(keys.size(), 2u);
  EXPECT_DOUBLE_EQ(keys[0].time, 0.0);
  EXPECT_DOUBLE_EQ(keys[0].value, 1.0);
  EXPECT_DOUBLE_EQ(keys[1].time, 2.0);
  EXPECT_DOUBLE_EQ(clipOf(timeline, 0, 0).start, 8.0);
}

TEST(PhTimelineEdits, AKeyPastASizedClipStretchesItInItsOwnTime) {
  PhTimeline timeline;
  auto &track = timeline.addTrack(PhTimelineTrackKind::Animation);
  PhTimelineClip clip;
  clip.start = 1.0;
  clip.duration = 1.0;
  clip.timeScale = 2.0;
  track.clips.push_back(clip);

  ASSERT_TRUE(PhTimelineEdits::addKey(timeline, 0, 3.0, "opacity", "float",
                                      PhVariant(1.0)));
  ASSERT_EQ(timeline.tracks()[0].clips.size(), 1u);
  EXPECT_DOUBLE_EQ(clipOf(timeline, 0, 0).duration, 2.0);
  // Two seconds in, at twice the speed.
  EXPECT_DOUBLE_EQ(channelOf(timeline, "opacity", 0).keys()[0].time, 4.0);

  // Only an Animation track takes keys.
  timeline.addTrack(PhTimelineTrackKind::Audio);
  EXPECT_FALSE(PhTimelineEdits::addKey(timeline, 1, 0.0, "opacity", "float",
                                       PhVariant(1.0)));
}

TEST(PhKeyEdits, MovingAPropertysKeyMovesEveryChannelOfIt) {
  PhTimeline timeline = animatedTimeline();

  Keys keys{{0, 0, "position", 1.0}};
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, 1.0));
  EXPECT_EQ(keys, (Keys{{0, 0, "position", 2.0}}));
  for (size_t c = 0; c < 3; ++c) {
    EXPECT_DOUBLE_EQ(channelOf(timeline, "position", c).keys()[1].time, 2.0);
    EXPECT_DOUBLE_EQ(channelOf(timeline, "position", c).keys()[1].value,
                     static_cast<double>(c + 1));
  }
  // The other property's key at that time stays.
  EXPECT_DOUBLE_EQ(channelOf(timeline, "opacity", 0).keys()[0].time, 1.0);
  Keys gone{{0, 0, "position", 1.0}};
  EXPECT_FALSE(PhKeyEdits::move(timeline, gone, 1.0));
}

TEST(PhKeyEdits, SeveralKeysMoveTogether) {
  PhTimeline timeline = animatedTimeline();
  // Onto where the next of them was, and past the one that stays.
  timeline = [&] {
    auto tracks = timeline.tracks();
    auto &clip = tracks[0].clips[0];
    clip.animation.setKeyframe("opacity", "float", 0, PhKeyframe(2.0, 0.75));
    clip.animation.setKeyframe("opacity", "float", 0, PhKeyframe(3.0, 1.0));
    // Twice as fast, a second of the timeline is two of its own.
    PhTimelineClip fast;
    fast.start = 5.0;
    fast.timeScale = 2.0;
    fast.animation.setKeyframe("opacity", "float", 0, PhKeyframe(4.0, 0.0));
    tracks[0].clips.push_back(fast);
    PhTimeline with;
    with.setTracks(std::move(tracks));
    return with;
  }();
  Keys keys{{0, 0, "opacity", 1.0},
            {0, 0, "opacity", 2.0},
            {0, 0, "position", 1.0},
            {0, 1, "opacity", 4.0}};
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, 1.0));
  EXPECT_EQ(keys, (Keys{{0, 0, "opacity", 2.0},
                        {0, 0, "opacity", 3.0},
                        {0, 0, "position", 2.0},
                        {0, 1, "opacity", 6.0}}));
  const auto &opacity = channelOf(timeline, "opacity", 0).keys();
  ASSERT_EQ(opacity.size(), 2u) << "one is where another was, and replaced it";
  EXPECT_EQ(opacity[0].value, 0.5);
  EXPECT_EQ(opacity[1].value, 0.75);
  EXPECT_EQ(clipOf(timeline, 0, 1)
                .animation.findTrack("opacity")
                ->channels()[0]
                .keys()[0]
                .time,
            6.0);

  // Back as far as the first of them can, and the others as far apart.
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, -10.0));
  EXPECT_EQ(keys, (Keys{{0, 0, "opacity", 0.0},
                        {0, 0, "opacity", 1.0},
                        {0, 0, "position", 0.0},
                        {0, 1, "opacity", 2.0}}));
  EXPECT_FALSE(PhKeyEdits::move(timeline, keys, -1.0));
}

TEST(PhKeyEdits, OneChannelsValuesAreRaised) {
  PhTimeline timeline = animatedTimeline();
  auto tracks = timeline.tracks();
  tracks.push_back(tracks[0]);
  timeline.setTracks(tracks);
  const Keys keys{{0, 0, "position", 0.0},
                  {0, 0, "position", 1.0},
                  {0, 0, "opacity", 1.0},
                  {1, 0, "position", 1.0},
                  {0, 0, "position", 3.0}}; // none there
  ASSERT_TRUE(PhKeyEdits::raise(timeline, keys, 0, "position", 1, 0.5));
  const auto &y = channelOf(timeline, "position", 1).keys();
  ASSERT_EQ(y.size(), 2u);
  EXPECT_EQ(y[0].value, 0.5);
  EXPECT_EQ(y[1].value, 2.5);
  EXPECT_EQ(y[1].time, 1.0);
  EXPECT_EQ(y[1].interp, PhKeyInterp::Linear);
  for (const size_t c : {0, 2})
    EXPECT_EQ(channelOf(timeline, "position", c).keys()[1].value,
              static_cast<double>(c + 1));
  EXPECT_EQ(channelOf(timeline, "opacity", 0).keys()[0].value, 0.5);
  EXPECT_EQ(clipOf(timeline, 1, 0)
                .animation.tracks()[0]
                .channels()[1]
                .keys()[1]
                .value,
            2.0)
      << "of another track";
  for (const double by : {0.0, std::nan("")})
    EXPECT_FALSE(PhKeyEdits::raise(timeline, keys, 0, "position", 1, by)) << by;
  EXPECT_FALSE(PhKeyEdits::raise(timeline, keys, 0, "position", 3, 1.0));
  EXPECT_FALSE(PhKeyEdits::raise(timeline, keys, 2, "position", 0, 1.0));
  EXPECT_FALSE(PhKeyEdits::raise(timeline, keys, 0, "scale", 0, 1.0));
}

// Of a clip that begins at 1 and is 4 long, twice as fast, with keys at 1, 6
// and 7 of its own time and one it has been cut off before, at 10.
TEST(PhKeyEdits, AClipReachesToTheKeysThatWouldLeaveIt) {
  PhTimeline before;
  auto &track = before.addTrack(PhTimelineTrackKind::Animation);
  track.clips.push_back(clipAt(1.0, 4.0));
  track.clips[0].timeScale = 2.0;
  for (const double time : {1.0, 6.0, 7.0, 10.0})
    track.clips[0].animation.setKeyframe("level", "float", 0, {time, time});
  const auto length = [](const PhTimeline &timeline) {
    return clipOf(timeline, 0, 0).duration;
  };

  PhTimeline timeline = before;
  Keys keys{{0, 0, "level", 6.0}, {0, 0, "level", 7.0}};
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, 0.5));
  EXPECT_DOUBLE_EQ(length(timeline), 4.0) << "it ends there";
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, 0.5));
  EXPECT_DOUBLE_EQ(length(timeline), 4.5);
  EXPECT_EQ(keys[1].time, 9.0);
  // Its length was set, and stays.
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, -2.0));
  EXPECT_DOUBLE_EQ(length(timeline), 4.5);

  // What was past its end is not brought back into it.
  timeline = before;
  keys = {{0, 0, "level", 1.0}, {0, 0, "level", 10.0}};
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, 0.5));
  EXPECT_DOUBLE_EQ(length(timeline), 4.0);

  timeline = before;
  keys = {{0, 0, "level", 1.0}, {0, 0, "level", 7.0}};
  ASSERT_TRUE(PhKeyEdits::stretch(timeline, keys, 1.5, 2.0));
  EXPECT_EQ(keys[1].time, 13.0);
  EXPECT_DOUBLE_EQ(length(timeline), 6.5);

  timeline = before;
  auto tracks = timeline.tracks();
  tracks.push_back(tracks[0]);
  timeline.setTracks(tracks);
  keys = {{0, 0, "level", 7.0}, {1, 0, "level", 7.0}};
  ASSERT_TRUE(PhKeyEdits::stagger(timeline, keys, 1.0));
  EXPECT_DOUBLE_EQ(length(timeline), 4.0);
  EXPECT_DOUBLE_EQ(clipOf(timeline, 1, 0).duration, 4.5);

  timeline = before;
  ASSERT_TRUE(PhTimelineEdits::moveChannelKey(timeline, 0, 0, "level", 0, 7.0,
                                              9.0, 0.0));
  EXPECT_DOUBLE_EQ(length(timeline), 4.5);
  ASSERT_TRUE(PhTimelineEdits::moveChannelKey(timeline, 0, 0, "level", 0, 10.0,
                                              11.0, 0.0));
  EXPECT_DOUBLE_EQ(length(timeline), 4.5);
}

// A layer of a Lottie: its animation has a length too, and plays no key past
// that.
TEST(PhKeyEdits, AnAnimationsOwnLengthReachesToItsKeys) {
  PhTimeline before;
  auto &track = before.addTrack(PhTimelineTrackKind::Animation);
  track.clips.push_back(clipAt(0.0, 2.0));
  track.clips[0].animation.setDuration(2.0);
  for (const double time : {0.0, 2.0})
    track.clips[0].animation.setKeyframe(
        "level", "float", 0, PhKeyframe(time, time, PhKeyInterp::Linear));
  const auto reaches = [](const PhTimeline &timeline, double end,
                          const char *what) {
    SCOPED_TRACE(what);
    const PhTimelineClip &clip = clipOf(timeline, 0, 0);
    EXPECT_DOUBLE_EQ(clip.duration, end);
    EXPECT_DOUBLE_EQ(clip.animation.duration(), end);
    const auto samples = timeline.sampleTrack(0, end);
    ASSERT_EQ(samples.size(), 1u);
    EXPECT_EQ(samples[0].value.getValue<float>(), 5.0f);
  };
  // Every one of them puts a key of 5 at 3.
  PhTimeline timeline = before;
  ASSERT_TRUE(PhTimelineEdits::addKey(timeline, 0, 3.0, "level", "float",
                                      PhVariant(5.0f)));
  reaches(timeline, 3.0, "keyed");
  timeline = before;
  ASSERT_TRUE(PhTimelineEdits::moveChannelKey(timeline, 0, 0, "level", 0, 2.0,
                                              3.0, 5.0));
  reaches(timeline, 3.0, "dragged");
  Keys keys{{0, 0, "level", 3.0}};
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, 1.0));
  reaches(timeline, 4.0, "moved");
  const PhTimeline copied = PhKeyEdits::copy(timeline, keys);
  timeline = before;
  PhKeyEdits::paste(timeline, copied, 3.0,
                    [](PhTimeline &, PhTimelineTrack &) { return 0; });
  reaches(timeline, 3.0, "pasted");

  // Drawn back to a key before it, it still ends where it did.
  timeline = before;
  auto tracks = timeline.tracks();
  tracks[0].clips[0].start = 1.0;
  timeline.setTracks(tracks);
  ASSERT_TRUE(PhTimelineEdits::addKey(timeline, 0, 0.0, "level", "float",
                                      PhVariant(5.0f)));
  EXPECT_DOUBLE_EQ(clipOf(timeline, 0, 0).duration, 3.0);
  EXPECT_DOUBLE_EQ(clipOf(timeline, 0, 0).animation.duration(), 3.0);
}

TEST(PhKeyEdits, KeysAreStretchedAboutATime) {
  PhTimeline timeline;
  auto &track = timeline.addTrack(PhTimelineTrackKind::Animation);
  track.clips.push_back(clipAt(1.0, 0.0));
  for (const double time : {1.0, 2.0, 3.0, 5.0}) {
    PhKeyframe key(time, time, PhKeyInterp::Bezier);
    key.outTangent = 2.0;
    track.clips[0].animation.setKeyframe("level", "float", 0, key);
  }
  // Twice as fast: at 2 on the timeline.
  track.clips.push_back(clipAt(0.0, 0.0));
  track.clips[1].timeScale = 2.0;
  track.clips[1].animation.setKeyframe("level", "float", 0, {4.0, 0.0});

  // On the timeline from 2, 3 and 4, and 2, about the first.
  Keys keys{{0, 0, "level", 1.0},
            {0, 0, "level", 2.0},
            {0, 0, "level", 3.0},
            {0, 1, "level", 4.0}};
  ASSERT_TRUE(PhKeyEdits::stretch(timeline, keys, 2.0, 1.5));
  EXPECT_EQ(keys, (Keys{{0, 0, "level", 1.0},
                        {0, 0, "level", 2.5},
                        {0, 0, "level", 4.0},
                        {0, 1, "level", 4.0}}));
  const auto &level = channelOf(timeline, "level", 0).keys();
  ASSERT_EQ(level.size(), 4u);
  EXPECT_EQ(level[1].value, 2.0);
  EXPECT_NEAR(level[1].outTangent, 2.0 / 1.5, 1e-9) << "as much over more time";
  EXPECT_EQ(level[3].time, 5.0) << "one that was not selected";
  EXPECT_EQ(level[3].outTangent, 2.0);

  // About the last, no farther than the first can go.
  ASSERT_TRUE(PhKeyEdits::stretch(timeline, keys, 5.0, 10.0));
  EXPECT_NEAR(keys[0].time, 0.0, 1e-9);
  EXPECT_NEAR(keys[1].time, 2.0, 1e-9);
  EXPECT_NEAR(keys[2].time, 4.0, 1e-9);
  EXPECT_NEAR(keys[3].time, 2.0, 1e-9);

  const Keys before = keys;
  for (const double by : {1.0, 0.0, -1.0, std::nan("")})
    EXPECT_FALSE(PhKeyEdits::stretch(timeline, keys, 1.0, by)) << by;
  Keys alone{keys[0]};
  EXPECT_FALSE(PhKeyEdits::stretch(timeline, alone, 1.0, 3.0)) << "it is there";
  EXPECT_EQ(keys, before);
}

TEST(PhKeyEdits, KeysAreStaggeredByTrack) {
  PhTimeline timeline;
  for (int i = 0; i < 3; ++i) {
    auto &track = timeline.addTrack(PhTimelineTrackKind::Animation);
    track.clips.push_back(clipAt(0.0, 0.0));
    for (const double time : {1.0, 2.0, 5.0})
      track.clips[0].animation.setKeyframe("level", "float", 0, {time, time});
  }
  const auto time = [&](int track, size_t key) {
    return clipOf(timeline, track, 0)
        .animation.tracks()[0]
        .channels()[0]
        .keys()[key]
        .time;
  };
  // In whatever order they were picked.
  Keys keys;
  for (const int track : {2, 0, 1})
    for (const double at : {2.0, 1.0})
      keys.push_back({track, 0, "level", at});
  ASSERT_TRUE(PhKeyEdits::stagger(timeline, keys, 0.5));
  for (int track = 0; track < 3; ++track) {
    EXPECT_DOUBLE_EQ(time(track, 0), 1.0 + 0.5 * track);
    EXPECT_DOUBLE_EQ(time(track, 1), 2.0 + 0.5 * track);
    EXPECT_DOUBLE_EQ(time(track, 2), 5.0) << "one that was not selected";
  }
  EXPECT_EQ(keys[0], (PhKeyEdits::Key{2, 0, "level", 3.0}));
  EXPECT_FALSE(PhKeyEdits::stagger(timeline, keys, 0.5)) << "they are";
  // By another time, not by that much more; and from the bottom.
  ASSERT_TRUE(PhKeyEdits::stagger(timeline, keys, 0.25, true));
  for (int track = 0; track < 3; ++track)
    EXPECT_DOUBLE_EQ(time(track, 0), 1.5 - 0.25 * track);
  ASSERT_TRUE(PhKeyEdits::stagger(timeline, keys, 0.0));
  for (int track = 0; track < 3; ++track)
    EXPECT_DOUBLE_EQ(time(track, 1), 2.0);
  for (const double step : {-0.5, std::nan("")})
    EXPECT_FALSE(PhKeyEdits::stagger(timeline, keys, step)) << step;
  Keys none;
  EXPECT_FALSE(PhKeyEdits::stagger(timeline, none, 0.5));

  // A clip twice as fast that begins later: as long on the timeline, and no
  // earlier than that.
  auto tracks = timeline.tracks();
  tracks[1].clips[0].start = 3.0;
  tracks[1].clips[0].timeScale = 2.0;
  timeline.setTracks(tracks);
  Keys two{{0, 0, "level", 1.0}, {1, 0, "level", 1.0}, {1, 0, "level", 2.0}};
  ASSERT_TRUE(PhKeyEdits::stagger(timeline, two, 2.25));
  EXPECT_EQ(
      two,
      (Keys{{0, 0, "level", 1.0}, {1, 0, "level", 0.5}, {1, 0, "level", 1.5}}));
  ASSERT_TRUE(PhKeyEdits::stagger(timeline, two, 1.0));
  EXPECT_EQ(two[1].time, 0.0);
  EXPECT_EQ(two[2].time, 1.0);
}

TEST(PhKeyEdits, KeysOfOneTrackAreStaggeredByProperty) {
  PhTimeline timeline = animatedTimeline();
  Keys keys{
      {0, 0, "opacity", 1.0}, {0, 0, "position", 0.0}, {0, 0, "position", 1.0}};
  // The rows are position and opacity.
  ASSERT_TRUE(PhKeyEdits::stagger(timeline, keys, 0.5));
  EXPECT_EQ(keys, (Keys{{0, 0, "opacity", 0.5},
                        {0, 0, "position", 0.0},
                        {0, 0, "position", 1.0}}));
}

TEST(PhKeyEdits, KeysAreCopiedAsTextAndPasted) {
  PhTimeline timeline = animatedTimeline();
  const Keys all{
      {0, 0, "position", 0.0}, {0, 0, "position", 1.0}, {0, 0, "opacity", 1.0}};
  PhKeyEase ease;
  ease.easing = PhTweenEasing::EaseOutBounce;
  ASSERT_TRUE(
      PhKeyEdits::setInterp(timeline, {all[0]}, PhKeyInterp::Eased, ease));
  const PhTimeline before = timeline;
  const auto copied =
      PhKeyEdits::fromText(PhKeyEdits::toText(PhKeyEdits::copy(timeline, all)));
  ASSERT_TRUE(copied);
  ASSERT_EQ(copied->tracks().size(), 1u);
  EXPECT_EQ(copied->tracks()[0].target, "cube");
  EXPECT_FALSE(PhKeyEdits::fromText("phantomKeys, a word in a text"));
  EXPECT_FALSE(PhKeyEdits::fromText(""));
  EXPECT_EQ(PhKeyEdits::toText(PhKeyEdits::copy(timeline, {})), "");

  // As far apart, and with their eases.
  const auto onto = [](int track) {
    return [track](PhTimeline &, PhTimelineTrack &) { return track; };
  };
  EXPECT_EQ(PhKeyEdits::paste(timeline, *copied, 3.0, onto(0)),
            (Keys{{0, 0, "position", 3.0},
                  {0, 0, "position", 4.0},
                  {0, 0, "opacity", 4.0}}));
  const auto &y = channelOf(timeline, "position", 1).keys();
  ASSERT_EQ(y.size(), 4u);
  EXPECT_EQ(y[2].ease, ease);
  EXPECT_EQ(y[3].time, 4.0);
  EXPECT_EQ(y[3].value, 2.0);

  // Slower in a clip twice as fast, whose length reaches to the last of them.
  timeline.addTrack(PhTimelineTrackKind::Animation);
  auto tracks = timeline.tracks();
  tracks[1].clips.push_back(clipAt(2.0, 1.5));
  tracks[1].clips[0].timeScale = 2.0;
  timeline.setTracks(tracks);
  EXPECT_EQ(PhKeyEdits::paste(timeline, *copied, 3.0, onto(1)),
            (Keys{{1, 0, "position", 2.0},
                  {1, 0, "position", 4.0},
                  {1, 0, "opacity", 4.0}}));
  EXPECT_EQ(clipOf(timeline, 1, 0).duration, 2.0);

  // Onto one that has the property as another type, that is left out; onto a
  // track of another kind or none, all.
  PhTimeline other;
  other.addTrack(PhTimelineTrackKind::Animation).clips.emplace_back();
  other.addTrack(PhTimelineTrackKind::Audio);
  tracks = other.tracks();
  tracks[0].clips[0].animation.setKeyframe("position", "float", 0, {0.0, 1.0});
  other.setTracks(tracks);
  EXPECT_EQ(PhKeyEdits::paste(other, *copied, 0.0, onto(0)),
            (Keys{{0, 0, "opacity", 1.0}}));
  EXPECT_TRUE(PhKeyEdits::paste(other, *copied, 0.0, onto(1)).empty());
  EXPECT_TRUE(PhKeyEdits::paste(other, *copied, 0.0, onto(-1)).empty());

  // Taken away, what is left is what was there.
  ASSERT_TRUE(PhKeyEdits::remove(timeline, {{0, 0, "position", 3.0},
                                            {0, 0, "position", 4.0},
                                            {0, 0, "opacity", 4.0}}));
  EXPECT_EQ(PhKeyEdits::toText(PhKeyEdits::copy(timeline, all)),
            PhKeyEdits::toText(PhKeyEdits::copy(before, all)));
  EXPECT_EQ(channelOf(timeline, "position", 0).keys().size(), 2u);
  EXPECT_FALSE(PhKeyEdits::remove(timeline, {{0, 0, "position", 3.0}}));
}

// A key's slopes are by its clip's time.
TEST(PhKeyEdits, ACurveIsAsSteepWhereItIsPasted) {
  PhTimeline timeline;
  auto &track = timeline.addTrack(PhTimelineTrackKind::Animation);
  track.clips.push_back(clipAt(0.0, 0.0));
  track.clips[0].timeScale = 2.0;
  PhKeyframe steep(2.0, 1.0);
  steep.interp = PhKeyInterp::Bezier;
  steep.outTangent = 3.0;
  track.clips[0].animation.setKeyframe("level", "float", 0, steep);
  const PhTimeline copied = PhKeyEdits::copy(timeline, {{0, 0, "level", 2.0}});
  EXPECT_EQ(copied.tracks()[0]
                .clips[0]
                .animation.tracks()[0]
                .channels()[0]
                .keys()[0]
                .outTangent,
            6.0);
  PhKeyEdits::paste(timeline, copied, 4.0,
                    [](PhTimeline &, PhTimelineTrack &) { return 0; });
  EXPECT_EQ(channelOf(timeline, "level", 0).keys()[1].outTangent, 3.0);
}

TEST(PhTimelineEdits, KeysAreDeletedAndTheirInterpolationSet) {
  PhTimeline timeline = animatedTimeline();

  ASSERT_TRUE(PhTimelineEdits::setKeyInterp(timeline, 0, 0, "position", 1.0,
                                            PhKeyInterp::Constant));
  EXPECT_EQ(channelOf(timeline, "position", 1).keys()[1].interp,
            PhKeyInterp::Constant);
  EXPECT_FALSE(PhTimelineEdits::setKeyInterp(timeline, 0, 0, "position", 1.0,
                                             PhKeyInterp::Constant));

  const Keys last{{0, 0, "position", 1.0}, {0, 0, "opacity", 1.0}};
  ASSERT_TRUE(PhKeyEdits::remove(timeline, last));
  EXPECT_EQ(channelOf(timeline, "position", 0).keys().size(), 1u);
  EXPECT_TRUE(channelOf(timeline, "opacity", 0).keys().empty());
  EXPECT_FALSE(PhKeyEdits::remove(timeline, last));
}

TEST(PhTimelineEdits, AKeyIsEasedIntoTheNext) {
  PhTimeline timeline = animatedTimeline();
  PhKeyEase ease;
  ease.easing = PhTweenEasing::EaseOutBounce;
  ASSERT_TRUE(PhTimelineEdits::setKeyInterp(timeline, 0, 0, "position", 0.0,
                                            PhKeyInterp::Eased, ease));
  for (size_t c = 0; c < 3; ++c)
    EXPECT_EQ(channelOf(timeline, "position", c).keys()[0].ease, ease);
  EXPECT_FALSE(PhTimelineEdits::setKeyInterp(timeline, 0, 0, "position", 0.0,
                                             PhKeyInterp::Eased, ease));
  ease.easing = PhTweenEasing::EaseInBack;
  EXPECT_TRUE(PhTimelineEdits::setKeyInterp(timeline, 0, 0, "position", 0.0,
                                            PhKeyInterp::Eased, ease));

  // It goes along where the key does.
  Keys first{{0, 0, "position", 0.0}};
  ASSERT_TRUE(PhKeyEdits::move(timeline, first, 0.5));
  EXPECT_EQ(channelOf(timeline, "position", 2).keys()[0].ease, ease);

  // Its handles are one channel's, across no farther than the two keys.
  ASSERT_TRUE(PhTimelineEdits::setKeyHandles(timeline, 0, 0, "position", 1, 0.5,
                                             {-0.5f, 1.5f}, {0.25f, -2.0f}));
  const PhKeyframe key = channelOf(timeline, "position", 1).keys()[0];
  EXPECT_EQ(key.interp, PhKeyInterp::Handles);
  EXPECT_EQ(key.ease.leave, PhVector2f(0.0f, 1.5f));
  EXPECT_EQ(key.ease.arrive, PhVector2f(0.25f, -2.0f));
  EXPECT_EQ(channelOf(timeline, "position", 0).keys()[0].interp,
            PhKeyInterp::Eased);
  EXPECT_FALSE(PhTimelineEdits::setKeyHandles(timeline, 0, 0, "position", 1,
                                              0.0, {0.0f, 0.0f}, {1.0f, 1.0f}));
}

TEST(PhTimelineEdits, ACurveDragMovesOneChannelsKey) {
  PhTimeline timeline = animatedTimeline();

  ASSERT_TRUE(PhTimelineEdits::moveChannelKey(timeline, 0, 0, "position", 1,
                                              1.0, 1.5, 7.0));
  EXPECT_DOUBLE_EQ(channelOf(timeline, "position", 1).keys()[1].time, 1.5);
  EXPECT_DOUBLE_EQ(channelOf(timeline, "position", 1).keys()[1].value, 7.0);
  EXPECT_DOUBLE_EQ(channelOf(timeline, "position", 0).keys()[1].time, 1.0);
  EXPECT_FALSE(PhTimelineEdits::moveChannelKey(timeline, 0, 0, "position", 3,
                                               1.0, 1.5, 7.0));
}

TEST(PhTimelineEdits, RemovingAPropertyTakesItOutOfEveryClip) {
  PhTimeline timeline = animatedTimeline();
  auto tracks = timeline.tracks();
  tracks[0].clips.push_back(tracks[0].clips[0]);
  timeline.setTracks(tracks);

  ASSERT_TRUE(PhTimelineEdits::removeProperty(timeline, 0, "position"));
  for (const auto &clip : timeline.tracks()[0].clips) {
    ASSERT_EQ(clip.animation.tracks().size(), 1u);
    EXPECT_EQ(clip.animation.tracks()[0].path(), "opacity");
  }
  EXPECT_FALSE(PhTimelineEdits::removeProperty(timeline, 0, "position"));
}

TEST(PhTimelineEdits, AMarkerSaysWhatTheTimelineDoesThere) {
  PhTimeline timeline;
  timeline.addTrack(PhTimelineTrackKind::Marker).clips = {
      clipAt(1.0, 0.0, "Again"), clipAt(2.0, 0.0, "Back")};
  timeline.addTrack(PhTimelineTrackKind::Audio).clips = {
      clipAt(0.0, 1.0, "file")};
  using Action = PhTimelineMarkerAction;
  ASSERT_TRUE(
      PhTimelineEdits::setMarkerAction(timeline, 0, 1, Action::Jump, "Again"));
  EXPECT_EQ(clipOf(timeline, 0, 1).action, Action::Jump);
  EXPECT_FALSE(
      PhTimelineEdits::setMarkerAction(timeline, 0, 1, Action::Jump, "Again"))
      << "nothing to undo";
  EXPECT_FALSE(
      PhTimelineEdits::setMarkerAction(timeline, 1, 0, Action::Pause, ""));
  EXPECT_FALSE(
      PhTimelineEdits::setMarkerAction(timeline, 0, 2, Action::Pause, ""));

  // Called something else, it is still where the other goes.
  ASSERT_TRUE(PhTimelineEdits::setClip(timeline, 0, 0, 1.0, 0.0, "Verse"));
  EXPECT_EQ(clipOf(timeline, 0, 1).jumpTo, "Verse");
  // Of two called the same the other one is.
  ASSERT_TRUE(PhTimelineEdits::duplicateClip(timeline, 0, 0));
  ASSERT_TRUE(PhTimelineEdits::setClip(timeline, 0, 2, 3.0, 0.0, "Copy"));
  EXPECT_EQ(clipOf(timeline, 0, 1).jumpTo, "Verse");

  ASSERT_TRUE(
      PhTimelineEdits::setMarkerAction(timeline, 0, 1, Action::Pause, "Verse"));
  EXPECT_EQ(clipOf(timeline, 0, 1).jumpTo, "") << "it jumps nowhere now";
}

TEST(PhTimelineEdits, OnlyAnAnimationTrackIsRecordedOn) {
  PhTimeline timeline = audioTimeline({});
  timeline.addTrack(PhTimelineTrackKind::Animation);
  EXPECT_FALSE(PhTimelineEdits::setTrackRecord(timeline, 0, true));
  EXPECT_TRUE(PhTimelineEdits::setTrackRecord(timeline, 1, true));
  EXPECT_TRUE(timeline.tracks()[1].record);
  EXPECT_FALSE(PhTimelineEdits::setTrackRecord(timeline, 1, true));
}

TEST(PhTimelineEdits, AClipIsPlayedFasterAndTakesUpAsMuch) {
  PhTimeline timeline = audioTimeline({clipAt(1.0, 4.0, "a")});
  EXPECT_TRUE(PhTimelineEdits::setClipSpeed(timeline, 0, 0, 2.0));
  EXPECT_EQ(clipOf(timeline, 0, 0).timeScale, 2.0);
  EXPECT_EQ(clipOf(timeline, 0, 0).footprint(), 4.0);
  EXPECT_FALSE(PhTimelineEdits::setClipSpeed(timeline, 0, 0, 2.0));
  EXPECT_FALSE(PhTimelineEdits::setClipSpeed(timeline, 0, 0, 0.0));
  EXPECT_FALSE(PhTimelineEdits::setClipSpeed(timeline, 0, 1, 2.0));
}

TEST(PhTimelineEdits, AFadeIsNoLongerThanItsClip) {
  PhTimeline timeline = audioTimeline({clipAt(1.0, 4.0, "a")});
  EXPECT_TRUE(PhTimelineEdits::setClipFades(timeline, 0, 0, 0.5, 9.0));
  EXPECT_EQ(clipOf(timeline, 0, 0).fadeIn, 0.5);
  EXPECT_EQ(clipOf(timeline, 0, 0).fadeOut, 4.0);
  EXPECT_FALSE(PhTimelineEdits::setClipFades(timeline, 0, 0, 0.5, 4.0));
  EXPECT_FALSE(PhTimelineEdits::setClipFades(timeline, 0, 1, 1.0, 1.0));
}

TEST(PhTimelineEdits, AClipsFrontIsTrimmedAndWhatItPlaysStaysThere) {
  PhTimeline timeline = audioTimeline({clipAt(1.0, 4.0, "a")});
  EXPECT_TRUE(PhTimelineEdits::trimClip(timeline, 0, 0, 2.0));
  EXPECT_EQ(clipOf(timeline, 0, 0).start, 2.0);
  EXPECT_EQ(clipOf(timeline, 0, 0).duration, 3.0);
  EXPECT_EQ(clipOf(timeline, 0, 0).from, 1.0);
  // Drawn out again, no further than what it plays begins.
  EXPECT_TRUE(PhTimelineEdits::trimClip(timeline, 0, 0, 0.0));
  EXPECT_EQ(clipOf(timeline, 0, 0).start, 1.0);
  EXPECT_EQ(clipOf(timeline, 0, 0).duration, 4.0);
  EXPECT_EQ(clipOf(timeline, 0, 0).from, 0.0);
  EXPECT_FALSE(PhTimelineEdits::trimClip(timeline, 0, 0, 0.0));
  // What goes twice as fast has gone twice as far.
  EXPECT_TRUE(PhTimelineEdits::trimClip(timeline, 0, 0, 2.0, 2.0));
  EXPECT_EQ(clipOf(timeline, 0, 0).from, 2.0);
  // Never past its end.
  EXPECT_TRUE(PhTimelineEdits::trimClip(timeline, 0, 0, 9.0));
  EXPECT_GT(clipOf(timeline, 0, 0).duration, 0.0);
  EXPECT_LT(clipOf(timeline, 0, 0).start, 5.0);

  EXPECT_TRUE(PhTimelineEdits::setClipFrom(timeline, 0, 0, 0.5));
  EXPECT_FALSE(PhTimelineEdits::setClipFrom(timeline, 0, 0, 0.5));
  EXPECT_EQ(clipOf(timeline, 0, 0).from, 0.5);

  PhTimeline keyed = animatedTimeline();
  EXPECT_FALSE(PhTimelineEdits::trimClip(keyed, 0, 0, 0.5));
  EXPECT_FALSE(PhTimelineEdits::setClipFrom(keyed, 0, 0, 0.5));
}

TEST(PhTimelineEdits, TheMusicItIsArrangedToChangesOnlyWhenItIsAnother) {
  PhTimeline timeline = audioTimeline({clipAt(1.0, 4.0, "a")});
  EXPECT_FALSE(PhTimelineEdits::setBeats(timeline, 0.0, 4, 4, 0.0));
  EXPECT_TRUE(PhTimelineEdits::setBeats(timeline, 120.0, 3, 4, 0.5));
  EXPECT_EQ(timeline.tempo(), 120.0);
  EXPECT_EQ(timeline.beatsPerBar(), 3);
  EXPECT_EQ(timeline.firstBar(), 0.5);
  EXPECT_FALSE(PhTimelineEdits::setBeats(timeline, 120.0, 3, 4, 0.5));
  EXPECT_TRUE(PhTimelineEdits::setBeats(timeline, 5000.0, 3, 4, 0.5));
  EXPECT_FALSE(PhTimelineEdits::setBeats(timeline, 6000.0, 3, 4, 0.5))
      << "as fast as it goes already";
  EXPECT_EQ(clipOf(timeline, 0, 0).start, 1.0) << "nothing moves";
}
