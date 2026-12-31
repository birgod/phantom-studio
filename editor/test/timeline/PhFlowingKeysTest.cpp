#include "timeline/PhFlowingKeys.hpp"

#include "timeline/PhKeyEdits.hpp"
#include <animation/PhTimeline.hpp>

#include <cmath>
#include <vector>

#include <gtest/gtest.h>

namespace {

using PhKeyEdits::Keys;

struct At {
  double time;
  double value;
};

// One track each with a clip from the start on.
class PhFlowingKeysTest : public ::testing::Test {
protected:
  int add(const char *path, const std::vector<At> &keys) {
    PhTimelineTrack &track =
        timeline.addTrack(PhTimelineTrackKind::Animation, path);
    track.clips.emplace_back();
    auto &property = track.clips[0].animation.track(path, "float");
    property.ensureChannels(1);
    for (const At &key : keys)
      property.channel(0).insertKey({key.time, key.value, PhKeyInterp::Linear});
    return static_cast<int>(timeline.tracks().size()) - 1;
  }
  // One that goes round from `begin` on, `round` at a time.
  int flow(double begin, double round) {
    const int track = add("flows", {{begin, 0.0}, {begin + 4.0, round}});
    PhFlowingKeys::note(property(track), begin, begin + 4.0, round);
    return track;
  }
  PhTimelineClip &clip(int track) {
    return timeline.track(static_cast<size_t>(track)).clips[0];
  }
  PhAnimationTrack &property(int track) {
    return *clip(track).animation.findTrack("flows");
  }
  std::vector<PhKeyframe> keysOf(int track) {
    return property(track).channels()[0].keys();
  }
  void expectEnd(int track, double time, double value) {
    EXPECT_NEAR(keysOf(track).back().time, time, 1e-6);
    EXPECT_NEAR(keysOf(track).back().value, value, 1e-6);
  }
  Keys both(int track) {
    Keys keys;
    for (const PhKeyframe &key : keysOf(track))
      keys.push_back({track, 0, "flows", key.time});
    return keys;
  }

  PhTimeline timeline;
};

} // namespace

TEST_F(PhFlowingKeysTest, TheyEndWhereTheTimelineDoes) {
  const int there = flow(0.0, 2.0), back = flow(2.0, -1.0);
  timeline.setDuration(12.0);
  Keys keys = both(there);
  ASSERT_TRUE(PhFlowingKeys::fit(timeline, &keys));
  expectEnd(there, 12.0, 6.0);
  expectEnd(back, 12.0, -3.0);
  EXPECT_EQ(keys[0].time, 0.0);
  EXPECT_NEAR(keys[1].time, 12.0, 1e-9) << "where that is now";
  EXPECT_FALSE(PhFlowingKeys::fit(timeline)) << "they do";
  timeline.setDuration(5.0);
  ASSERT_TRUE(PhFlowingKeys::fit(timeline));
  expectEnd(there, 5.0, 2.0);
  expectEnd(back, 5.0, -1.0);
  // Whatever it was in between, it is the same again.
  for (const double seconds : {6.0, 6.001, 7.3, 30.0, 2.5, 12.0}) {
    timeline.setDuration(seconds);
    PhFlowingKeys::fit(timeline);
    EXPECT_NEAR(keysOf(there).back().time, seconds, 1e-6);
    EXPECT_NEAR(std::remainder(keysOf(there).back().value, 2.0), 0.0, 1e-9);
    EXPECT_FALSE(PhFlowingKeys::fit(timeline)) << seconds;
  }
  expectEnd(there, 12.0, 6.0);
}

// Without a length it is as long as all else is, and as they need where there
// is nothing.
TEST_F(PhFlowingKeysTest, TheyMakeNoTimelineLonger) {
  const int track = flow(1.0, 2.0);
  EXPECT_FALSE(PhFlowingKeys::fit(timeline)) << "one round";
  const int other = add("opacity", {{0.0, 0.0}, {9.0, 1.0}});
  ASSERT_TRUE(PhFlowingKeys::fit(timeline));
  expectEnd(track, 9.0, 4.0);
  EXPECT_NEAR(timeline.effectiveDuration(), 9.0, 1e-9);
  timeline.track(static_cast<size_t>(other)).clips.clear();
  ASSERT_TRUE(PhFlowingKeys::fit(timeline));
  expectEnd(track, 5.0, 2.0);

  // One that begins later has a round there, and the first goes on for that.
  const int later = flow(5.0, 1.0);
  ASSERT_TRUE(PhFlowingKeys::fit(timeline));
  expectEnd(later, 8.0, 1.0);
  expectEnd(track, 8.0, 4.0);
  EXPECT_FALSE(PhFlowingKeys::fit(timeline));
}

