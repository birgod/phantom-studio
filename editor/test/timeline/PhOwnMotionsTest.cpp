#include "timeline/PhOwnMotions.hpp"

#include "timeline/PhMotionPresets.hpp"
#include "timeline/PhTimelineEdits.hpp"
#include <animation/PhTimeline.hpp>
#include <os/PhFilePath.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;
using PhMotionPresets::Subject;

// A layer of 200 by 100 with its middle there, in a canvas of 1920 by 1080.
Subject layerAt(double x, double y, double opacity, double size) {
  Subject subject;
  subject.opacity = {"opacity", "float", {opacity}};
  subject.position = {"position", "Vector2f", {x, y}};
  subject.scale = {"scale", "Vector2f", {size, size}};
  subject.rotation = {"rotation", "float", {0.0}};
  subject.width = 200.0;
  subject.height = 100.0;
  subject.outside = {x + 100.0, 2020.0 - x, 1130.0 - y, y + 50.0};
  return subject;
}

PhTimeline withTrack() {
  PhTimeline timeline;
  timeline.addTrack(PhTimelineTrackKind::Animation, "Layer").target = "one";
  return timeline;
}

struct At {
  double time;
  std::vector<double> numbers;
};
void setKeys(PhTimeline &timeline, const char *path, const char *type,
             const std::vector<At> &keys,
             PhKeyInterp interp = PhKeyInterp::Auto) {
  auto tracks = timeline.tracks();
  if (tracks[0].clips.empty())
    tracks[0].clips.emplace_back();
  auto &property = tracks[0].clips[0].animation.track(path, type);
  property.ensureChannels(keys[0].numbers.size());
  for (const At &key : keys)
    for (size_t c = 0; c < key.numbers.size(); ++c)
      property.channel(c).insertKey({key.time, key.numbers[c], interp});
  timeline.setTracks(tracks);
}

PhKeyEdits::Keys allOf(const PhTimeline &timeline) {
  PhKeyEdits::Keys keys;
  for (const PhAnimationTrack &property :
       timeline.tracks()[0].clips[0].animation.tracks())
    for (const PhKeyframe &key : property.channels()[0].keys())
      keys.push_back({0, 0, property.path(), key.time});
  return keys;
}

double valueAt(const PhTimeline &timeline, const char *path, double time,
               size_t channel = 0) {
  const auto *property =
      timeline.tracks()[0].clips[0].animation.findTrack(path);
  return property ? property->channels()[channel].evaluate(time) : -1e9;
}

void put(PhTimeline &timeline, const PhTimeline &motion, double time,
         const Subject &on) {
  PhKeyEdits::paste(
      timeline, motion, time, [](PhTimeline &, PhTimelineTrack &) { return 0; },
      [&](const std::string &) { return on; });
}

class PhOwnMotionsTest : public ::testing::Test {
protected:
  void SetUp() override {
    top = fs::temp_directory_path() /
          (std::string("PhOwnMotionsTest_") +
           ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(top);
    userBefore = PhFilePath::userRoot();
    trashBefore = PhFilePath::trashRoot();
    PhFilePath::setUserRoot(top / "user");
    PhFilePath::setTrashRoot(top / "trash");
  }
  void TearDown() override {
    PhFilePath::setUserRoot(userBefore);
    PhFilePath::setTrashRoot(trashBefore);
    fs::remove_all(top);
  }
  fs::path top, userBefore, trashBefore;
};

} // namespace

