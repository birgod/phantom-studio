#include "timeline/PhMotionPresets.hpp"

#include "timeline/PhReplaced.hpp"
#include "timeline/PhTimelineEdits.hpp"
#include <animation/PhTimeline.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using PhMotionPresets::Preset;
using PhMotionPresets::Subject;

// A layer of 200 by 100 with its middle at (500, 400) from the lower left
// corner of a canvas of 1920 by 1080.
Subject layer() {
  Subject subject;
  subject.opacity = {"opacity", "float", {0.8}};
  subject.position = {"position", "Vector2f", {500.0, 400.0}};
  subject.scale = {"scale", "Vector2f", {2.0, 1.0}};
  subject.rotation = {"rotation", "float", {30.0}};
  subject.width = 200.0;
  subject.height = 100.0;
  subject.outside = {600.0, 1520.0, 730.0, 450.0};
  return subject;
}

PhTimeline withTrack() {
  PhTimeline timeline;
  timeline.addTrack(PhTimelineTrackKind::Animation, "Layer");
  return timeline;
}

const Preset &preset(const char *id) {
  const Preset *found = PhMotionPresets::find(id);
  EXPECT_NE(found, nullptr) << id;
  return *found;
}

const std::vector<PhKeyframe> &keysOf(const PhTimeline &timeline,
                                      const std::string &path,
                                      size_t channel = 0) {
  static const std::vector<PhKeyframe> none;
  const auto *property =
      timeline.tracks()[0].clips[0].animation.findTrack(path);
  return property ? property->channels()[channel].keys() : none;
}

double valueAt(const PhTimeline &timeline, const std::string &path, double time,
               size_t channel = 0) {
  const PhTimelineClip &clip = timeline.tracks()[0].clips[0];
  return clip.animation.findTrack(path)->channels()[channel].evaluate(
      clip.localTime(time));
}

// The subject as the timeline has it at a time: what is read of it there.
Subject layerAt(const PhTimeline &timeline, double time) {
  Subject subject = layer();
  for (auto *value :
       {&subject.opacity, &subject.position, &subject.scale, &subject.rotation})
    if (!keysOf(timeline, (*value)->path).empty())
      for (size_t c = 0; c < (*value)->numbers.size(); ++c)
        (*value)->numbers[c] = valueAt(timeline, (*value)->path, time, c);
  // It is out of the picture by as much as it has moved.
  const Subject still = layer();
  const double x = subject.position->numbers[0] - still.position->numbers[0];
  const double y = subject.position->numbers[1] - still.position->numbers[1];
  subject.outside = {600.0 + x, 1520.0 - x, 730.0 - y, 450.0 + y};
  return subject;
}

PhKeyEdits::Keys put(PhTimeline &timeline, double time, const char *id) {
  const Subject now =
      timeline.tracks()[0].clips.empty() ? layer() : layerAt(timeline, time);
  return PhMotionPresets::put(timeline, 0, time, preset(id), now);
}

} // namespace

// Each begins and ends as its kind says, whatever it does between.
TEST(PhMotionPresets, EachComesInGoesOutOrEndsAsItWas) {
  std::set<std::string> ids;
  for (const Preset &each : PhMotionPresets::all()) {
    const std::string id = each.id;
    SCOPED_TRACE(id);
    EXPECT_TRUE(ids.insert(id).second) << "twice";
    ASSERT_TRUE(PhMotionPresets::takes(layer(), each));
    PhTimeline timeline = withTrack();
    const auto keys = PhMotionPresets::put(timeline, 0, 1.0, each, layer());
    ASSERT_GE(keys.size(), 2u);
    const double end = 1.0 + each.seconds;
    const Subject rest = layer();
    bool isOtherFirst = false, isOtherLast = false;
    for (const auto *value :
         {&rest.opacity, &rest.position, &rest.scale, &rest.rotation}) {
      const std::string &path = (*value)->path;
      if (keysOf(timeline, path).empty())
        continue;
      EXPECT_DOUBLE_EQ(keysOf(timeline, path).front().time, 1.0);
      EXPECT_NEAR(keysOf(timeline, path).back().time, end, 1e-9);
      for (size_t c = 0; c < (*value)->numbers.size(); ++c) {
        const double was = (*value)->numbers[c];
        isOtherFirst |= std::abs(valueAt(timeline, path, 1.0, c) - was) > 1e-6;
        isOtherLast |= std::abs(valueAt(timeline, path, end, c) - was) > 1e-6;
      }
    }
    using enum PhMotionPresets::Kind;
    const auto kind = each.kind;
    EXPECT_EQ(isOtherFirst, kind == In);
    // All the way round is as it was, by another number.
    EXPECT_EQ(isOtherLast, kind == Out || id == "turn");
  }
  EXPECT_EQ(PhMotionPresets::find("nothing"), nullptr);
}

TEST(PhMotionPresets, OneIsOrdinaryEasedKeys) {
  PhTimeline timeline = withTrack();
  const auto keys = put(timeline, 2.0, "popIn");
  ASSERT_EQ(keys.size(), 2u);
  EXPECT_EQ(keys[0], (PhKeyEdits::Key{0, 0, "scale", 2.0}));
  EXPECT_EQ(keys[1], (PhKeyEdits::Key{0, 0, "scale", 2.5}));
  for (size_t c : {0u, 1u}) {
    const auto &scale = keysOf(timeline, "scale", c);
    ASSERT_EQ(scale.size(), 2u);
    EXPECT_EQ(scale[0].interp, PhKeyInterp::Eased);
    EXPECT_EQ(scale[0].ease.easing, PhTweenEasing::EaseOutBack);
    EXPECT_DOUBLE_EQ(scale[0].value, 0.0);
    EXPECT_DOUBLE_EQ(scale[1].value, c == 0 ? 2.0 : 1.0) << "as wide as it was";
    EXPECT_EQ(scale[1].interp, PhKeyInterp::Auto);
  }
  // Past where it ends, on the way.
  EXPECT_GT(valueAt(timeline, "scale", 2.3), 2.05);
}

// From beside where it is: by its own size, or out of the picture.
TEST(PhMotionPresets, OneThatMovesKnowsHowFar) {
  const auto start = [](const char *id, const Subject &subject) {
    PhTimeline timeline = withTrack();
    PhMotionPresets::put(timeline, 0, 0.0, preset(id), subject);
    return std::pair(valueAt(timeline, "position", 0.0, 0),
                     valueAt(timeline, "position", 0.0, 1));
  };
  using At = std::pair<double, double>;
  EXPECT_EQ(start("slideInLeft", layer()), At(300.0, 400.0));
  EXPECT_EQ(start("slideInRight", layer()), At(700.0, 400.0));
  EXPECT_EQ(start("slideInTop", layer()), At(500.0, 500.0));
  EXPECT_EQ(start("slideInBottom", layer()), At(500.0, 300.0));
  // With a tenth of its size over.
  EXPECT_EQ(start("flyInLeft", layer()), At(-120.0, 400.0));
  EXPECT_EQ(start("flyInRight", layer()), At(2040.0, 400.0));
  EXPECT_EQ(start("flyInTop", layer()), At(500.0, 1140.0));
  EXPECT_EQ(start("flyInBottom", layer()), At(500.0, -60.0));

  // In a parent that is turned to the right by a quarter and twice as big, to
  // the right of the picture is up in it.
  Subject turned = layer();
  turned.right = {0.0, 0.5, 0.0};
  turned.up = {-0.5, 0.0, 0.0};
  EXPECT_EQ(start("slideInLeft", turned), At(500.0, 300.0));
  EXPECT_EQ(start("flyInTop", turned), At(130.0, 400.0));

  // In no canvas there is no outside.
  Subject free = layer();
  free.outside.reset();
  EXPECT_FALSE(PhMotionPresets::takes(free, preset("flyInLeft")));
  EXPECT_TRUE(PhMotionPresets::takes(free, preset("slideInLeft")));
  free.opacity.reset();
  EXPECT_FALSE(PhMotionPresets::takes(free, preset("slideInLeft")));
  EXPECT_TRUE(PhMotionPresets::takes(free, preset("popIn")));
  PhTimeline timeline = withTrack();
  EXPECT_TRUE(
      PhMotionPresets::put(timeline, 0, 0.0, preset("fadeIn"), free).empty());
  EXPECT_TRUE(timeline.tracks()[0].clips.empty());
}