TEST_F(PhFlowingKeysTest, AClipOfItsOwnLengthEndsThem) {
  timeline.setDuration(20.0);
  const int cut = flow(0.0, 2.0), fast = flow(1.0, 2.0), late = flow(0.0, 2.0);
  clip(cut).duration = 6.0;
  clip(fast).timeScale = 2.0;
  clip(late).start = 8.0;
  ASSERT_TRUE(PhFlowingKeys::fit(timeline));
  EXPECT_NEAR(keysOf(cut).back().time, 6.0, 1e-6);
  EXPECT_EQ(clip(cut).duration, 6.0);
  EXPECT_NEAR(keysOf(fast).back().time, 40.0, 1e-6) << "by the clip's time";
  EXPECT_NEAR(keysOf(fast).back().value, 10.0, 1e-6) << "as fast to be seen";
  EXPECT_NEAR(keysOf(late).back().time, 12.0, 1e-6);
  EXPECT_FALSE(PhFlowingKeys::fit(timeline));
}

// What somebody changed is theirs.
TEST_F(PhFlowingKeysTest, KeysThatWereChangedStay) {
  timeline.setDuration(8.0);
  const int moved = flow(0.0, 2.0), quick = flow(0.0, 2.0),
            along = flow(0.0, 2.0), more = flow(0.0, 2.0);
  PhFlowingKeys::fit(timeline);
  Keys last{both(moved)[1]};
  ASSERT_TRUE(PhKeyEdits::move(timeline, last, -2.0));
  Keys all = both(quick);
  ASSERT_TRUE(PhKeyEdits::stretch(timeline, all, 0.0, 0.5));
  // Together they are still what they were.
  all = both(along);
  ASSERT_TRUE(PhKeyEdits::move(timeline, all, 3.0));
  property(more).channel(0).insertKey({9.0, 0.0, PhKeyInterp::Linear});
  ASSERT_TRUE(PhFlowingKeys::fit(timeline));
  expectEnd(moved, 6.0, 4.0);
  expectEnd(quick, 4.0, 4.0);
  EXPECT_NEAR(keysOf(along)[0].time, 3.0, 1e-6);
  expectEnd(along, 8.0, 2.0);
  EXPECT_EQ(keysOf(more).size(), 3u);
  EXPECT_NEAR(keysOf(more)[1].time, 8.0, 1e-6);
  timeline.setDuration(16.0);
  ASSERT_TRUE(PhFlowingKeys::fit(timeline));
  expectEnd(moved, 6.0, 4.0);
  expectEnd(quick, 4.0, 4.0);
  EXPECT_NEAR(keysOf(along).back().time, 16.0, 1e-6);
  EXPECT_NEAR(keysOf(more)[1].time, 8.0, 1e-6);
}

TEST_F(PhFlowingKeysTest, CopiedTheyFlowWhereTheyArePut) {
  timeline.setDuration(12.0);
  const int track = flow(0.0, 2.0);
  PhFlowingKeys::fit(timeline);
  const auto text = PhKeyEdits::toText(PhKeyEdits::copy(timeline, both(track)));
  const auto copied = PhKeyEdits::fromText(text);
  ASSERT_TRUE(copied);
  PhTimeline source = timeline;
  timeline = {};
  timeline.setDuration(10.0);
  const auto on = [](PhTimeline &to, PhTimelineTrack &) {
    to.addTrack(PhTimelineTrackKind::Animation);
    return static_cast<int>(to.tracks().size()) - 1;
  };
  const Keys pasted = PhKeyEdits::paste(timeline, *copied, 4.0, on);
  ASSERT_EQ(pasted.size(), 2u);
  EXPECT_NEAR(pasted[1].time, 10.0, 1e-6);
  expectEnd(0, 10.0, 4.0);
  EXPECT_EQ(timeline.effectiveDuration(), 10.0);

  // One of them by itself is a key.
  PhKeyEdits::paste(
      timeline, PhKeyEdits::copy(source, {{track, 0, "flows", 0.0}}), 4.0, on);
  EXPECT_EQ(keysOf(1).size(), 1u);
}