// Keys somebody set are put by where the other thing is, with their last ones
// there or their first.
TEST_F(PhOwnMotionsTest, KeysOfAnySortAreAMotion) {
  PhTimeline timeline = withTrack();
  const std::vector<At> way{
      {1.0, {-100.0, 300.0}}, {2.0, {700.0, 500.0}}, {4.0, {500.0, 400.0}}};
  setKeys(timeline, "position", "Vector2f", way);
  setKeys(timeline, "opacity", "float", {{1.0, {0.0}}, {1.5, {0.8}}},
          PhKeyInterp::Linear);
  setKeys(timeline, "scale", "Vector2f", {{1.0, {2.0, 2.0}}});
  setKeys(timeline, "cornerRadius", "float", {{1.0, {3.0}}, {2.0, {9.0}}});
  const auto keys = allOf(timeline);
  const Subject here = layerAt(500.0, 400.0, 0.8, 2.0);
  const Subject other = layerAt(1500.0, 900.0, 0.4, 1.0);
  EXPECT_TRUE(PhOwnMotions::hasSides(timeline, keys));
  EXPECT_TRUE(PhOwnMotions::comesTo(timeline, keys, here));
  EXPECT_FALSE(
      PhOwnMotions::comesTo(timeline, keys, layerAt(-100.0, 300.0, 0.0, 2.0)));

  for (const bool comesTo : {true, false}) {
    SCOPED_TRACE(comesTo);
    const auto motion = PhOwnMotions::made(timeline, keys, comesTo);
    ASSERT_TRUE(motion);
    ASSERT_EQ(motion->tracks().size(), 1u);
    EXPECT_EQ(motion->tracks()[0].target, "") << "of nothing";
    EXPECT_EQ(motion->tracks()[0].name, "");
    PhTimeline to = withTrack();
    put(to, *motion, 3.0, other);
    const auto &own = way[comesTo ? 2 : 0].numbers;
    for (double time = 0.0; time < 3.0; time += 0.05) {
      for (size_t c : {0u, 1u})
        ASSERT_NEAR(valueAt(to, "position", 3.0 + time, c) -
                        other.position->numbers[c],
                    valueAt(timeline, "position", 1.0 + time, c) - own[c], 1e-6)
            << time;
      ASSERT_NEAR(valueAt(to, "opacity", 3.0 + time),
                  comesTo ? valueAt(timeline, "opacity", 1.0 + time) / 2.0
                          : 0.4 + valueAt(timeline, "opacity", 1.0 + time),
                  1e-6);
      ASSERT_NEAR(valueAt(to, "cornerRadius", 3.0 + time),
                  valueAt(timeline, "cornerRadius", 1.0 + time), 1e-6)
          << "as it was";
    }
    EXPECT_EQ(to.tracks()[0].clips[0].animation.findTrack("scale"), nullptr)
        << "nothing of it moved";
  }
  EXPECT_FALSE(
      PhOwnMotions::made(timeline, {{0, 0, "scale", 1.0}}, true).has_value());
  EXPECT_FALSE(PhOwnMotions::made(timeline, {}, true).has_value());
}