// One after another is tried in the same place, where the thing is not to be
// seen for the one before.
TEST(PhMotionPresets, OneTakesThePlaceOfAnother) {
  PhTimeline timeline = withTrack();
  put(timeline, 1.0, "fadeIn");
  put(timeline, 1.0, "slideInLeft");
  ASSERT_EQ(keysOf(timeline, "opacity").size(), 2u);
  EXPECT_DOUBLE_EQ(valueAt(timeline, "opacity", 1.0), 0.0);
  EXPECT_DOUBLE_EQ(valueAt(timeline, "opacity", 1.5), 0.8);
  // A longer one, and a shorter again.
  put(timeline, 1.0, "dropIn");
  ASSERT_EQ(keysOf(timeline, "position").size(), 2u);
  EXPECT_NEAR(keysOf(timeline, "position")[1].time, 1.9, 1e-9);
  put(timeline, 1.0, "flyInRight");
  ASSERT_EQ(keysOf(timeline, "position").size(), 2u);
  EXPECT_NEAR(keysOf(timeline, "position")[1].time, 1.6, 1e-9);
  EXPECT_NEAR(valueAt(timeline, "position", 1.0, 0), 2040.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 1.0, 1), 400.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 3.0, 0), 500.0, 1e-6);

  // From half way of one, and from before it.
  put(timeline, 1.25, "fadeIn");
  EXPECT_DOUBLE_EQ(valueAt(timeline, "opacity", 1.2), 0.0);
  EXPECT_DOUBLE_EQ(valueAt(timeline, "opacity", 1.75), 0.8);
  PhTimeline later = withTrack();
  put(later, 3.0, "fadeIn");
  put(later, 1.0, "blink");
  EXPECT_DOUBLE_EQ(valueAt(later, "opacity", 1.0), 0.8);
  EXPECT_EQ(keysOf(later, "opacity").size(), 7u) << "what is later is kept";
}

// What went out is gone until something has it back, and that knows what it
// was.
TEST(PhMotionPresets, WhatWentOutComesBackAsItWas) {
  PhTimeline timeline = withTrack();
  put(timeline, 0.0, "flyInLeft");
  put(timeline, 2.0, "flyOutLeft");
  put(timeline, 4.0, "flyInRight");
  put(timeline, 6.0, "flyOutTop");
  EXPECT_NEAR(valueAt(timeline, "position", 0.0), -120.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 1.5), 500.0, 1e-6);
  // Not across the picture meanwhile.
  EXPECT_NEAR(valueAt(timeline, "position", 2.6), -120.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 3.9), -120.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 4.0), 2040.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 5.0), 500.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 5.0, 1), 400.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 9.0, 1), 1140.0, 1e-6);

  // One that came in and is to come in again is there until then, and is what
  // it was for all that is put between the two.
  PhTimeline twice = withTrack();
  put(twice, 0.0, "popIn");
  put(twice, 4.0, "popIn");
  EXPECT_DOUBLE_EQ(valueAt(twice, "scale", 3.9), 2.0);
  EXPECT_DOUBLE_EQ(valueAt(twice, "scale", 4.0), 0.0);
  put(twice, 2.0, "pulse");
  EXPECT_DOUBLE_EQ(valueAt(twice, "scale", 2.0), 2.0);
  EXPECT_NEAR(valueAt(twice, "scale", 2.3), 2.3, 1e-9);
  EXPECT_DOUBLE_EQ(valueAt(twice, "scale", 5.0), 2.0);
}

// What is under way goes as it did until another begins, which goes on from
// there to where it would have ended by itself.
TEST(PhMotionPresets, OneGoesOnFromTheMiddleOfAnother) {
  const Subject rest = layer();
  const auto same = [](const PhTimeline &was, const PhTimeline &is,
                       const std::string &path, double from, double until) {
    for (int i = 0; i < 100; ++i)
      for (size_t c : {0u, 1u}) {
        const double time = from + (until - from) * i / 100.0;
        EXPECT_NEAR(valueAt(is, path, time, c), valueAt(was, path, time, c),
                    1.0)
            << path << " at " << time;
      }
  };
  for (const char *first : {"flyInLeft", "dropIn", "hop", "shake"})
    for (const char *then : {"hop", "shake", "flyOutTop", "slideOutLeft"}) {
      SCOPED_TRACE(std::string(first) + ", " + then);
      PhTimeline timeline = withTrack();
      put(timeline, 1.0, first);
      const PhTimeline was = timeline;
      put(timeline, 1.2, then);
      same(was, timeline, "position", 1.0, 1.2);
      for (size_t c : {0u, 1u}) {
        EXPECT_NEAR(valueAt(timeline, "position", 1.2, c),
                    valueAt(was, "position", 1.2, c), 1e-6);
        // Where it would be without the first.
        PhTimeline alone = withTrack();
        put(alone, 1.2, then);
        EXPECT_NEAR(valueAt(timeline, "position", 3.0, c),
                    valueAt(alone, "position", 3.0, c), 1e-6);
      }
    }

  // Another one tried there instead of the second.
  PhTimeline timeline = withTrack();
  put(timeline, 1.0, "flyInLeft");
  const PhTimeline was = timeline;
  for (const char *then : {"hop", "shake", "hop"}) {
    put(timeline, 1.2, then);
    same(was, timeline, "position", 1.0, 1.2);
    EXPECT_NEAR(valueAt(timeline, "position", 3.0), rest.position->numbers[0],
                1e-6);
  }

  // One that comes in does so at once, and what was before it is not held.
  timeline = withTrack();
  put(timeline, 1.0, "hop");
  const PhTimeline hop = timeline;
  put(timeline, 1.2, "flyInLeft");
  same(hop, timeline, "position", 1.0, 1.198);
  EXPECT_NEAR(valueAt(timeline, "position", 1.2), -120.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 1.2, 1), 400.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 3.0), 500.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 3.0, 1), 400.0, 1e-6);

  // Gone in the middle of coming in, it does not come back from outside.
  timeline = withTrack();
  put(timeline, 1.0, "flyInLeft");
  put(timeline, 1.4, "flyOutTop");
  const double there = valueAt(timeline, "position", 1.4);
  put(timeline, 4.0, "hop");
  EXPECT_NEAR(valueAt(timeline, "position", 4.0), there, 1e-6);
}

// Nor does it stay where it turned, if its own place is known.
TEST(PhMotionPresets, WhatWentOutBeforeItWasInComesBackToItsPlace) {
  const auto putOwn = [](PhTimeline &timeline, double time, const char *id,
                         std::vector<double> own = {500.0, 400.0}) {
    Subject subject =
        timeline.tracks()[0].clips.empty() ? layer() : layerAt(timeline, time);
    subject.position->own = std::move(own);
    PhMotionPresets::put(timeline, 0, time, preset(id), subject);
  };
  for (const char *first : {"flyInLeft", "slideInBottom", "dropIn"})
    for (const char *then : {"hop", "shake", "flyInRight", "slideInTop"}) {
      SCOPED_TRACE(std::string(first) + ", " + then);
      PhTimeline timeline = withTrack();
      putOwn(timeline, 1.0, first);
      putOwn(timeline, 1.25, "flyOutTop");
      const PhTimeline was = timeline;
      EXPECT_NEAR(valueAt(timeline, "position", 3.0, 1), 1140.0, 1e-6);
      putOwn(timeline, 4.0, then);
      EXPECT_NEAR(valueAt(timeline, "position", 9.0, 0), 500.0, 1e-6);
      EXPECT_NEAR(valueAt(timeline, "position", 9.0, 1), 400.0, 1e-6);
      for (double time = 1.0; time < 3.9; time += 0.05)
        EXPECT_NEAR(valueAt(timeline, "position", time, 1),
                    valueAt(was, "position", time, 1), 1.0)
            << time;
    }

  // Another way out tried instead, from the same place and from further on.
  for (const double time : {1.25, 1.4}) {
    PhTimeline timeline = withTrack();
    putOwn(timeline, 1.0, "flyInLeft");
    const PhTimeline in = timeline;
    putOwn(timeline, 1.25, "flyOutTop");
    putOwn(timeline, time, "flyOutRight");
    for (double at = 1.0; at < 1.25; at += 0.01)
      EXPECT_NEAR(valueAt(timeline, "position", at),
                  valueAt(in, "position", at), 1.0);
    EXPECT_NEAR(valueAt(timeline, "position", time),
                valueAt(in, "position", 1.25), 1e-6);
    EXPECT_NEAR(valueAt(timeline, "position", 3.0), 2040.0, 1e-6);
    EXPECT_NEAR(valueAt(timeline, "position", 3.0, 1), 400.0, 1e-6);
  }

  // It is not its own place where keys have it elsewhere.
  PhTimeline moved = withTrack();
  auto tracks = moved.tracks();
  auto &position =
      tracks[0].clips.emplace_back().animation.track("position", "Vector2f");
  position.ensureChannels(2);
  position.channel(0).insertKey({0.0, 800.0});
  position.channel(1).insertKey({0.0, 300.0});
  moved.setTracks(tracks);
  putOwn(moved, 1.0, "slideInLeft");
  EXPECT_NEAR(valueAt(moved, "position", 2.0), 800.0, 1e-6);
  putOwn(moved, 1.25, "flyOutTop");
  const double turned = valueAt(moved, "position", 1.25);
  putOwn(moved, 4.0, "hop");
  EXPECT_NEAR(valueAt(moved, "position", 9.0), turned, 1e-6);

  // One that was all there is back where the keys have it.
  PhTimeline all = withTrack();
  putOwn(all, 1.0, "flyInLeft", {0.0, 0.0});
  putOwn(all, 1.6, "flyOutTop", {0.0, 0.0});
  putOwn(all, 4.0, "hop", {0.0, 0.0});
  EXPECT_NEAR(valueAt(all, "position", 9.0), 500.0, 1e-6);
  EXPECT_NEAR(valueAt(all, "position", 9.0, 1), 400.0, 1e-6);
}