// One after another is tried in the same place, whatever its keys are like and
// however long it is, and the thing is where it was.
TEST_F(PhOwnMotionsTest, OneTakesThePlaceOfAnother) {
  const Subject here = layerAt(500.0, 400.0, 0.8, 1.0);
  PhTimeline comes = withTrack(), goes = withTrack(), loops = withTrack();
  setKeys(comes, "position", "Vector2f",
          {{0.0, {0.0, 0.0}}, {1.0, {300.0, 0.0}}, {3.0, {100.0, 50.0}}});
  setKeys(goes, "position", "Vector2f",
          {{0.0, {10.0, 0.0}}, {1.2, {0.0, 90.0}}, {2.5, {900.0, 0.0}}});
  setKeys(loops, "position", "Vector2f",
          {{0.0, {0.0, 0.0}}, {0.5, {0.0, 80.0}}, {2.0, {0.0, 0.0}}});
  const PhTimeline motions[] = {
      *PhOwnMotions::made(comes, allOf(comes), true),
      *PhOwnMotions::made(goes, allOf(goes), false),
      *PhOwnMotions::made(loops, allOf(loops), false)};
  const auto hereNow = [&](const PhTimeline &timeline, double time) {
    Subject now = here;
    now.position->own = now.position->numbers;
    for (size_t c : {0u, 1u})
      now.position->numbers[c] = valueAt(timeline, "position", time, c);
    return now;
  };
  for (size_t first = 0; first < 3; ++first)
    for (size_t second = 0; second < 3; ++second) {
      SCOPED_TRACE(std::to_string(first) + " then " + std::to_string(second));
      PhTimeline timeline = withTrack(), alone = withTrack();
      put(timeline, motions[first], 1.0, here);
      put(timeline, motions[second], 1.0, hereNow(timeline, 1.0));
      put(alone, motions[second], 1.0, here);
      const double end = second == 0 ? 4.0 : second == 1 ? 3.5 : 3.0;
      for (double time = 1.0; time <= end; time += 0.05)
        for (size_t c : {0u, 1u})
          ASSERT_NEAR(valueAt(timeline, "position", time, c),
                      valueAt(alone, "position", time, c), 1e-6)
              << time;
      ASSERT_EQ(timeline.tracks()[0]
                    .clips[0]
                    .animation.findTrack("position")
                    ->replaced()
                    .size(),
                1u);
      // Again, and one of those there are in its place.
      put(timeline, motions[second], 1.0, hereNow(timeline, 1.0));
      EXPECT_EQ(timeline.tracks()[0]
                    .clips[0]
                    .animation.findTrack("position")
                    ->replaced()
                    .size(),
                1u);
      PhMotionPresets::put(timeline, 0, 1.0,
                           *PhMotionPresets::find("slideInLeft"),
                           hereNow(timeline, 1.0));
      EXPECT_NEAR(valueAt(timeline, "position", 1.0), 300.0, 1e-6);
      EXPECT_NEAR(valueAt(timeline, "position", 1.5), 500.0, 1e-6);
      EXPECT_NEAR(valueAt(timeline, "position", 9.0), 500.0, 1e-6);
    }
  // What went out comes back to where it was.
  PhTimeline timeline = withTrack();
  put(timeline, motions[1], 0.0, here);
  put(timeline, motions[0], 5.0, hereNow(timeline, 5.0));
  EXPECT_NEAR(valueAt(timeline, "position", 9.0), 500.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 9.0, 1), 400.0, 1e-6);
}

// One that was put and changed is that still, with all that was done to it.
TEST_F(PhOwnMotionsTest, OneThatWasChangedIsSaved) {
  const Subject here = layerAt(500.0, 400.0, 0.8, 1.0);
  const Subject other = layerAt(1500.0, 900.0, 0.4, 1.0);
  PhTimeline timeline = withTrack();
  const auto keys = PhMotionPresets::put(
      timeline, 0, 0.0, *PhMotionPresets::find("flyInLeft"), here);
  PhKeyEdits::Keys last{keys[1]};
  ASSERT_TRUE(PhKeyEdits::move(timeline, last, 1.4));
  EXPECT_FALSE(PhOwnMotions::hasSides(timeline, allOf(timeline)));
  std::string error;
  const std::string id = PhOwnMotions::save(
      *PhOwnMotions::made(timeline, allOf(timeline), false), "Long", error);
  ASSERT_NE(id, "") << error;
  const auto motion = PhOwnMotions::read(id);
  ASSERT_TRUE(motion);
  PhTimeline to = withTrack();
  put(to, *motion, 1.0, other);
  EXPECT_NEAR(valueAt(to, "position", 1.0), -120.0, 1e-6) << "outside";
  EXPECT_NEAR(valueAt(to, "position", 3.0), 1500.0, 1e-6);
  EXPECT_LT(valueAt(to, "position", 2.0), 1499.0) << "as slow as it is made";

  // A hop with a key changed is keys, which start from where it is.
  PhTimeline hops = withTrack();
  const auto hop =
      PhMotionPresets::put(hops, 0, 0.0, *PhMotionPresets::find("hop"), here);
  ASSERT_TRUE(PhKeyEdits::raise(hops, {hop[1]}, 0, "position", 1, 100.0));
  EXPECT_TRUE(PhOwnMotions::hasSides(hops, allOf(hops)));
  EXPECT_FALSE(PhOwnMotions::comesTo(hops, allOf(hops), here));
  PhTimeline higher = withTrack();
  put(higher, *PhOwnMotions::made(hops, allOf(hops), false), 1.0, other);
  EXPECT_NEAR(valueAt(higher, "position", 1.0 + hop[1].time, 1), 1040.0, 1e-6);
  EXPECT_NEAR(valueAt(higher, "position", 1.0, 1), 900.0, 1e-6);
  EXPECT_NEAR(valueAt(higher, "position", 9.0, 1), 900.0, 1e-6);
}