// By more keys, where one way eases in and out.
TEST(PhMotionPresets, OneGoesOnFromAMoveThatEasesInAndOut) {
  for (const char *id : {"hop", "flyInLeft", "flyOutTop"}) {
    PhTimeline timeline = withTrack();
    auto tracks = timeline.tracks();
    auto &position =
        tracks[0].clips.emplace_back().animation.track("position", "Vector2f");
    position.ensureChannels(2);
    for (size_t c : {0u, 1u}) {
      position.channel(c).insertKey({0.0, 0.0, PhKeyInterp::Eased});
      position.channel(c).insertKey({4.0, 400.0});
    }
    timeline.setTracks(tracks);
    const PhTimeline was = timeline;
    put(timeline, 3.0, id);
    for (double at = 0.0; at < 2.998; at += 0.02)
      for (size_t c : {0u, 1u})
        EXPECT_NEAR(valueAt(timeline, "position", at, c),
                    valueAt(was, "position", at, c), 1e-2)
            << id << " at " << at;
  }
}

// Keys of any other sort are left as they are, too.
TEST(PhMotionPresets, OneLeavesTheKeysBeforeIt) {
  for (const auto interp : {PhKeyInterp::Auto, PhKeyInterp::Linear})
    for (const char *id : {"flyInLeft", "hop", "flyOutTop"})
      for (const double time : {1.5, 2.0, 3.5}) {
        SCOPED_TRACE(std::string(id) + " at " + std::to_string(time));
        PhTimeline timeline = withTrack();
        auto tracks = timeline.tracks();
        auto &position = tracks[0].clips.emplace_back().animation.track(
            "position", "Vector2f");
        position.ensureChannels(2);
        for (size_t c : {0u, 1u})
          for (const auto &[at, value] :
               {std::pair{0.0, 0.0}, {1.0, 100.0}, {2.0, 500.0}})
            position.channel(c).insertKey({at, value, interp});
        timeline.setTracks(tracks);
        const PhTimeline was = timeline;
        put(timeline, time, id);
        for (double at = 0.0; at < time - 0.0011; at += 0.01)
          EXPECT_NEAR(valueAt(timeline, "position", at),
                      valueAt(was, "position", at), 1e-3)
              << at;
      }
}

// A move of its own is no motion to be replaced.
TEST(PhMotionPresets, OneInAMoveLeavesTheMove) {
  PhTimeline timeline = withTrack();
  auto tracks = timeline.tracks();
  auto &position =
      tracks[0].clips.emplace_back().animation.track("position", "Vector2f");
  position.ensureChannels(2);
  for (size_t c : {0u, 1u})
    for (const double time : {0.0, 4.0}) {
      PhKeyframe key(time, 100.0 * time, PhKeyInterp::Eased);
      key.ease.easing = PhTweenEasing::Linear;
      position.channel(c).insertKey(key);
    }
  timeline.setTracks(tracks);
  put(timeline, 1.0, "shake");
  EXPECT_NEAR(valueAt(timeline, "position", 1.0), 100.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 1.072), 107.2 - 10.0, 0.06);
  EXPECT_NEAR(valueAt(timeline, "position", 1.6), 160.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 3.0), 300.0, 1e-3);
  EXPECT_NEAR(valueAt(timeline, "position", 4.0), 400.0, 1e-6);
  EXPECT_NEAR(valueAt(timeline, "position", 0.0), 0.0, 1e-6);
}

// What it does where the thing is at rest it does upon what moves it.
TEST(PhMotionPresets, OneThatHasItNoticedIsUponWhatMovesIt) {
  const auto keyed = [](PhKeyInterp interp) {
    PhTimeline timeline = withTrack();
    auto tracks = timeline.tracks();
    auto &animation = tracks[0].clips.emplace_back().animation;
    const Subject still = layer();
    for (const auto *value :
         {&still.opacity, &still.position, &still.scale, &still.rotation}) {
      auto &property = animation.track((*value)->path, (*value)->typeName);
      property.ensureChannels((*value)->numbers.size());
      for (size_t c = 0; c < (*value)->numbers.size(); ++c)
        for (const auto &[time, part] :
             {std::pair{0.0, 0.4}, {2.0, 0.7}, {3.5, 1.2}, {5.0, 1.0}})
          property.channel(c).insertKey(
              {time, (*value)->numbers[c] * part * (c == 0 ? 1.0 : 0.8),
               interp});
    }
    timeline.setTracks(tracks);
    return timeline;
  };
  const Subject rest = layer();
  for (const Preset &each : PhMotionPresets::all()) {
    if (each.kind != PhMotionPresets::Kind::Emphasis ||
        std::string(each.id) == "turn")
      continue;
    PhTimeline alone = withTrack();
    PhMotionPresets::put(alone, 0, 0.0, each, rest);
    for (const auto interp :
         {PhKeyInterp::Auto, PhKeyInterp::Linear, PhKeyInterp::Eased})
      for (const double begin : {0.3, 1.7, 2.0, 3.2, 4.5}) {
        SCOPED_TRACE(std::string(each.id) + " at " + std::to_string(begin) +
                     ", " + std::to_string(static_cast<int>(interp)));
        const PhTimeline was = keyed(interp);
        PhTimeline timeline = was;
        const auto placed = put(timeline, begin, each.id);
        EXPECT_GE(placed.size(), 3u);
        EXPECT_LE(placed.size(), 24u);
        EXPECT_NEAR(placed.back().time, begin + each.seconds, 1e-9);
        for (const auto *value :
             {&rest.opacity, &rest.position, &rest.scale, &rest.rotation}) {
          const std::string &path = (*value)->path;
          const bool isFactor = path == "opacity" || path == "scale";
          double most = 0.0, off = 0.0;
          for (size_t c = 0; c < (*value)->numbers.size(); ++c) {
            const double own = (*value)->numbers[c];
            for (double time = 0.0; time < 5.5; time += 0.01) {
              const double before = valueAt(was, path, time, c);
              double should = before;
              if (!keysOf(alone, path).empty() && time >= begin) {
                const double does = valueAt(alone, path, time - begin, c);
                should = isFactor ? before * does / own : before + does - own;
              }
              most = std::max(most, std::abs(should - before));
              off = std::max(
                  off, std::abs(valueAt(timeline, path, time, c) - should));
            }
          }
          EXPECT_LE(off, std::max(most * 0.03, 1e-3)) << path;
        }
      }
  }

  // It comes in to the end, and is where it would be.
  for (const char *first : {"flyInLeft", "dropIn", "slideInTop"})
    for (const char *then : {"hop", "shake"}) {
      SCOPED_TRACE(std::string(first) + ", " + then);
      PhTimeline timeline = withTrack();
      put(timeline, 1.0, first);
      const PhTimeline in = timeline;
      put(timeline, 1.1, then);
      PhTimeline alone = withTrack();
      put(alone, 1.1, then);
      for (double time = 1.0; time < 3.0; time += 0.01)
        for (size_t c : {0u, 1u})
          EXPECT_NEAR(valueAt(timeline, "position", time, c),
                      valueAt(in, "position", time, c) +
                          valueAt(alone, "position", time, c) -
                          layer().position->numbers[c],
                      0.5)
              << time;
      // And goes out and comes back as if it had been there.
      put(timeline, 4.0, "flyOutTop");
      put(timeline, 6.0, "flyInRight");
      EXPECT_NEAR(valueAt(timeline, "position", 9.0), 500.0, 1e-6);
      EXPECT_NEAR(valueAt(timeline, "position", 9.0, 1), 400.0, 1e-6);
    }

  // Once around in the middle of coming in is once around.
  PhTimeline spun = withTrack();
  put(spun, 1.0, "spinIn");
  put(spun, 1.2, "turn");
  EXPECT_NEAR(valueAt(spun, "rotation", 5.0), 390.0, 1e-6);
}

// All of the keys, for two to be compared: those of a property without any are
// as good as none.
std::string textOf(const PhTimeline &timeline) {
  std::string all;
  for (const PhAnimationTrack &property :
       timeline.tracks()[0].clips[0].animation.tracks())
    for (size_t c = 0; !property.empty() && c < property.channels().size();
         ++c) {
      PhAnimationChannel channel = property.channels()[c];
      all += property.path() + ": " +
             PhReflectionArchive::save(
                 &channel, PhTypeRegistry::getType<PhAnimationChannel>())
                 .dump(PhArchive::Format::JSON) +
             "\n";
    }
  return all;
}

std::vector<std::string> putAt(const PhTimeline &timeline, double time) {
  std::vector<std::string> ids;
  for (const Preset *each : PhMotionPresets::putAt(timeline, 0, time))
    ids.push_back(each->id);
  return ids;
}

using Ids = std::vector<std::string>;

// What there may be before: nothing, what comes in, what is there between two
// others, and keys of any sort.
std::vector<PhTimeline> manyBefore() {
  std::vector<PhTimeline> all;
  PhTimeline timeline = withTrack();
  auto tracks = timeline.tracks();
  tracks[0].clips.emplace_back();
  timeline.setTracks(tracks);
  all.push_back(timeline);
  for (const char *id : {"flyInLeft", "popIn", "spinIn", "fadeIn"}) {
    all.push_back(timeline);
    put(all.back(), 1.0, id);
  }
  all.push_back(all.back());
  put(all.back(), 4.0, "zoomOut");
  for (const auto interp :
       {PhKeyInterp::Auto, PhKeyInterp::Linear, PhKeyInterp::Eased,
        PhKeyInterp::Bezier, PhKeyInterp::Constant}) {
    const Subject still = layer();
    for (const auto *value :
         {&still.opacity, &still.position, &still.scale, &still.rotation}) {
      auto &property = tracks[0].clips[0].animation.track((*value)->path,
                                                          (*value)->typeName);
      property.ensureChannels((*value)->numbers.size());
      for (size_t c = 0; c < (*value)->numbers.size(); ++c)
        for (const auto &[time, part] :
             {std::pair{0.0, 0.4}, {1.2, 0.7}, {3.0, 1.2}, {5.0, 1.0}})
          property.channel(c).insertKey(
              {time, (*value)->numbers[c] * part, interp});
    }
    all.emplace_back(timeline).setTracks(tracks);
  }
  return all;
}

// Taken off, it leaves the keys as they were, whatever it was put upon.
TEST(PhMotionPresets, OneThatHasItNoticedCanBeTakenOff) {
  const auto many = manyBefore();
  for (const Preset &each : PhMotionPresets::all())
    for (size_t i = 0; i < many.size(); ++i)
      for (const double begin : {1.0, 1.2, 1.3}) {
        SCOPED_TRACE(std::string(each.id) + " on " + std::to_string(i) +
                     " at " + std::to_string(begin));
        PhTimeline timeline = many[i];
        put(timeline, begin, each.id);
        const double within = begin + each.seconds / 2.0;
        if (each.kind != PhMotionPresets::Kind::Emphasis) {
          EXPECT_EQ(putAt(timeline, within), Ids{});
          EXPECT_FALSE(PhMotionPresets::takeOff(timeline, 0, within, each));
          continue;
        }
        EXPECT_EQ(putAt(timeline, begin - 0.1), Ids{});
        EXPECT_EQ(putAt(timeline, begin + each.seconds + 0.1), Ids{});
        for (const double time : {begin, within, begin + each.seconds})
          EXPECT_EQ(putAt(timeline, time), Ids{each.id});
        EXPECT_FALSE(PhMotionPresets::takeOff(timeline, 0, begin - 0.1, each));
        const auto left = PhMotionPresets::takeOff(timeline, 0, within, each);
        ASSERT_TRUE(left);
        EXPECT_EQ(textOf(timeline), textOf(many[i]));
        EXPECT_EQ(putAt(timeline, within), Ids{});
        // How it is where nothing keys it any more.
        EXPECT_EQ(left->size(), i == 0 ? 1u : left->size());
        for (const auto &[path, value] : *left) {
          EXPECT_TRUE(keysOf(timeline, path).empty());
          if (path == "position") {
            const auto at = value.getAs<PhVector2f>();
            ASSERT_TRUE(at);
            EXPECT_FLOAT_EQ(at->x(), 500.0f);
            EXPECT_FLOAT_EQ(at->y(), 400.0f);
          }
        }
      }
}

// Another where it begins is instead of it, as if it had never been there; one
// at any other time, or of another property, is there with it.
TEST(PhMotionPresets, AnotherWhereItBeginsIsInsteadOfIt) {
  const auto many = manyBefore();
  for (size_t i = 0; i < many.size(); ++i)
    for (const double begin : {1.0, 1.3})
      for (const char *first : {"hop", "shake"})
        for (const char *then :
             {"shake", "hop", "flyInTop", "slideOutLeft", "dropIn"}) {
          SCOPED_TRACE(std::string(first) + ", " + then + " on " +
                       std::to_string(i) + " at " + std::to_string(begin));
          PhTimeline timeline = many[i], alone = many[i];
          put(timeline, begin, first);
          put(timeline, begin, then);
          put(alone, begin, then);
          EXPECT_EQ(textOf(timeline), textOf(alone));
          EXPECT_EQ(putAt(timeline, begin), putAt(alone, begin));
        }

  PhTimeline timeline = many[1];
  put(timeline, 1.2, "hop");
  put(timeline, 1.2, "pulse");
  EXPECT_EQ(putAt(timeline, 1.2), (Ids{"hop", "pulse"}));
  // A playhead that is nearly there is there.
  PhTimeline near = many[1];
  put(near, 1.2, "hop");
  put(near, 1.205, "shake");
  EXPECT_EQ(putAt(near, 1.3), Ids{"shake"});
  PhTimeline still = many[0];
  put(still, 1.0, "hop");
  put(still, 1.005, "hop");
  EXPECT_NEAR(valueAt(still, "position", 5.0, 1), 400.0, 1e-9);

  // The last first, where one is upon the other.
  timeline = many[1];
  put(timeline, 1.2, "hop");
  const PhTimeline hops = timeline;
  put(timeline, 1.5, "shake");
  EXPECT_EQ(putAt(timeline, 1.6), Ids{"shake"});
  EXPECT_TRUE(PhMotionPresets::takeOff(timeline, 0, 1.6, preset("shake")));
  EXPECT_EQ(textOf(timeline), textOf(hops));
  EXPECT_EQ(putAt(timeline, 1.6), Ids{"hop"});
  EXPECT_TRUE(PhMotionPresets::takeOff(timeline, 0, 1.6, preset("hop")));
  EXPECT_EQ(textOf(timeline), textOf(many[1]));

  // Two apart have nothing to do with each other.
  timeline = many[0];
  put(timeline, 1.0, "hop");
  put(timeline, 3.0, "shake");
  EXPECT_EQ(putAt(timeline, 1.5), Ids{"hop"});
  EXPECT_TRUE(PhMotionPresets::takeOff(timeline, 0, 1.5, preset("hop")));
  PhTimeline alone = many[0];
  put(alone, 3.0, "shake");
  EXPECT_EQ(textOf(timeline), textOf(alone));
}

// Moved with all of its keys it is put elsewhere: what it was upon stays as it
// was, and it is upon what there is where it comes to.
TEST(PhMotionPresets, OneThatIsMovedLeavesWhatItWasUpon) {
  const auto many = manyBefore();
  for (const char *id : {"hop", "shake", "pulse", "swing", "blink"})
    for (size_t i = 0; i < many.size(); ++i)
      for (const auto &[from, to] :
           {std::pair{1.2, 1.4}, {1.4, 1.2}, {1.1, 2.5}, {2.5, 1.3}}) {
        // Over a step it is instead of what comes after that, which goes along.
        if (i + 1 == many.size() && std::abs(to - from) > 0.5)
          continue;
        SCOPED_TRACE(std::string(id) + " on " + std::to_string(i) + " from " +
                     std::to_string(from) + " to " + std::to_string(to));
        PhTimeline timeline = many[i], there = many[i];
        auto keys = put(timeline, from, id);
        put(there, to, id);
        ASSERT_TRUE(PhKeyEdits::move(timeline, keys, to - from));
        EXPECT_NEAR(keys.front().time, to, 1e-9);
        EXPECT_NEAR(keys.back().time, to + preset(id).seconds, 1e-9);
        const std::string &path = keys.front().path;
        const size_t channels = path == "position" || path == "scale" ? 2 : 1;
        for (size_t c = 0; c < channels; ++c) {
          double off = 0.0, most = 0.0;
          for (double time = 0.0; time < 6.0; time += 0.01) {
            const double should = valueAt(there, path, time, c);
            off = std::max(off,
                           std::abs(valueAt(timeline, path, time, c) - should));
            if (!keysOf(many[i], path).empty())
              most = std::max(
                  most, std::abs(valueAt(many[i], path, time, c) - should));
          }
          EXPECT_LE(off, std::max(most * 0.02, 1e-6)) << c;
        }
        // It can be moved on, made longer, and taken off.
        ASSERT_TRUE(PhKeyEdits::move(timeline, keys, 0.05));
        ASSERT_TRUE(PhKeyEdits::stretch(timeline, keys, to, 1.1));
        const double within = keys[1].time;
        EXPECT_EQ(putAt(timeline, within), Ids{id});
        EXPECT_TRUE(PhMotionPresets::takeOff(timeline, 0, within, preset(id)));
        EXPECT_EQ(textOf(timeline), textOf(many[i]));
      }
}