TEST_F(PhOwnMotionsTest, TheyAreFilesOfTheUser) {
  PhTimeline timeline = withTrack();
  setKeys(timeline, "position", "Vector2f",
          {{0.0, {0.0, 0.0}}, {1.0, {1.0 / 3.0, 50.0}}});
  const PhTimeline motion =
      *PhOwnMotions::made(timeline, allOf(timeline), true);
  EXPECT_TRUE(PhOwnMotions::all().empty()) << "there is no folder even";
  EXPECT_FALSE(PhOwnMotions::has("Whoosh"));
  std::string error;
  EXPECT_EQ(PhOwnMotions::save(motion, " .. ", error), "");
  EXPECT_NE(error, "");
  const std::string id = PhOwnMotions::save(motion, " Whoosh ", error);
  ASSERT_NE(id, "") << error;
  ASSERT_NE(PhOwnMotions::save(motion, "a/b: \xE5\x8B\x95\xE3\x81\x8D", error),
            "")
      << error;
  EXPECT_TRUE(PhOwnMotions::has("Whoosh"));
  auto all = PhOwnMotions::all();
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0].name, "a/b: \xE5\x8B\x95\xE3\x81\x8D");
  EXPECT_EQ(all[1].name, "Whoosh");
  EXPECT_EQ(all[1].id, id);
  const auto read = PhOwnMotions::read(id);
  ASSERT_TRUE(read);
  EXPECT_EQ(PhKeyEdits::toText(*read), PhKeyEdits::toText(motion));

  // The one there was is in the trash, as is one that is removed.
  const auto trashed = [&] {
    std::error_code none;
    int count = 0;
    for (const auto &each : fs::directory_iterator(top / "trash", none)) {
      (void)each;
      ++count;
    }
    return count;
  };
  ASSERT_EQ(PhOwnMotions::save(motion, "Whoosh", error), id) << error;
  EXPECT_EQ(PhOwnMotions::all().size(), 2u);
  EXPECT_EQ(trashed(), 1);
  EXPECT_TRUE(PhOwnMotions::remove(id));
  EXPECT_EQ(PhOwnMotions::all().size(), 1u);
  EXPECT_EQ(trashed(), 2);
  EXPECT_FALSE(PhOwnMotions::read(id).has_value());

  // Nothing but its own files, and none that is something else.
  const fs::path outside = top / "outside.motion";
  std::ofstream(outside) << "name = \"x\"\n[motion]\n";
  std::ofstream(top / "user/motions/broken.motion") << "[motion";
  std::ofstream(top / "user/motions/empty.motion") << "[motion]\n";
  std::ofstream(top / "user/motions/notes.txt") << "name = \"x\"\n";
  EXPECT_FALSE(PhOwnMotions::remove(PhFilePath::toUtf8(outside)));
  EXPECT_FALSE(PhOwnMotions::read(PhFilePath::toUtf8(outside)).has_value());
  EXPECT_FALSE(PhOwnMotions::remove(
      PhFilePath::toUtf8(top / "user/motions/../../outside.motion")));
  EXPECT_TRUE(fs::exists(outside));
  for (const char *name : {"broken.motion", "empty.motion", "notes.txt"})
    EXPECT_FALSE(
        PhOwnMotions::read(PhFilePath::toUtf8(top / "user/motions" / name))
            .has_value())
        << name;
}