TEST(PhMotionPresets, OneGoesAlongWithWhatMovesWithIt) {
  const auto allOf = [](const PhTimeline &timeline) {
    PhKeyEdits::Keys keys;
    for (const PhKeyframe &key : keysOf(timeline, "position"))
      keys.push_back({0, 0, "position", key.time});
    return keys;
  };
  // All that is there, and two of them upon it: as if it had been moved first.
  const PhTimeline in = manyBefore()[1];
  PhTimeline timeline = in, moved = in;
  put(timeline, 1.2, "hop");
  put(timeline, 1.5, "shake");
  auto keys = allOf(timeline);
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, 1.0));
  EXPECT_NEAR(keys.front().time, 2.0, 1e-9);
  keys = allOf(moved);
  ASSERT_TRUE(PhKeyEdits::move(moved, keys, 1.0));
  EXPECT_EQ(putAt(timeline, 2.6), Ids{"shake"});
  EXPECT_TRUE(PhMotionPresets::takeOff(timeline, 0, 2.6, preset("shake")));
  EXPECT_EQ(putAt(timeline, 2.6), Ids{"hop"});
  EXPECT_TRUE(PhMotionPresets::takeOff(timeline, 0, 2.6, preset("hop")));
  EXPECT_EQ(textOf(timeline), textOf(moved));

  // One that is there instead of another takes that along.
  timeline = in;
  keys = put(timeline, 1.0, "hop");
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, 1.0));
  EXPECT_NEAR(valueAt(timeline, "position", 1.0), 500.0, 1e-6);
  EXPECT_EQ(putAt(timeline, 2.1), Ids{"hop"});
  EXPECT_TRUE(PhMotionPresets::takeOff(timeline, 0, 2.1, preset("hop")));
  EXPECT_EQ(textOf(timeline), textOf(moved));

  // Two that are both moved, and one that goes onto another.
  timeline = in;
  put(timeline, 1.2, "hop");
  put(timeline, 3.0, "shake");
  keys.clear();
  for (const auto &key : allOf(timeline))
    if (key.time > 1.2 - 1e-6 &&
        (key.time < 2.0 + 1e-6 || key.time > 3.0 - 1e-6))
      keys.push_back(key);
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, 0.5));
  EXPECT_EQ(putAt(timeline, 1.8), Ids{"hop"});
  EXPECT_EQ(putAt(timeline, 3.6), Ids{"shake"});
  keys.clear();
  for (const auto &key : allOf(timeline))
    if (key.time > 3.5 - 1e-6)
      keys.push_back(key);
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, -1.5));
  EXPECT_EQ(putAt(timeline, 2.2), Ids{"shake"});
  EXPECT_TRUE(PhMotionPresets::takeOff(timeline, 0, 2.2, preset("shake")));
  EXPECT_EQ(putAt(timeline, 2.2), Ids{"hop"});
  EXPECT_TRUE(PhMotionPresets::takeOff(timeline, 0, 2.2, preset("hop")));
  EXPECT_EQ(textOf(timeline), textOf(in));

  // One track after the other, in a clip at twice the speed.
  timeline = withTrack();
  timeline.addTrack(PhTimelineTrackKind::Animation, "Second");
  auto tracks = timeline.tracks();
  tracks[1].clips.emplace_back().timeScale = 2.0;
  timeline.setTracks(tracks);
  keys = PhMotionPresets::put(timeline, 0, 1.0, preset("hop"), layer());
  for (const auto &key :
       PhMotionPresets::put(timeline, 1, 1.0, preset("hop"), layer()))
    keys.push_back(key);
  ASSERT_TRUE(PhKeyEdits::stagger(timeline, keys, 0.5));
  EXPECT_EQ(keys.size(), 6u);
  EXPECT_EQ(putAt(timeline, 1.1), Ids{"hop"});
  EXPECT_TRUE(PhMotionPresets::putAt(timeline, 1, 1.1).empty());
  ASSERT_EQ(PhMotionPresets::putAt(timeline, 1, 1.6).size(), 1u);
  EXPECT_DOUBLE_EQ(keys[3].time, 3.0);
  EXPECT_NEAR(keys[5].time, 4.6, 1e-9);
  const auto left = PhMotionPresets::takeOff(timeline, 1, 1.6, preset("hop"));
  ASSERT_TRUE(left);
  EXPECT_EQ(left->size(), 1u);

  // Over the beginning of what comes in later it is no longer a whole, and all
  // is where it was dragged to.
  timeline = withTrack();
  put(timeline, 0.0, "popIn");
  put(timeline, 4.0, "popIn");
  keys = put(timeline, 2.0, "pulse");
  ASSERT_TRUE(PhKeyEdits::move(timeline, keys, 1.7));
  EXPECT_EQ(keys.size(), 3u);
  EXPECT_NEAR(keys[0].time, 3.7, 1e-9);
  EXPECT_EQ(putAt(timeline, 3.8), Ids{});
}

// Deleted with all of its keys it leaves what it was upon.
TEST(PhMotionPresets, OneWhoseKeysAreDeletedIsTakenOff) {
  const auto between = [](const PhTimeline &timeline, double from, double to) {
    PhKeyEdits::Keys keys;
    for (const PhKeyframe &key : keysOf(timeline, "position"))
      if (key.time > from - 1e-6 && key.time < to + 1e-6)
        keys.push_back({0, 0, "position", key.time});
    return keys;
  };
  const auto many = manyBefore();
  for (const char *id : {"hop", "shake", "pulse", "swing", "blink"})
    for (size_t i = 0; i < many.size(); ++i) {
      SCOPED_TRACE(std::string(id) + " on " + std::to_string(i));
      PhTimeline timeline = many[i];
      const auto keys = put(timeline, 1.2, id);
      ASSERT_TRUE(PhKeyEdits::remove(timeline, keys));
      EXPECT_EQ(textOf(timeline), textOf(many[i]));
      EXPECT_EQ(putAt(timeline, 1.3), Ids{});
    }

  // One upon the other: the last, or both.
  const PhTimeline &in = many[1];
  PhTimeline timeline = in;
  put(timeline, 1.2, "hop");
  const PhTimeline hops = timeline;
  const auto last = put(timeline, 1.5, "shake");
  PhTimeline both = timeline;
  ASSERT_TRUE(PhKeyEdits::remove(timeline, last));
  EXPECT_EQ(textOf(timeline), textOf(hops));
  ASSERT_TRUE(PhKeyEdits::remove(both, between(both, 1.2, 2.1)));
  EXPECT_EQ(textOf(both), textOf(in));

  // With all that is there nothing stays, and nothing comes back.
  timeline = hops;
  ASSERT_TRUE(PhKeyEdits::remove(timeline, between(timeline, 0.0, 9.0)));
  EXPECT_TRUE(keysOf(timeline, "position").empty());
  timeline = in;
  ASSERT_TRUE(PhKeyEdits::remove(timeline, put(timeline, 1.0, "hop")));
  EXPECT_TRUE(keysOf(timeline, "position").empty()) << "it was instead of it";

  // One key is a key, and what is gone is not deleted.
  timeline = hops;
  const PhKeyEdits::Keys one{{0, 0, "position", 1.2}};
  const size_t count = keysOf(timeline, "position").size();
  ASSERT_TRUE(PhKeyEdits::remove(timeline, one));
  EXPECT_EQ(keysOf(timeline, "position").size(), count - 1);
  EXPECT_FALSE(PhKeyEdits::remove(timeline, one));
  EXPECT_FALSE(PhKeyEdits::remove(timeline, {}));

  // Beside keys of something else, which are deleted as they are.
  timeline = hops;
  put(timeline, 3.0, "pulse");
  auto keys = between(timeline, 1.2, 2.0);
  keys.push_back({0, 0, "scale", 3.0});
  ASSERT_TRUE(PhKeyEdits::remove(timeline, keys));
  EXPECT_EQ(keysOf(timeline, "position").size(), 2u);
  EXPECT_EQ(keysOf(timeline, "scale").size(), 2u);
}

// Copied with all of its keys it is pasted without what it was upon, upon what
// there is: as if it had been put there.
TEST(PhMotionPresets, OneIsCopiedWithoutWhatItIsUpon) {
  const auto many = manyBefore();
  const auto onto = [](PhTimeline &, PhTimelineTrack &) { return 0; };
  const Subject still = layer();
  const PhKeyEdits::SubjectOf rest = [&](const std::string &target) {
    EXPECT_EQ(target, "the other");
    return still;
  };
  for (const char *id : {"hop", "shake", "pulse", "swing", "blink"})
    for (size_t i = 0; i < many.size(); ++i)
      for (size_t j = 0; j < many.size(); ++j) {
        SCOPED_TRACE(std::string(id) + " from " + std::to_string(i) + " to " +
                     std::to_string(j));
        PhTimeline from = many[i];
        const auto keys = put(from, 1.2, id);
        const auto copied = PhKeyEdits::fromText(
            PhKeyEdits::toText(PhKeyEdits::copy(from, keys)));
        ASSERT_TRUE(copied);
        PhTimeline timeline = many[j], there = many[j];
        auto tracks = timeline.tracks();
        tracks[0].target = "the other";
        timeline.setTracks(tracks);
        const auto pasted =
            PhKeyEdits::paste(timeline, *copied, 1.4, onto, rest);
        put(there, 1.4, id);
        ASSERT_GE(pasted.size(), 3u);
        EXPECT_NEAR(pasted.front().time, 1.4, 1e-9);
        EXPECT_NEAR(pasted.back().time, 1.4 + preset(id).seconds, 1e-9);
        const std::string &path = keys.front().path;
        const size_t channels = path == "position" || path == "scale" ? 2 : 1;
        for (size_t c = 0; c < channels; ++c)
          for (double time = 0.0; time < 6.0; time += 0.01)
            ASSERT_NEAR(valueAt(timeline, path, time, c),
                        valueAt(there, path, time, c), 1e-4)
                << c << " at " << time;
        // And is one that can be taken off.
        EXPECT_EQ(putAt(timeline, 1.5), Ids{id});
        EXPECT_TRUE(PhMotionPresets::takeOff(timeline, 0, 1.5, preset(id)));
        EXPECT_EQ(textOf(timeline), textOf(many[j]));
      }

  // Two, one upon the other, into a clip at half the speed.
  PhTimeline from = many[1];
  put(from, 1.2, "hop");
  put(from, 1.5, "shake");
  PhKeyEdits::Keys keys;
  for (const PhKeyframe &key : keysOf(from, "position"))
    if (key.time > 1.2 - 1e-6 && key.time < 2.1 + 1e-6)
      keys.push_back({0, 0, "position", key.time});
  const PhTimeline copied = PhKeyEdits::copy(from, keys);
  PhTimeline slow = withTrack();
  auto tracks = slow.tracks();
  tracks[0].clips.emplace_back().timeScale = 0.5;
  slow.setTracks(tracks);
  PhKeyEdits::paste(slow, copied, 2.0, onto);
  PhTimeline alone = withTrack();
  put(alone, 2.0, "hop");
  put(alone, 2.3, "shake");
  for (double time = 0.0; time < 4.0; time += 0.01)
    for (size_t c : {0u, 1u})
      EXPECT_NEAR(valueAt(slow, "position", time, c) -
                      valueAt(slow, "position", 0.0, c),
                  valueAt(alone, "position", time, c) -
                      valueAt(alone, "position", 0.0, c),
                  1e-3)
          << time;
  EXPECT_EQ(putAt(slow, 2.5), Ids{"shake"});

  // With a key of what it is upon it is all as it was.
  keys.push_back({0, 0, "position", 1.0});
  const PhTimeline all = PhKeyEdits::copy(from, keys);
  EXPECT_NEAR(valueAt(all, "position", 0.0), valueAt(from, "position", 1.0),
              1e-9);
  // Pasted as something else it is keys.
  auto others = PhKeyEdits::copy(many[0], {}).tracks();
  EXPECT_TRUE(others.empty());
  PhTimeline renamed = copied;
  others = renamed.tracks();
  auto properties = others[0].clips[0].animation.tracks();
  properties[0].setPath("offset");
  others[0].clips[0].animation.setTracks(properties);
  renamed.setTracks(others);
  PhTimeline other = withTrack();
  EXPECT_EQ(PhKeyEdits::paste(other, renamed, 0.0, onto).size(),
            renamed.tracks()[0]
                .clips[0]
                .animation.tracks()[0]
                .channels()[0]
                .keyCount());
}

// What comes in comes to where the thing is that it is pasted on, and what goes
// out goes from there: as if it had been put on that.
TEST(PhMotionPresets, OneThatComesInOrGoesOutIsPastedOnAnother) {
  using enum PhMotionPresets::Kind;
  const auto onto = [](PhTimeline &, PhTimelineTrack &) { return 0; };
  // As large as the one it is from, and all else is another.
  Subject other = layer();
  other.opacity->numbers = {0.5};
  other.position->numbers = {1500.0, 900.0};
  other.scale->numbers = {1.0, 3.0};
  other.rotation->numbers = {-10.0};
  other.outside = {1600.0, 520.0, 230.0, 950.0};
  const PhKeyEdits::SubjectOf is = [&](const std::string &) { return other; };
  const auto expectSame = [](const PhTimeline &a, const PhTimeline &b,
                             double tolerance = 1e-6) {
    const auto &all = b.tracks()[0].clips[0].animation.tracks();
    EXPECT_EQ(a.tracks()[0].clips[0].animation.tracks().size(), all.size());
    for (const PhAnimationTrack &property : all)
      for (size_t c = 0; c < property.channels().size(); ++c)
        for (double time = 0.0; time < 6.0; time += 0.02)
          ASSERT_NEAR(valueAt(a, property.path(), time, c),
                      valueAt(b, property.path(), time, c), tolerance)
              << property.path() << c << " at " << time;
  };
  for (const Preset &each : PhMotionPresets::all()) {
    SCOPED_TRACE(each.id);
    PhTimeline from = withTrack(), there = withTrack(), pasted = withTrack();
    const auto keys = put(from, 1.0, each.id);
    const auto copied =
        PhKeyEdits::fromText(PhKeyEdits::toText(PhKeyEdits::copy(from, keys)));
    ASSERT_TRUE(copied);
    const auto placed = PhKeyEdits::paste(pasted, *copied, 2.0, onto, is);
    EXPECT_EQ(placed.size(), keys.size());
    PhMotionPresets::put(there, 0, 2.0, each, other);
    expectSame(pasted, there);
    // And from there it goes on to the next one.
    PhTimeline back = withTrack();
    PhKeyEdits::paste(back, PhKeyEdits::copy(pasted, placed), 1.0, onto,
                      [](const std::string &) { return layer(); });
    expectSame(back, from);
    // In no canvas it goes as far as it went.
    PhTimeline free = withTrack();
    PhKeyEdits::paste(free, *copied, 1.0, onto, [&](const std::string &) {
      Subject subject = other;
      subject.outside.reset();
      return subject;
    });
    if (each.kind != Emphasis && !keysOf(free, "position").empty())
      for (size_t c : {0u, 1u})
        EXPECT_NEAR(valueAt(free, "position", each.kind == In ? 1.0 : 5.0, c) -
                        other.position->numbers[c],
                    valueAt(from, "position", each.kind == In ? 1.0 : 5.0, c) -
                        layer().position->numbers[c],
                    1e-6);
    // Of nothing known it is as it was.
    PhTimeline same = withTrack();
    PhKeyEdits::paste(same, *copied, 1.0, onto);
    expectSame(same, from);
  }

  // One that comes in, has it noticed on its way and goes out, moved and
  // stretched before; into a clip at double speed.
  PhTimeline from = withTrack();
  auto keys = put(from, 1.0, "flyInTop");
  ASSERT_TRUE(PhKeyEdits::move(from, keys, 0.5));
  ASSERT_TRUE(PhKeyEdits::stretch(from, keys, 1.5, 2.0));
  put(from, 2.0, "shake");
  put(from, 4.0, "flyOutRight");
  keys.clear();
  for (const PhKeyframe &key : keysOf(from, "position"))
    keys.push_back({0, 0, "position", key.time});
  PhTimeline fast = withTrack();
  auto tracks = fast.tracks();
  tracks[0].clips.emplace_back().timeScale = 2.0;
  fast.setTracks(tracks);
  PhKeyEdits::paste(fast, PhKeyEdits::copy(from, keys), 1.0, onto, is);
  EXPECT_NEAR(valueAt(fast, "position", 1.0, 1), 1140.0, 1e-6);
  EXPECT_NEAR(valueAt(fast, "position", 1.0, 0), 1500.0, 1e-6);
  EXPECT_NEAR(valueAt(fast, "position", 3.0, 0), 1500.0, 1e-6);
  EXPECT_NEAR(valueAt(fast, "position", 3.0, 1), 900.0, 1e-6);
  EXPECT_NEAR(valueAt(fast, "position", 5.0, 0), 2040.0, 1e-6);
  double most = 0.0;
  for (double time = 1.5; time < 2.1; time += 0.01) {
    const double by = valueAt(fast, "position", time) - 1500.0;
    EXPECT_NEAR(by, valueAt(from, "position", time + 0.5) - 500.0, 0.1);
    most = std::max(most, std::abs(by));
  }
  EXPECT_GT(most, 5.0) << "it shakes";

  // Gone, and back in by another that is pasted.
  PhTimeline gone = withTrack(), in = withTrack();
  PhMotionPresets::put(gone, 0, 0.0, preset("fadeOut"), other);
  PhKeyEdits::paste(gone, PhKeyEdits::copy(in, put(in, 0.0, "fadeIn")), 2.0,
                    onto, [&](const std::string &) {
                      Subject subject = other;
                      subject.opacity->numbers = {0.0};
                      subject.opacity->own = {0.5};
                      return subject;
                    });
  EXPECT_DOUBLE_EQ(valueAt(gone, "opacity", 1.9), 0.0);
  EXPECT_DOUBLE_EQ(valueAt(gone, "opacity", 2.0), 0.0);
  EXPECT_DOUBLE_EQ(valueAt(gone, "opacity", 3.0), 0.5);

  // Some of its keys are only keys.
  PhTimeline own = withTrack();
  keys = put(own, 0.0, "flyInLeft");
  PhTimeline raw = withTrack();
  PhKeyEdits::paste(raw, PhKeyEdits::copy(own, {keys[1]}), 0.0, onto, is);
  EXPECT_DOUBLE_EQ(valueAt(raw, "position", 3.0), 500.0);
}

// What somebody changed of one is pasted as they have it, by where the other
// thing is.
TEST(PhMotionPresets, OneThatWasChangedIsPastedAsItIs) {
  const auto onto = [](PhTimeline &, PhTimelineTrack &) { return 0; };
  Subject other = layer();
  other.opacity->numbers = {0.5};
  other.position->numbers = {1500.0, 900.0};
  other.scale->numbers = {1.0, 3.0};
  other.rotation->numbers = {-10.0};
  other.outside = {1600.0, 520.0, 230.0, 950.0};
  const auto pasted = [&](const PhTimeline &from, const PhKeyEdits::Keys &keys,
                          double time) {
    PhTimeline made = withTrack();
    const auto copied =
        PhKeyEdits::fromText(PhKeyEdits::toText(PhKeyEdits::copy(from, keys)));
    EXPECT_TRUE(copied);
    PhKeyEdits::paste(made, *copied, time, onto,
                      [&](const std::string &) { return other; });
    return made;
  };
  const auto allOf = [](const PhTimeline &timeline, const std::string &path) {
    PhKeyEdits::Keys keys;
    for (size_t c = 0; c < (path == "position" || path == "scale" ? 2u : 1u);
         ++c)
      for (const PhKeyframe &key : keysOf(timeline, path, c))
        if (std::ranges::none_of(keys, [&](const auto &each) {
              return std::abs(each.time - key.time) < 1e-6;
            }))
          keys.push_back({0, 0, path, key.time});
    return keys;
  };

  // How far each goes on the other for what it goes here.
  struct Case {
    const char *id;
    const char *path;
    size_t channel;
    double was, is, times;
  };
  for (const Case &each :
       {Case{"flyInLeft", "position", 0, 500.0, 1500.0, 1620.0 / 620.0},
        Case{"dropIn", "position", 1, 400.0, 900.0, 240.0 / 740.0},
        Case{"flyOutTop", "position", 1, 400.0, 900.0, 240.0 / 740.0},
        Case{"slideInTop", "position", 1, 400.0, 900.0, 1.0},
        Case{"slideOutLeft", "position", 0, 500.0, 1500.0, 1.0},
        Case{"popIn", "scale", 1, 1.0, 3.0, 3.0},
        Case{"spinOut", "rotation", 0, 30.0, -10.0, 1.0},
        Case{"fadeOut", "opacity", 0, 0.8, 0.5, 0.5 / 0.8}})
    for (int edit = 0; edit < 7; ++edit) {
      SCOPED_TRACE(std::string(each.id) + " edit " + std::to_string(edit));
      PhTimeline from = withTrack();
      put(from, 1.0, each.id);
      const auto at = [&](size_t i) {
        return PhKeyEdits::Keys{
            {0, 0, each.path, keysOf(from, each.path, each.channel)[i].time}};
      };
      PhKeyEdits::Keys first = at(0), last = at(1);
      const auto channel = static_cast<int>(each.channel);
      if (edit == 0) {
        ASSERT_TRUE(PhKeyEdits::move(from, last, 0.7));
      } else if (edit == 1) {
        ASSERT_TRUE(PhKeyEdits::move(from, first, -0.3));
      } else if (edit == 2) {
        ASSERT_TRUE(
            PhKeyEdits::setInterp(from, first, PhKeyInterp::Eased,
                                  PhKeyEase{PhTweenEasing::EaseInOutQuart}));
      } else if (edit == 3) {
        ASSERT_TRUE(PhTimelineEdits::setKeyHandles(
            from, 0, 0, each.path, channel, 1.0, {0.1f, 0.9f}, {0.4f, 1.2f}));
      } else if (edit == 4) {
        // One channel by itself, in the graph.
        ASSERT_TRUE(PhTimelineEdits::moveChannelKey(
            from, 0, 0, each.path, channel, last[0].time, 2.2,
            valueAt(from, each.path, last[0].time, each.channel)));
      } else if (edit == 5) {
        // One key more on the way, and that changed again.
        auto tracks = from.tracks();
        auto &property = *tracks[0].clips[0].animation.findTrack(each.path);
        const PhVariant value = property.sample(1.1);
        ASSERT_TRUE(PhTimelineEdits::addKey(from, 0, 1.2, each.path,
                                            property.typeName(), value));
        ASSERT_TRUE(PhKeyEdits::raise(from, {{0, 0, each.path, 1.2}}, 0,
                                      each.path, each.channel, 0.05));
      } else {
        ASSERT_TRUE(PhKeyEdits::move(from, last, 0.5));
        ASSERT_TRUE(PhKeyEdits::setInterp(from, first, PhKeyInterp::Bezier));
        auto keys = allOf(from, each.path);
        ASSERT_TRUE(PhKeyEdits::stretch(from, keys, 1.0, 0.5));
        ASSERT_TRUE(PhKeyEdits::move(from, keys, 0.4));
      }
      const auto keys = allOf(from, each.path);
      double begin = 1e9;
      for (const auto &key : keys)
        begin = std::min(begin, key.time);
      const PhTimeline to = pasted(from, keys, 2.0);
      for (double time = 0.0; time < 2.5; time += 0.01)
        ASSERT_NEAR(
            valueAt(to, each.path, 2.0 + time, each.channel) - each.is,
            (valueAt(from, each.path, begin + time, each.channel) - each.was) *
                each.times,
            1e-6)
            << time;
      EXPECT_EQ(allOf(to, each.path).size(), keys.size());
    }

  // Somebody has it come to elsewhere, by its last key: it is from the outside
  // all the same.
  PhTimeline from = withTrack();
  put(from, 1.0, "flyInLeft");
  ASSERT_TRUE(PhTimelineEdits::addKey(
      from, 0, 1.6, "position", "Vector2f",
      PhVariant(std::make_shared<PhVector2f>(100.0f, 450.0f))));
  PhTimeline to = pasted(from, allOf(from, "position"), 0.0);
  EXPECT_NEAR(valueAt(to, "position", 0.0), -120.0, 1e-3);
  EXPECT_NEAR(valueAt(to, "position", 0.0, 1), 850.0, 1e-3);
  EXPECT_NEAR(valueAt(to, "position", 2.0), 1500.0, 1e-6);
  EXPECT_NEAR(valueAt(to, "position", 2.0, 1), 900.0, 1e-6);

  // With one that goes out right where it is in, and one that has it noticed
  // before that; changed after all are there.
  from = withTrack();
  put(from, 1.0, "flyInLeft");
  put(from, 1.6, "flyOutTop");
  PhKeyEdits::Keys only{{0, 0, "position", 1.0}, {0, 0, "position", 1.6}};
  to = pasted(from, only, 0.0);
  EXPECT_NEAR(valueAt(to, "position", 0.0), -120.0, 1e-6);
  EXPECT_NEAR(valueAt(to, "position", 2.0), 1500.0, 1e-6);
  PhKeyEdits::Keys between{{0, 0, "position", 1.6}};
  ASSERT_TRUE(PhKeyEdits::move(from, between, 0.1));
  to = pasted(from, allOf(from, "position"), 0.0);
  EXPECT_NEAR(valueAt(to, "position", 0.7), 1500.0, 1e-6);
  EXPECT_NEAR(valueAt(to, "position", 0.7, 1), 900.0, 1e-6);
  EXPECT_NEAR(valueAt(to, "position", 3.0, 1), 1140.0, 1e-6);
  from = withTrack();
  put(from, 1.0, "flyInLeft");
  put(from, 2.0, "shake");
  PhKeyEdits::Keys start{{0, 0, "position", 1.0}};
  ASSERT_TRUE(PhKeyEdits::move(from, start, -0.5));
  EXPECT_EQ(putAt(from, 2.2), Ids{"shake"});
  to = pasted(from, allOf(from, "position"), 0.0);
  EXPECT_NEAR(valueAt(to, "position", 0.0), -120.0, 1e-6);
  EXPECT_NEAR(valueAt(to, "position", 1.1), 1500.0, 1e-6);
  EXPECT_NEAR(valueAt(to, "position", 3.0), 1500.0, 1e-6);

  // One that went out before the other was in goes from where it is.
  from = withTrack();
  put(from, 1.0, "flyInLeft");
  const auto out = put(from, 1.2, "flyOutTop");
  to = pasted(from, out, 0.0);
  EXPECT_NEAR(valueAt(to, "position", 0.0), 1500.0, 1e-6);
  EXPECT_NEAR(valueAt(to, "position", 0.0, 1), 900.0, 1e-6);
  EXPECT_NEAR(valueAt(to, "position", 1.0), 1500.0, 1e-6);
  EXPECT_NEAR(valueAt(to, "position", 1.0, 1), 1140.0, 1e-6);

  // Without one of its ends, turned round, or with another key among its own it
  // is only keys.
  for (int edit = 0; edit < 3; ++edit) {
    SCOPED_TRACE(edit);
    from = withTrack();
    auto keys = put(from, 1.0, "flyInLeft");
    ASSERT_TRUE(PhTimelineEdits::addKey(
        from, 0, 3.0, "position", "Vector2f",
        PhVariant(std::make_shared<PhVector2f>(500.0f, 400.0f))));
    PhKeyEdits::Keys one{keys[1]};
    if (edit == 0) {
      ASSERT_TRUE(PhKeyEdits::remove(from, one));
    } else {
      ASSERT_TRUE(PhKeyEdits::move(from, one, edit == 1 ? -0.8 : 2.0));
    }
    to = pasted(from, allOf(from, "position"), 0.0);
    EXPECT_NEAR(valueAt(to, "position", 5.0), 500.0, 1e-6);
  }
}

// It is known what keys are for as long as they are what was put, and one put
// in the place of another leaves nothing of that.
TEST(PhMotionPresets, WhatWasPutIsKnownOnce) {
  PhTimeline timeline = withTrack();
  for (int i = 0; i < 5; ++i)
    for (const char *id : {"flyInLeft", "slideInTop", "hop", "flyInTop"})
      put(timeline, 1.0, id);
  const auto &known =
      timeline.tracks()[0].clips[0].animation.findTrack("position")->replaced();
  ASSERT_EQ(known.size(), 1u);
  EXPECT_EQ(known[0].by, "flyInTop");
  EXPECT_EQ(putAt(timeline, 1.2), Ids{});
}

// What somebody changed is theirs, and stays.
TEST(PhMotionPresets, OneThatWasChangedIsNotTakenOff) {
  PhTimeline timeline = manyBefore()[1];
  auto keys = put(timeline, 1.2, "hop");
  const PhTimeline hops = timeline;
  PhKeyEdits::Keys one{keys[2]};
  ASSERT_TRUE(PhKeyEdits::move(timeline, one, 0.01));
  EXPECT_EQ(putAt(timeline, 1.3), Ids{});
  const std::string changed = textOf(timeline);
  EXPECT_FALSE(PhMotionPresets::takeOff(timeline, 0, 1.3, preset("hop")));
  EXPECT_EQ(textOf(timeline), changed);
  // And is not kept once something else is put there.
  put(timeline, 5.0, "shake");
  const auto &property =
      *timeline.tracks()[0].clips[0].animation.findTrack("position");
  ASSERT_EQ(property.replaced().size(), 1u);
  EXPECT_EQ(property.replaced()[0].by, "shake");

  // A key after it is nothing of its.
  timeline = hops;
  put(timeline, 5.0, "flyOutTop");
  EXPECT_EQ(putAt(timeline, 1.3), Ids{"hop"});

  // A file has all of it, in any format, and nothing where nothing was put.
  for (const auto format : {PhArchive::Format::TOML, PhArchive::Format::JSON,
                            PhArchive::Format::YAML, PhArchive::Format::XML}) {
    SCOPED_TRACE(static_cast<int>(format));
    PhTimeline saved = hops, read;
    auto *type = PhTypeRegistry::getType<PhTimeline>();
    const std::string text =
        PhReflectionArchive::save(&saved, type).dump(format);
    bool ok = false;
    ASSERT_TRUE(PhReflectionArchive::load(&read, type,
                                          PhArchive::parse(text, format, &ok)));
    ASSERT_TRUE(ok);
    EXPECT_EQ(putAt(read, 1.3), Ids{"hop"});
    EXPECT_TRUE(PhMotionPresets::takeOff(read, 0, 1.3, preset("hop")));
    EXPECT_EQ(textOf(read), textOf(manyBefore()[1]));
    // Of what it was upon it is known still what that is.
    const auto &left =
        *read.tracks()[0].clips[0].animation.findTrack("position");
    ASSERT_EQ(left.replaced().size(), 1u);
    EXPECT_EQ(left.replaced()[0].by, "flyInLeft");
    EXPECT_TRUE(PhReplaced::isAsPut(left, left.replaced()[0]));
    EXPECT_FALSE(PhReplaced::isKept(left.replaced()[0]));
    // One upon nothing can be taken off as well.
    PhTimeline alone = manyBefore()[0], again;
    put(alone, 1.0, "hop");
    ASSERT_TRUE(PhReflectionArchive::load(
        &again, type,
        PhArchive::parse(PhReflectionArchive::save(&alone, type).dump(format),
                         format, &ok)));
    EXPECT_EQ(putAt(again, 1.3), Ids{"hop"});
    EXPECT_TRUE(PhMotionPresets::takeOff(again, 0, 1.3, preset("hop")));
    EXPECT_EQ(
        PhReflectionArchive::save(&again, type).dump(format).find("replaced"),
        std::string::npos);
  }
}

// Between two that come in it is there until the second does.
TEST(PhMotionPresets, OneBetweenTwoDoesNotLeadIntoTheSecond) {
  PhTimeline timeline = withTrack();
  put(timeline, 0.0, "popIn");
  put(timeline, 4.0, "popIn");
  put(timeline, 2.0, "pulse");
  EXPECT_DOUBLE_EQ(valueAt(timeline, "scale", 3.9), 2.0);
  put(timeline, 0.3, "pulse");
  EXPECT_DOUBLE_EQ(valueAt(timeline, "scale", 1.9), 2.0);
  EXPECT_DOUBLE_EQ(valueAt(timeline, "scale", 3.9), 2.0);
  EXPECT_DOUBLE_EQ(valueAt(timeline, "scale", 4.0), 0.0);
  EXPECT_DOUBLE_EQ(valueAt(timeline, "scale", 5.0), 2.0);
}

// In a clip that begins later, plays at double speed and has a set length.
TEST(PhMotionPresets, OneIsPutByTheTimeOfItsClip) {
  PhTimeline timeline = withTrack();
  auto tracks = timeline.tracks();
  PhTimelineClip clip;
  clip.start = 1.0;
  clip.duration = 1.2;
  clip.timeScale = 2.0;
  tracks[0].clips.push_back(clip);
  timeline.setTracks(tracks);
  const auto keys = put(timeline, 2.0, "fadeOut");
  ASSERT_EQ(keys.size(), 2u);
  EXPECT_DOUBLE_EQ(keys[0].time, 2.0);
  EXPECT_DOUBLE_EQ(keys[1].time, 3.0);
  EXPECT_DOUBLE_EQ(valueAt(timeline, "opacity", 2.5), 0.0);
  EXPECT_NEAR(timeline.tracks()[0].clips[0].duration, 1.5, 1e-9);

  // A track that keys something else by that name has none of it.
  tracks = withTrack().tracks();
  tracks[0].clips.emplace_back().animation.track("opacity", "Vector2f");
  timeline.setTracks(tracks);
  EXPECT_TRUE(PhMotionPresets::put(timeline, 0, 0.0, preset("fadeIn"), layer())
                  .empty());
  EXPECT_TRUE(PhMotionPresets::put(timeline, 3, 0.0, preset("fadeIn"), layer())
                  .empty());
}
