#include "timeline/PhOwnMotions.hpp"

#include "timeline/PhGradientMotions.hpp"
#include "timeline/PhMotionPresets.hpp"
#include "timeline/PhShadowMotions.hpp"
#include "timeline/PhShapeLooks.hpp"
#include "timeline/PhShapeMotions.hpp"
#include "timeline/PhShineMotions.hpp"
#include "timeline/PhTextMotions.hpp"
#include "timeline/PhTimelineEdits.hpp"
#include "timeline/PhWipeMotions.hpp"
#include <animation/PhAnimationValueAdapter.hpp>
#include <animation/PhTimeline.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <core/PhColor.hpp>
#include <core/PhGradient.hpp>
#include <os/PhFilePath.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>
#include <scene/composite/components/PhShapePartLayerComponents.hpp>
#include <scene/composite/components/PhTextCounterLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTextOutlineLayerComponent.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <tuple>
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

void put(PhTimeline &timeline, const PhOwnMotions::Motion &motion, double time,
         const Subject &on) {
  PhKeyEdits::paste(
      timeline, motion.keys, time,
      [](PhTimeline &, PhTimelineTrack &) { return 0; },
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
  // Where that is does not say it when it was not to be seen there.
  const Subject there = layerAt(-100.0, 300.0, 0.0, 2.0);
  EXPECT_TRUE(PhOwnMotions::comesTo(timeline, keys, there));
  EXPECT_FALSE(PhOwnMotions::comesTo(
      timeline, {{0, 0, "position", 1.0}, {0, 0, "position", 4.0}}, there));

  for (const bool comesTo : {true, false}) {
    SCOPED_TRACE(comesTo);
    const auto motion = PhOwnMotions::made(timeline, keys, comesTo);
    ASSERT_TRUE(motion);
    ASSERT_EQ(motion->keys.tracks().size(), 1u);
    EXPECT_EQ(motion->keys.tracks()[0].target, "") << "of nothing";
    EXPECT_EQ(motion->keys.tracks()[0].name, "");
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
  const PhOwnMotions::Motion motions[] = {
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
  const PhOwnMotions::Motion motion =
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
  EXPECT_EQ(PhKeyEdits::toText(read->keys), PhKeyEdits::toText(motion.keys));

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

namespace {

using Animator = PhTextAnimatorLayerComponent;
using Wipe = PhWipeLayerComponent;
using Shine = PhShineLayerComponent;
using Counter = PhTextCounterLayerComponent;
using Shape = PhShapeLayerComponent;
using Line = PhShapeLineLayerComponent;
using Fill = PhShapeFillLayerComponent;

// Layers on a canvas, and what is on them to be saved and put on others.
class PhOwnPartsTest : public PhOwnMotionsTest {
protected:
  void SetUp() override {
    PhOwnMotionsTest::SetUp();
    canvas = scene.createLayer("Canvas");
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
    host = std::make_shared<PhTimelineLayerComponent>();
    host->setAutoPlay(false);
    canvas->addComponent(host);
  }
  PhLayer *textLayer(const char *words, int size) {
    PhLayer *layer = canvas->createChild(words);
    auto text = std::make_shared<PhTextLayerComponent>();
    layer->addComponent(text);
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    text->setText(words);
    text->setFontSize(size);
    return layer;
  }
  const PhTimeline &timeline() { return host->player().activeTimeline(); }
  void run(PhMotionSteps::Placed placed) {
    ASSERT_TRUE(placed.step);
    placed.step->execute();
    steps.push_back(std::move(placed.step));
  }
  void letters(const char *id, PhLayer *on, double time,
               Animator::Unit unit = Animator::Unit::Letters) {
    run(PhTextMotions::placed(scene, host.get(), {on->id()},
                              *PhTextMotions::find(id), unit, time, "Test"));
  }
  void wipe(const char *id, PhLayer *on, double time) {
    run(PhWipeMotions::placed(scene, host.get(), {on->id()},
                              *PhWipeMotions::find(id), time, "Test"));
  }
  // All that is keyed of a layer and what is on it.
  PhKeyEdits::Keys keysOn(PhLayer *of) {
    PhKeyEdits::Keys keys;
    const auto &tracks = timeline().tracks();
    for (size_t t = 0; t < tracks.size(); ++t) {
      PhObject *target = scene.findObjectById(tracks[t].target);
      auto *component = dynamic_cast<PhComponent *>(target);
      if (target != of && (!component || component->ownerNode() != of))
        continue;
      for (size_t c = 0; c < tracks[t].clips.size(); ++c)
        for (const auto &property : tracks[t].clips[c].animation.tracks())
          for (const PhKeyframe &key : property.channels()[0].keys())
            keys.push_back({static_cast<int>(t), static_cast<int>(c),
                            property.path(), key.time});
    }
    return keys;
  }
  PhOwnMotions::ObjectOf objectOf() {
    return [this](const std::string &target) {
      return scene.findObjectById(target);
    };
  }
  PhShapeMotions::ComponentOf componentOf() {
    return [this](const std::string &target) {
      return dynamic_cast<PhComponent *>(scene.findObjectById(target));
    };
  }
  // That by way of its file.
  PhOwnMotions::Motion saved(PhLayer *of, const char *name = "Mine",
                             std::optional<bool> comesTo = true) {
    return saved(std::vector{of}, name, comesTo);
  }
  PhOwnMotions::Motion saved(const std::vector<PhLayer *> &of, const char *name,
                             std::optional<bool> comesTo = {},
                             bool withOutlines = false) {
    PhKeyEdits::Keys keys;
    for (PhLayer *each : of)
      for (const PhKeyEdits::Key &key : keysOn(each))
        keys.push_back(key);
    const auto motion =
        PhOwnMotions::made(timeline(), keys, comesTo, objectOf(), withOutlines);
    EXPECT_TRUE(motion);
    std::string error;
    const std::string id = PhOwnMotions::save(*motion, name, error);
    const auto read = PhOwnMotions::read(id);
    EXPECT_TRUE(read) << error;
    return read.value_or(PhOwnMotions::Motion{});
  }
  void put(const PhOwnMotions::Motion &motion, PhLayer *on, double time) {
    put(motion, std::vector{on}, time);
  }
  void put(const PhOwnMotions::Motion &motion, const std::vector<PhLayer *> &on,
           double time) {
    std::vector<std::string> ids;
    for (PhLayer *each : on)
      ids.push_back(each->id());
    run(PhOwnMotions::placed(scene, host.get(), ids, motion, -1, time, "Test"));
  }
  template <typename T> std::vector<T *> all(PhLayer *on) {
    std::vector<T *> found;
    for (PhComponent *each : on->nodeComponents())
      if (auto *one = dynamic_cast<T *>(each))
        found.push_back(one);
    return found;
  }
  int trackOf(const PhObject *object) {
    const auto &tracks = timeline().tracks();
    for (size_t i = 0; i < tracks.size(); ++i)
      if (tracks[i].target == object->id())
        return static_cast<int>(i);
    return -1;
  }
  const PhAnimationTrack *keysOf(const PhObject *object, const char *path) {
    const int track = trackOf(object);
    return track < 0 ? nullptr
                     : timeline()
                           .tracks()[static_cast<size_t>(track)]
                           .clips[0]
                           .animation.findTrack(path);
  }
  double at(const PhObject *object, const char *path, double time) {
    const auto *keys = keysOf(object, path);
    return keys ? keys->channels()[0].evaluate(time) : -1e9;
  }
  double beginOf(const PhObject *object, const char *path) {
    return keysOf(object, path)->channels()[0].startTime();
  }
  double endOf(const PhObject *object, const char *path) {
    return keysOf(object, path)->endTime();
  }
  static int trackIn(PhTimeline &to, const PhObject &object) {
    to.addTrack(PhTimelineTrackKind::Animation, "By hand").target = object.id();
    return static_cast<int>(to.tracks().size()) - 1;
  }
  // As somebody edits them.
  void edit(const std::function<void(PhTimeline &)> &change) {
    auto edited = std::make_shared<PhTimeline>(timeline());
    change(*edited);
    ASSERT_TRUE(host->setProperty("timeline", PhVariant(edited)));
  }

  struct Scene : PhSceneComposite {
    using PhSceneComposite::setSceneState;
  };
  Scene scene;
  PhLayer *canvas = nullptr;
  std::shared_ptr<PhTimelineLayerComponent> host;
  std::vector<std::unique_ptr<PhCommand>> steps;
};

} // namespace

// Each letter goes as it did, by its own size, however many there are.
TEST_F(PhOwnPartsTest, LettersMoveInAnotherTextAsInTheirOwn) {
  PhLayer *title = textLayer("Hello", 100);
  letters("riseIn", title, 1.0);
  Animator *own = all<Animator>(title)[0];
  own->setPosition({30.0f, -80.0f});
  own->setRotation(25.0f);
  own->setLetterSpacing(4.0f);
  own->setSeed(7);
  const double each = 0.5, after = 0.04;
  ASSERT_NEAR(endOf(own, "progress"), 1.0 + each + 4 * after, 1e-6);

  const auto motion = saved(title);
  ASSERT_EQ(motion.parts.size(), 1u);
  EXPECT_EQ(motion.parts[0].name, "Rise In");
  PhLayer *longer = textLayer("Hello again", 50);
  put(motion, longer, 2.0);
  ASSERT_EQ(all<Animator>(longer).size(), 1u);
  Animator *other = all<Animator>(longer)[0];
  EXPECT_NE(other->id(), own->id());
  EXPECT_FLOAT_EQ(other->position().x(), 15.0f);
  EXPECT_FLOAT_EQ(other->position().y(), -40.0f);
  EXPECT_FLOAT_EQ(other->letterSpacing(), 2.0f);
  EXPECT_FLOAT_EQ(other->rotation(), 25.0f) << "no length";
  EXPECT_FLOAT_EQ(other->opacity(), 0.0f);
  EXPECT_EQ(other->seed(), 7);
  EXPECT_FLOAT_EQ(other->overlap(), own->overlap());
  EXPECT_FLOAT_EQ(other->progress(), 1.0f) << "to be read without it";
  EXPECT_NEAR(beginOf(other, "progress"), 2.0, 1e-6);
  EXPECT_NEAR(endOf(other, "progress"), 2.0 + each + 9 * after, 1e-5);
  EXPECT_EQ(timeline().tracks()[static_cast<size_t>(trackOf(other))].name,
            "Hello again › Rise In");

  // It takes no longer than those there are, and then more go at once.
  PhLayer *longest = textLayer(std::string(400, 'a').c_str(), 100);
  put(motion, longest, 0.0);
  const Animator *many = all<Animator>(longest)[0];
  EXPECT_NEAR(endOf(many, "progress"), PhTextMotions::kLongest, 1e-5);
  EXPECT_NEAR(PhTextMotions::kLongest / (1.0 + 399 * (1.0 - many->overlap())),
              each, 1e-2);

  // Nothing where there is no text, and it is one step.
  PhLayer *plain = canvas->createChild("Plain");
  EXPECT_FALSE(PhOwnMotions::takes(motion, {plain}));
  EXPECT_TRUE(PhOwnMotions::takes(motion, {longer}));
  EXPECT_FALSE(PhOwnMotions::placed(scene, host.get(), {plain->id()}, motion,
                                    -1, 0.0, "Test")
                   .step);
  const size_t tracks = timeline().tracks().size();
  steps.back()->undo();
  EXPECT_TRUE(all<Animator>(longest).empty());
  EXPECT_EQ(timeline().tracks().size(), tracks - 1);
}

// What goes through a text does so at its pace too, and phrases are words.
TEST_F(PhOwnPartsTest, AWaveGoesThroughAnotherTextAsFast) {
  PhLayer *title = textLayer("Hello", 100);
  letters("wave", title, 0.0);
  const Animator *own = all<Animator>(title)[0];
  const auto motion = saved(title);
  PhLayer *longer = textLayer("Hello again and more", 100);
  letters("wave", longer, 5.0);
  const Animator *made = all<Animator>(longer)[0];
  const double end = made->end(), until = endOf(made, "offset") - 5.0;
  steps.back()->undo();
  put(motion, longer, 5.0);
  const Animator *other = all<Animator>(longer)[0];
  EXPECT_NEAR(other->end(), end, 1e-4);
  EXPECT_LT(other->end(), own->end());
  EXPECT_NEAR(endOf(other, "offset") - 5.0, until, 1e-4);
  EXPECT_NEAR(at(other, "offset", 5.0), -end, 1e-4);
  EXPECT_NEAR(at(other, "offset", 9.0), 1.0, 1e-4);

  PhLayer *words = textLayer("One two", 100);
  letters("riseIn", words, 0.0, Animator::Unit::Words);
  PhLayer *japanese = textLayer("今日は天気がいいですね", 100);
  put(saved(words, "Words"), japanese, 0.0);
  EXPECT_EQ(all<Animator>(japanese)[0]->unit(), Animator::Unit::Phrases);
}

// All a layer does is one motion: what it does itself, how its letters come,
// how they go and what goes over them.
TEST_F(PhOwnPartsTest, AMotionIsOfTheLayerAndWhatIsOnIt) {
  PhLayer *title = textLayer("Title", 100);
  title->getComponent<PhTextLayerComponent>()->setColor(
      {0.1f, 0.1f, 0.1f, 1.0f});
  letters("popIn", title, 0.5);
  letters("fadeOut", title, 4.0);
  wipe("wipeOutLeft", title, 4.5);
  run(PhShineMotions::placed(scene, host.get(), {title->id()}, 2.0, "Test"));
  all<Shine>(title)[0]->setColor({1.0f, 0.5f, 0.0f, 1.0f});
  EXPECT_FLOAT_EQ(all<Shine>(title)[0]->dim(), 0.0f);
  edit([&](PhTimeline &to) {
    const int track = trackIn(to, *title);
    const auto subject = PhMotionPresets::subjectOf(*title);
    PhMotionPresets::put(to, track, 0.0, *PhMotionPresets::find("fadeIn"),
                         subject);
  });
  const auto motion = saved(title);
  EXPECT_EQ(motion.parts.size(), 4u);

  PhLayer *other = textLayer("Other", 100);
  other->setOpacity(0.5f);
  put(motion, other, 10.0);
  const auto letter = all<Animator>(other);
  ASSERT_EQ(letter.size(), 2u);
  ASSERT_EQ(all<Wipe>(other).size(), 1u);
  ASSERT_EQ(all<Shine>(other).size(), 1u);
  const Shine *shine = all<Shine>(other)[0];
  EXPECT_FLOAT_EQ(shine->color().g, 0.5f);
  EXPECT_GT(shine->dim(), 0.0f) << "white as it is";
  EXPECT_NEAR(at(other, "opacity", 20.0), 0.5, 1e-6);
  const auto mine = all<Animator>(title);
  for (const auto &[one, two, path] :
       {std::tuple<const PhObject *, const PhObject *, const char *>{
            mine[0], letter[0], "progress"},
        {mine[1], letter[1], "progress"},
        {all<Wipe>(title)[0], all<Wipe>(other)[0], "progress"},
        {all<Shine>(title)[0], shine, "progress"}})
    for (double time = 0.0; time < 7.0; time += 0.1)
      ASSERT_NEAR(at(one, path, time), at(two, path, 10.0 + time), 1e-5)
          << time;

  // On a layer with no text there is all but the letters.
  PhLayer *plain = canvas->createChild("Plain");
  put(motion, plain, 0.0);
  EXPECT_TRUE(all<Animator>(plain).empty());
  EXPECT_EQ(all<Wipe>(plain).size(), 1u);
  EXPECT_NEAR(at(plain, "opacity", 9.0), 1.0, 1e-6);
}

// Two that come in at once do so together, and what was there goes.
TEST_F(PhOwnPartsTest, TheyAreBesideEachOtherAndInsteadOfOthers) {
  PhLayer *title = textLayer("Title", 100);
  letters("riseIn", title, 0.0);
  Animator *first = all<Animator>(title)[0];
  // Another by hand, with keys as somebody sets them.
  auto second = std::make_shared<Animator>();
  second->setRotation(90.0f);
  second->setUnit(Animator::Unit::Words);
  title->addComponent(second);
  edit([&](PhTimeline &to) {
    const int track = trackIn(to, *second);
    auto tracks = to.tracks();
    auto &animation =
        tracks[static_cast<size_t>(track)].clips.emplace_back().animation;
    auto &progress = animation.track("progress", "float").channel(0);
    progress.insertKey({0.2, 0.0});
    progress.insertKey({0.5, 0.7});
    progress.insertKey({1.0, 1.0});
    auto &turn = animation.track("rotation", "float").channel(0);
    turn.insertKey({0.1, 90.0});
    turn.insertKey({0.9, 10.0});
    to.setTracks(tracks);
  });
  const auto motion = saved(title);
  ASSERT_EQ(motion.parts.size(), 2u);
  EXPECT_EQ(motion.parts[1].name, "");

  PhLayer *other = textLayer("Other", 100);
  letters("popIn", other, 3.0);
  put(motion, other, 3.0);
  const auto two = all<Animator>(other);
  ASSERT_EQ(two.size(), 2u) << "one of them is where the other was";
  EXPECT_FLOAT_EQ(two[0]->scale().x(), 1.0f);
  EXPECT_FLOAT_EQ(two[0]->position().y(), first->position().y());
  for (double time = 0.0; time < 2.0; time += 0.05) {
    ASSERT_NEAR(at(two[0], "progress", 3.0 + time), at(first, "progress", time),
                1e-5);
    ASSERT_NEAR(at(two[1], "progress", 3.0 + time),
                at(second.get(), "progress", time), 1.1e-3)
        << time;
    ASSERT_NEAR(at(two[1], "rotation", 3.0 + time),
                at(second.get(), "rotation", time), 1e-4)
        << time;
  }
  // Put again they take their own place, and one there is takes that of both
  // no more than of one.
  put(motion, other, 3.0);
  EXPECT_EQ(all<Animator>(other).size(), 2u);
  EXPECT_NEAR(at(all<Animator>(other)[1], "rotation", 3.9), 10.0, 1e-4);
}

// Only of what is keyed beside its way in: nothing is known of when that is.
TEST_F(PhOwnPartsTest, AnyKeysOfAnAnimatorAreAMotion) {
  PhLayer *title = textLayer("Title", 100);
  auto own = std::make_shared<Animator>();
  own->setSelection(Animator::Selection::Range);
  title->addComponent(own);
  edit([&](PhTimeline &to) {
    const int track = trackIn(to, *own);
    auto tracks = to.tracks();
    auto &way =
        tracks[static_cast<size_t>(track)].clips.emplace_back().animation.track(
            "position", "Vector2f");
    for (size_t c : {0u, 1u}) {
      way.channel(c).insertKey({1.0, 0.0});
      way.channel(c).insertKey({2.0, c == 0 ? 10.0 : 40.0});
    }
    to.setTracks(tracks);
  });
  PhLayer *other = textLayer("Other", 200);
  put(saved(title), other, 3.0);
  const Animator *made = all<Animator>(other)[0];
  EXPECT_EQ(made->selection(), Animator::Selection::Range);
  EXPECT_NEAR(at(made, "position", 3.0), 0.0, 1e-6);
  EXPECT_NEAR(at(made, "position", 4.0), 20.0, 1e-5) << "as large as the text";
}

// From the left is from the left, whichever way the other layer is turned.
TEST_F(PhOwnPartsTest, EdgesAndLightGoAsTheyWereSeen) {
  PhLayer *layer = canvas->createChild("Layer");
  layer->setRotation(90.0f);
  wipe("wipeInLeft", layer, 0.0);
  all<Wipe>(layer)[0]->setSoftness(0.4f);
  run(PhShineMotions::placed(scene, host.get(), {layer->id()}, 2.0, "Test"));
  const auto motion = saved(layer);

  PhLayer *turned = canvas->createChild("Turned");
  turned->setRotation(-170.0f);
  put(motion, turned, 1.0);
  const Wipe *wiped = all<Wipe>(turned)[0];
  EXPECT_NEAR(std::abs(wiped->angle()), 180.0f, 1e-3f) << "along its sides";
  EXPECT_FLOAT_EQ(wiped->softness(), 0.4f);
  EXPECT_TRUE(wiped->leavesAll());
  const auto like = PhShineMotions::shineFor(*turned);
  EXPECT_NEAR(
      std::remainder(all<Shine>(turned)[0]->angle() - like->angle(), 360.0f),
      0.0f, 1e-3f);

  // At an angle somebody gave it, it is at that as it is seen.
  all<Wipe>(layer)[0]->setAngle(30.0f);
  PhLayer *upright = canvas->createChild("Upright");
  put(saved(layer, "Across"), upright, 1.0);
  const auto seen = [&](PhLayer *on) {
    const PhMatrix4f place = PhWipeMotions::placeOf(*on);
    const double turn = all<Wipe>(on)[0]->angle() * std::numbers::pi / 180.0;
    return std::atan2(
        place(1, 0) * std::cos(turn) + place(1, 1) * std::sin(turn),
        place(0, 0) * std::cos(turn) + place(0, 1) * std::sin(turn));
  };
  EXPECT_NEAR(seen(upright), seen(layer), 1e-5);
}

// To what is written there, by the counter there is.
TEST_F(PhOwnPartsTest, ANumberCountsUpInAnotherTextAsInItsOwn) {
  PhLayer *title = textLayer("1,200 of 5,000", 100);
  run(PhTextMotions::countedUp(scene, host.get(), {title->id()}, 2, 1.0,
                               "Test"));
  Counter *own = all<Counter>(title)[0];
  own->setFrom(1000.0);
  own->setEvenDigits(false);
  edit([&](PhTimeline &to) {
    PhKeyEdits::Keys last{{trackOf(own), 0, "progress", 3.0}};
    ASSERT_TRUE(PhKeyEdits::move(to, last, 1.5));
  });
  const auto motion = saved(title);
  ASSERT_EQ(motion.parts.size(), 1u);
  EXPECT_EQ(motion.parts[0].name, "Count Up");

  PhLayer *other = textLayer("3 and 70 and 9", 50);
  put(motion, other, 4.0);
  ASSERT_EQ(all<Counter>(other).size(), 1u);
  Counter *made = all<Counter>(other)[0];
  EXPECT_EQ(made->number(), 2);
  EXPECT_EQ(made->from(), 1000.0);
  EXPECT_FALSE(made->evenDigits());
  EXPECT_FLOAT_EQ(made->progress(), 1.0f) << "to be read without it";
  EXPECT_NEAR(beginOf(made, "progress"), 4.0, 1e-6);
  EXPECT_NEAR(endOf(made, "progress"), 7.5, 1e-6);
  for (double time = 0.0; time < 4.0; time += 0.1)
    ASSERT_NEAR(at(made, "progress", 4.0 + time),
                at(own, "progress", 1.0 + time), 1e-6);
  EXPECT_EQ(timeline().tracks()[static_cast<size_t>(trackOf(made))].name,
            "3 and 70 and 9 › Count Up");

  // A text has one, whatever that does.
  made->setNumber(1);
  made->setFrom(5.0);
  made->setEnabled(false);
  put(motion, other, 10.0);
  ASSERT_EQ(all<Counter>(other).size(), 1u);
  EXPECT_EQ(made->number(), 2);
  EXPECT_EQ(made->from(), 1000.0);
  EXPECT_TRUE(made->isEnabled());
  EXPECT_EQ(keysOf(made, "progress")->channels()[0].keyCount(), 4u);
  EXPECT_NEAR(at(made, "progress", 9.0), 1.0, 1e-6);
  EXPECT_NEAR(at(made, "progress", 10.0), 0.0, 1e-6);
  steps.back()->undo();
  EXPECT_EQ(made->number(), 1);
  EXPECT_FALSE(made->isEnabled());
  EXPECT_EQ(keysOf(made, "progress")->channels()[0].keyCount(), 2u);

  EXPECT_FALSE(PhOwnMotions::takes(motion, {textLayer("Only 1", 100)}));
  EXPECT_FALSE(PhOwnMotions::takes(motion, {canvas->createChild("Plain")}));
}

namespace {

// Shapes, and the motions that draw them.
class PhOwnDrawingTest : public PhOwnPartsTest {
protected:
  enum class Has { Fill, Line, Both, Several };
  PhLayer *shape(Has has, PhLayer *under = nullptr) {
    PhLayer *layer = (under ? under : canvas)->createChild("Shape");
    layer->setSize({300.0f, 100.0f});
    auto own = std::make_shared<Shape>();
    layer->addComponent(own);
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    if (has == Has::Line)
      own->setFill(Shape::Fill::None);
    if (has != Has::Fill)
      own->setLineWidth(6.0f);
    if (has != Has::Several)
      return layer;
    auto line = std::make_shared<Line>();
    line->setLineWidth(3.0f);
    layer->addComponent(line);
    layer->addComponent(std::make_shared<Fill>());
    return layer;
  }
  static Shape *of(PhLayer *layer) { return layer->getComponent<Shape>(); }
  void draw(const char *id, PhLayer *on, double time) {
    run(PhShapeMotions::placed(scene, host.get(), {on->id()},
                               *PhShapeMotions::find(id), time, "Test"));
  }
  // Another like it, which one motion is put on and then the other.
  struct Curves {
    std::vector<std::vector<double>> values;
    std::vector<std::string> names;
  };
  Curves curvesOf(PhLayer *layer) {
    Curves curves;
    for (PhComponent *component : layer->nodeComponents())
      for (const char *path :
           {"lineStart", "lineEnd", "lineWidth", "fillOpacity"})
        if (keysOf(component, path)) {
          curves.names.push_back(std::to_string(curves.names.size()) + path);
          for (double time = 0.0; time < 14.0; time += 0.05)
            curves.values.resize(curves.names.size()),
                curves.values.back().push_back(at(component, path, time));
        }
    return curves;
  }
  void expectSame(const Curves &one, const Curves &other) {
    ASSERT_EQ(one.names, other.names);
    for (size_t i = 0; i < one.names.size(); ++i)
      for (size_t t = 0; t < one.values[i].size(); ++t)
        ASSERT_NEAR(one.values[i][t], other.values[i][t], 1e-4)
            << one.names[i] << " at " << t * 0.05;
  }
  // Keys as somebody sets them.
  void setKeys(PhObject *object, const char *path,
               const std::vector<std::pair<double, double>> &keys,
               PhKeyInterp interp = PhKeyInterp::Auto) {
    edit([&](PhTimeline &to) {
      int track = trackOf(object);
      if (track < 0)
        track = trackIn(to, *object);
      auto tracks = to.tracks();
      auto &clips = tracks[static_cast<size_t>(track)].clips;
      if (clips.empty())
        clips.emplace_back();
      auto &channel = clips[0].animation.track(path, "float").channel(0);
      for (const auto &[time, value] : keys)
        channel.insertKey({time, value, interp});
      to.setTracks(tracks);
    });
  }
};

} // namespace

// Whatever it is saved of, it does on any shape what it is that it is there.
TEST_F(PhOwnDrawingTest, AShapeIsDrawnAsTheMotionThereIsDrawsIt) {
  for (const PhShapeMotions::Motion &motion : PhShapeMotions::all()) {
    const auto like = [&](PhLayer *layer) {
      of(layer)->setLineStart(0.2f);
      of(layer)->setLineEnd(0.6f);
      of(layer)->setFillOpacity(0.5f);
      return layer;
    };
    for (const Has from : {Has::Fill, Has::Line, Has::Both, Has::Several}) {
      PhLayer *source = shape(from);
      draw(motion.id, source, 1.0);
      const auto comes =
          PhShapeMotions::sideOf(timeline(), keysOn(source), componentOf());
      ASSERT_TRUE(comes);
      EXPECT_TRUE(comes->isKnown);
      EXPECT_EQ(comes->comes, motion.kind == PhMotionPresets::Kind::In);
      // What it is said to be is what is seen.
      const auto own = saved(source, "Mine", !comes->comes);
      ASSERT_TRUE(own.drawing);
      EXPECT_TRUE(own.parts.empty());
      EXPECT_TRUE(own.keys.tracks().empty());
      for (const Has to : {Has::Fill, Has::Line, Has::Both, Has::Several}) {
        SCOPED_TRACE(std::string(motion.id) + " of " +
                     std::to_string(static_cast<int>(from)) + " on " +
                     std::to_string(static_cast<int>(to)));
        PhLayer *one = like(shape(to)), *other = like(shape(to));
        draw(motion.id, one, 3.0);
        ASSERT_TRUE(PhOwnMotions::takes(own, {other}));
        put(own, other, 3.0);
        ASSERT_NO_FATAL_FAILURE(expectSame(curvesOf(other), curvesOf(one)));
        EXPECT_FLOAT_EQ(of(other)->lineWidth(), of(one)->lineWidth());
        EXPECT_FLOAT_EQ(of(other)->fillOpacity(), of(one)->fillOpacity());
        EXPECT_EQ(of(other)->lineColor(), of(one)->lineColor());
      }
    }
  }
}

// One after the other, with what else the layer does; and there again, or
// after another, as those there are.
TEST_F(PhOwnDrawingTest, ShapesUnderALayerAreDrawnOneAfterTheOther) {
  PhLayer *source = shape(Has::Fill);
  edit([&](PhTimeline &to) {
    const int track = trackIn(to, *source);
    PhMotionPresets::put(to, track, 0.0, *PhMotionPresets::find("fadeIn"),
                         PhMotionPresets::subjectOf(*source));
  });
  draw("drawOn", source, 0.5);
  const auto motion = saved(source);
  ASSERT_TRUE(motion.drawing);
  EXPECT_NEAR(motion.drawing->after, 0.5, 1e-6);
  EXPECT_EQ(motion.keys.tracks().size(), 1u);

  PhLayer *logo = canvas->createChild("Logo");
  PhLayer *first = shape(Has::Fill, logo), *second = shape(Has::Line, logo);
  put(motion, logo, 2.0);
  EXPECT_NEAR(at(logo, "opacity", 2.0), 0.0, 1e-6);
  EXPECT_NEAR(at(of(first), "lineEnd", 2.5), 0.0, 1e-6);
  EXPECT_GT(at(of(first), "lineEnd", 2.6), 0.01);
  EXPECT_NEAR(at(of(second), "lineEnd", 2.58), 0.0, 1e-6);
  EXPECT_GT(at(of(second), "lineEnd", 2.68), 0.01);
  EXPECT_EQ(keysOf(of(second), "lineWidth"), nullptr) << "it has a line";
  const Curves once = curvesOf(first);
  put(motion, logo, 2.0);
  ASSERT_NO_FATAL_FAILURE(expectSame(curvesOf(first), once));
  // Off, and on again.
  draw("drawOff", logo, 5.0);
  put(motion, logo, 8.0);
  EXPECT_NEAR(at(of(first), "lineStart", 6.5), 1.0, 1e-6);
  EXPECT_NEAR(at(of(first), "lineStart", 9.0), 0.0, 1e-6);
  EXPECT_NEAR(at(of(first), "lineEnd", 13.0), 1.0, 1e-6);
  EXPECT_NEAR(at(of(first), "fillOpacity", 13.0), 1.0, 1e-6);
  EXPECT_NEAR(at(of(first), "lineWidth", 13.0), 0.0, 1e-6);
  const size_t tracks = timeline().tracks().size();
  steps.back()->undo();
  EXPECT_EQ(timeline().tracks().size(), tracks);
  EXPECT_NEAR(at(of(first), "fillOpacity", 13.0), 0.0, 1e-6);

  EXPECT_FALSE(PhOwnMotions::placed(scene, host.get(),
                                    {textLayer("Text", 100)->id()},
                                    {{}, {}, motion.drawing}, -1, 0.0, "Test")
                   .step)
      << "no shape";
}

// With what somebody made of the keys, each line in its own way.
TEST_F(PhOwnDrawingTest, KeysOfAnySortDrawAShape) {
  PhLayer *source = shape(Has::Several);
  Line *line = all<Line>(source)[0];
  Shape *own = of(source);
  own->setFillOpacity(0.8f);
  setKeys(own, "lineEnd", {{1.0, 0.0}, {1.5, 0.9}, {2.0, 1.0}});
  setKeys(own, "lineWidth", {{1.0, 18.0}, {2.0, 6.0}});
  setKeys(own, "fillOpacity", {{1.5, 0.0}, {2.5, 0.8}}, PhKeyInterp::Linear);
  setKeys(line, "lineStart", {{1.2, 1.0}, {2.2, 0.0}});
  const auto motion = saved(source);
  ASSERT_TRUE(motion.drawing);
  EXPECT_FALSE(motion.drawing->isLineOnlyThere);
  EXPECT_TRUE(motion.drawing->hasFill);

  PhLayer *other = shape(Has::Several);
  Line *its = all<Line>(other)[0];
  of(other)->setLineEnd(0.5f);
  of(other)->setLineWidth(2.0f);
  of(other)->setFillOpacity(0.4f);
  put(motion, other, 4.0);
  for (double time = 0.0; time < 2.0; time += 0.05) {
    ASSERT_NEAR(at(of(other), "lineEnd", 4.0 + time),
                at(own, "lineEnd", 1.0 + time) / 2.0, 1e-3)
        << time;
    ASSERT_NEAR(at(of(other), "lineWidth", 4.0 + time),
                at(own, "lineWidth", 1.0 + time) / 3.0, 1e-2);
    ASSERT_NEAR(at(of(other), "fillOpacity", 4.0 + time),
                at(own, "fillOpacity", 1.0 + time) / 2.0, 1e-3);
    ASSERT_NEAR(at(its, "lineStart", 4.0 + time),
                at(line, "lineStart", 1.0 + time), 1e-3);
  }
  // One that has a fill only gets a line for as long as it takes.
  PhLayer *filled = shape(Has::Fill);
  put(motion, filled, 4.0);
  EXPECT_GT(at(of(filled), "lineWidth", 4.1), 0.5);
  EXPECT_NEAR(at(of(filled), "lineWidth", 9.0), 0.0, 1e-6);
  EXPECT_NEAR(at(of(filled), "fillOpacity", 9.0), 1.0, 1e-6);

  // One that is there all the time does not say if it comes or goes.
  PhLayer *thin = shape(Has::Line);
  setKeys(of(thin), "lineWidth", {{0.0, 6.0}, {1.0, 12.0}});
  const auto side =
      PhShapeMotions::sideOf(timeline(), keysOn(thin), componentOf());
  ASSERT_TRUE(side);
  EXPECT_FALSE(side->isKnown);
  for (const bool comesTo : {true, false}) {
    PhLayer *wide = shape(Has::Line);
    of(wide)->setLineWidth(30.0f);
    put(saved(thin, "Grow", comesTo), wide, 0.0);
    EXPECT_NEAR(at(of(wide), "lineWidth", 0.0), comesTo ? 15.0 : 30.0, 1e-3);
    EXPECT_NEAR(at(of(wide), "lineWidth", 5.0), comesTo ? 30.0 : 60.0, 1e-3);
  }

  // On and off again is one motion too.
  PhLayer *both = shape(Has::Fill);
  draw("drawOn", both, 0.0);
  draw("drawOff", both, 3.0);
  PhLayer *half = shape(Has::Fill);
  of(half)->setFillOpacity(0.5f);
  put(saved(both, "On and Off"), half, 0.0);
  EXPECT_NEAR(at(of(half), "fillOpacity", 2.0), 0.5, 1e-3);
  EXPECT_NEAR(at(of(half), "fillOpacity", 4.5), 0.0, 1e-3);
  EXPECT_NEAR(at(of(half), "lineEnd", 2.0), 1.0, 1e-3);
  EXPECT_NEAR(at(of(half), "lineStart", 4.5), 1.0, 1e-3);
}

namespace {

// Shapes whose colours, corners and paths are keyed.
class PhOwnLooksTest : public PhOwnDrawingTest {
protected:
  struct When {
    double time;
    PhVariant value;
  };
  static PhVariant color(float r, float g, float b) {
    return PhVariant(std::make_shared<PhColor>(r, g, b, 1.0f));
  }
  static PhVariant path(const PhVectorShape2d &shape) {
    return PhVariant(std::make_shared<PhVectorShape2d>(shape));
  }
  static PhVectorShape2d like(Shape::Kind kind) {
    Shape shape;
    shape.setKind(kind);
    return shape.asPath();
  }
  void look(PhObject *object, const char *path, const char *type,
            const std::vector<When> &keys,
            PhKeyInterp interp = PhKeyInterp::Auto) {
    edit([&](PhTimeline &to) {
      int track = trackOf(object);
      if (track < 0)
        track = trackIn(to, *object);
      auto tracks = to.tracks();
      auto &clips = tracks[static_cast<size_t>(track)].clips;
      if (clips.empty())
        clips.emplace_back();
      auto &property = clips[0].animation.track(path, type);
      using Registry = PhAnimationAdapterRegistry;
      const auto *known = Registry::find(type);
      const auto &adapter = known ? *known : *Registry::scalarFallback();
      property.ensureChannels(static_cast<size_t>(adapter.channelCount()));
      for (const When &key : keys) {
        const auto made =
            adapter.keysOf(adapter.numbersOf(key.value), key.time, interp);
        for (size_t c = 0; c < made.size(); ++c)
          property.channel(c).insertKey(made[c]);
      }
      to.setTracks(tracks);
    });
  }
  PhVariant seen(const PhObject *object, const char *path, double time) {
    const auto *keys = keysOf(object, path);
    return keys ? keys->sample(time) : PhVariant();
  }
  void expectColor(const PhObject *object, const char *path, double time,
                   PhColor is) {
    const auto color = seen(object, path, time).getAs<PhColor>();
    ASSERT_TRUE(color) << path;
    EXPECT_NEAR(color->r, is.r, 2e-3) << path << " at " << time;
    EXPECT_NEAR(color->g, is.g, 2e-3) << path << " at " << time;
    EXPECT_NEAR(color->b, is.b, 2e-3) << path << " at " << time;
  }
  // The farthest a point of one is from the nearest of the other.
  static double apart(const PhVectorShape2d &one,
                      const PhVectorShape2d &other) {
    const auto matched = PhVectorShape2d::matched(one, other);
    double most = 0.0;
    const auto &a = matched.first.outline().knots();
    const auto &b = matched.second.outline().knots();
    if (a.size() != b.size())
      return 1e9;
    for (size_t i = 0; i < a.size(); ++i)
      most = std::max<double>(most, (a[i].position - b[i].position).norm());
    return most;
  }
  double apartAt(const PhObject *object, double time,
                 const PhVectorShape2d &from) {
    const auto is = seen(object, "vectorShape", time).getAs<PhVectorShape2d>();
    return is ? apart(*is, from) : 1e9;
  }
};

} // namespace

// What a shape is by itself stays that of each, and all else goes as it did.
TEST_F(PhOwnLooksTest, ColorsGoToTheOnesAShapeHas) {
  PhLayer *source = shape(Has::Several);
  Shape *own = of(source);
  Line *line = all<Line>(source)[0];
  own->setFillColor({1.0f, 0.0f, 0.0f, 1.0f});
  look(own, "fillColor", "Color",
       {{1.0, color(1, 0, 0)}, {1.5, color(1, 1, 1)}, {2.0, color(1, 0, 0)}});
  look(own, "lineColor", "Color",
       {{1.0, color(0, 1, 0)}, {2.0, color(1, 1, 0)}}, PhKeyInterp::Linear);
  look(line, "lineColor", "Color",
       {{1.2, color(1, 1, 1)}, {2.2, color(0, 0, 0)}}, PhKeyInterp::Linear);
  line->setLineColor({0.0f, 0.0f, 0.0f, 1.0f});
  own->setLineColor({1.0f, 1.0f, 0.0f, 1.0f});
  const auto side =
      PhShapeLooks::sideOf(timeline(), keysOn(source), componentOf());
  ASSERT_TRUE(side);
  EXPECT_FALSE(side->isKnown);
  EXPECT_TRUE(side->comes);

  const auto motion = saved(source);
  EXPECT_FALSE(motion.drawing);
  ASSERT_TRUE(motion.looks);
  PhLayer *other = shape(Has::Several);
  Line *its = all<Line>(other)[0];
  const PhColor blue(0.0f, 0.0f, 1.0f, 1.0f), pink(1.0f, 0.5f, 0.5f, 1.0f);
  of(other)->setFillColor(blue);
  of(other)->setLineColor(pink);
  its->setLineColor(blue);
  put(motion, other, 4.0);
  expectColor(of(other), "fillColor", 4.0, blue);
  expectColor(of(other), "fillColor", 4.5, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  expectColor(of(other), "fillColor", 5.0, blue);
  // All of a colour on the same way, also what was the same in both keys.
  const auto part = seen(of(other), "fillColor", 4.2).getAs<PhColor>();
  ASSERT_TRUE(part);
  EXPECT_NEAR(part->r, part->g, 1e-4);
  EXPECT_NEAR(part->g, seen(own, "fillColor", 1.2).getAs<PhColor>()->g, 2e-3);
  expectColor(of(other), "lineColor", 4.0, PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  expectColor(of(other), "lineColor", 5.0, pink);
  expectColor(its, "lineColor", 4.2, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  expectColor(its, "lineColor", 4.7, PhColor(0.5f, 0.5f, 1.0f, 1.0f));
  expectColor(its, "lineColor", 5.2, blue);
  // Once more there it is the same.
  put(motion, other, 4.0);
  expectColor(of(other), "fillColor", 4.0, blue);
  expectColor(its, "lineColor", 5.2, blue);
  // And after that; in between it stays.
  put(motion, other, 7.0);
  expectColor(its, "lineColor", 6.0, blue);
  expectColor(its, "lineColor", 8.2, blue);
  steps.back()->undo();
  expectColor(its, "lineColor", 8.2, blue);
  EXPECT_NEAR(keysOf(its, "lineColor")->endTime(), 5.2, 1e-6);

  // Away from it, when it was that at first.
  PhLayer *third = shape(Has::Several);
  of(third)->setLineColor(pink);
  put(saved(source, "Away", false), third, 0.0);
  expectColor(of(third), "lineColor", 0.0, pink);
  expectColor(of(third), "lineColor", 1.0, PhColor(1.0f, 1.0f, 0.0f, 1.0f));

  // A line that is not there is no line for it, nor is a colour that a
  // gradient has the place of.
  PhLayer *filled = shape(Has::Fill);
  put(motion, filled, 0.0);
  EXPECT_NE(keysOf(of(filled), "fillColor"), nullptr);
  EXPECT_EQ(keysOf(of(filled), "lineColor"), nullptr);
  of(filled)->setFill(Shape::Fill::Linear);
  EXPECT_FALSE(PhOwnMotions::takes(motion, {filled}));
  EXPECT_FALSE(PhOwnMotions::takes(motion, {textLayer("Text", 100)}));
}

TEST_F(PhOwnLooksTest, CornersGoByTheSizeOfTheShape) {
  PhLayer *source = shape(Has::Fill);
  of(source)->setCornerRadius(10.0f);
  setKeys(of(source), "cornerRadius", {{1.0, 10.0}, {1.5, 50.0}, {2.0, 10.0}});
  const auto motion = saved(source, "Mine", {});
  ASSERT_TRUE(motion.looks);
  EXPECT_TRUE(
      PhShapeLooks::sideOf(timeline(), keysOn(source), componentOf())->isKnown);
  // As many times as round, or as far round on one that is not.
  PhLayer *round = shape(Has::Fill), *sharp = shape(Has::Fill);
  sharp->setSize({600.0f, 200.0f});
  of(round)->setCornerRadius(4.0f);
  put(motion, {round}, 0.0);
  put(motion, {sharp}, 0.0);
  EXPECT_NEAR(at(of(round), "cornerRadius", 0.0), 4.0, 1e-4);
  EXPECT_NEAR(at(of(round), "cornerRadius", 0.5), 20.0, 1e-4);
  EXPECT_NEAR(at(of(round), "cornerRadius", 0.2),
              at(of(source), "cornerRadius", 1.2) * 0.4, 1e-2);
  EXPECT_NEAR(at(of(sharp), "cornerRadius", 0.0), 0.0, 1e-4);
  EXPECT_NEAR(at(of(sharp), "cornerRadius", 0.5), 80.0, 1e-4);
  EXPECT_NEAR(at(of(sharp), "cornerRadius", 1.0), 0.0, 1e-4);
  // One that has none.
  PhLayer *disc = shape(Has::Fill);
  of(disc)->setKind(Shape::Kind::Ellipse);
  EXPECT_FALSE(PhOwnMotions::takes(motion, {disc}));

  // Those under a layer one after the other.
  PhLayer *group = canvas->createChild("Group");
  PhLayer *first = shape(Has::Fill, group), *second = shape(Has::Fill, group);
  put(motion, group, 3.0);
  EXPECT_NEAR(beginOf(of(first), "cornerRadius"), 3.0, 1e-6);
  EXPECT_GT(at(of(first), "cornerRadius", 3.05), 0.1);
  EXPECT_NEAR(at(of(second), "cornerRadius", 3.05), 0.0, 1e-6);
  EXPECT_GT(endOf(of(second), "cornerRadius"),
            endOf(of(first), "cornerRadius") + 0.01);
}

// It becomes something else and what it is again, whatever that is.
TEST_F(PhOwnLooksTest, APathGoesToTheOneAShapeHas) {
  const PhVectorShape2d star = like(Shape::Kind::Star);
  PhLayer *source = shape(Has::Fill);
  Shape *own = of(source);
  const PhVectorShape2d box = own->asPath();
  own->setVectorShape(box);
  own->setKind(Shape::Kind::Path);
  look(own, "vectorShape", "VectorShape2d",
       {{1.0, path(box)}, {2.0, path(star)}, {3.0, path(box)}});
  const auto motion = saved(source);
  ASSERT_TRUE(motion.looks);

  PhLayer *disc = shape(Has::Fill);
  of(disc)->setKind(Shape::Kind::Ellipse);
  const PhVectorShape2d round = of(disc)->asPath();
  put(motion, disc, 0.0);
  EXPECT_EQ(of(disc)->kind(), Shape::Kind::Path);
  EXPECT_LT(apart(of(disc)->asPath(), round), 1e-3);
  EXPECT_LT(apartAt(of(disc), 0.0, round), 1e-3);
  EXPECT_LT(apartAt(of(disc), 1.0, star), 1e-3);
  EXPECT_LT(apartAt(of(disc), 2.0, round), 1e-3);
  EXPECT_GT(apartAt(of(disc), 0.5, round), 0.02);
  steps.back()->undo();
  EXPECT_EQ(of(disc)->kind(), Shape::Kind::Ellipse);
  EXPECT_EQ(keysOf(of(disc), "vectorShape"), nullptr);

  // From something to what it is.
  PhLayer *morph = shape(Has::Fill);
  of(morph)->setKind(Shape::Kind::Path);
  look(of(morph), "vectorShape", "VectorShape2d",
       {{0.0, path(star)}, {1.0, path(box)}});
  of(morph)->setVectorShape(box);
  put(saved(morph, "Morph", {}), disc, 2.0);
  EXPECT_LT(apartAt(of(disc), 2.0, star), 1e-3);
  EXPECT_LT(apartAt(of(disc), 3.0, round), 1e-3);
  EXPECT_LT(apart(of(disc)->asPath(), round), 1e-3) << "it is only shown";
  // In a scene that plays it is as it begins.
  PhLayer *playing = shape(Has::Fill);
  scene.setSceneState(PhScene::SceneState::Running);
  put(saved(morph, "Morph", {}), playing, 2.0);
  EXPECT_EQ(of(playing)->kind(), Shape::Kind::Path);
  EXPECT_LT(apart(of(playing)->asPath(), star), 1e-3);
  steps.back()->undo();
  EXPECT_EQ(of(playing)->kind(), Shape::Kind::Rectangle);
  scene.setSceneState(PhScene::SceneState::Stopped);
  // What is open becomes nothing that is closed.
  PhLayer *open = shape(Has::Line);
  PhVectorShape2d stroke = box;
  stroke.setClosed(false);
  of(open)->setVectorShape(stroke);
  of(open)->setKind(Shape::Kind::Path);
  EXPECT_FALSE(PhOwnMotions::takes(motion, {open}));
}

TEST_F(PhOwnLooksTest, GradientsAndPlacesOfThemGoAlong) {
  const auto gradient = [](PhColor from, PhColor to) {
    return PhVariant(std::make_shared<PhGradient>(
        std::vector<PhGradientStop>{{0.0f, from}, {1.0f, to}}));
  };
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 1.0f),
      white(1.0f, 1.0f, 1.0f, 1.0f);
  PhLayer *source = shape(Has::Fill), *other = shape(Has::Fill);
  for (PhLayer *each : {source, other})
    of(each)->setFill(Shape::Fill::Linear);
  of(source)->setProperty("fillGradient", gradient(red, white));
  of(other)->setProperty("fillGradient", gradient(blue, red));
  look(of(source), "fillGradient", "Gradient",
       {{0.0, gradient(white, white)}, {1.0, gradient(red, white)}});
  const auto motion = saved(source, "Mine", {});
  put(motion, other, 0.0);
  const auto stops = [&](double time) {
    return PhGradient::fromPlain(seen(of(other), "fillGradient", time))
        ->stops();
  };
  EXPECT_EQ(stops(0.0)[0].color, white);
  EXPECT_EQ(stops(1.0)[0].color, blue);
  EXPECT_EQ(stops(1.0)[1].color, red);
  EXPECT_NEAR(stops(0.5)[0].color.r, 0.5f, 0.05f);
}

// A text of one colour gets a gradient for them, from that colour on.
TEST_F(PhOwnLooksTest, ColorsOfTextsGoToOtherTexts) {
  using Text = PhTextLayerComponent;
  const auto textOf = [](PhLayer *layer) {
    return layer->getComponent<Text>();
  };
  const auto stops = [&](PhLayer *layer, double time) {
    const auto gradient =
        PhGradient::fromPlain(seen(textOf(layer), "fillGradient", time));
    return gradient ? gradient->stops() : std::vector<PhGradientStop>();
  };
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 0.5f);
  const auto *ocean = PhGradientMotions::find("ocean");
  PhLayer *source = textLayer("Source", 100);
  textOf(source)->setColor(red);
  run(PhGradientMotions::changed(scene, host.get(), {source->id()}, *ocean, 1.0,
                                 "Test"));
  const auto change = saved(source, "Change", {});
  ASSERT_TRUE(change.looks);
  EXPECT_TRUE(change.keys.tracks().empty());

  PhLayer *plain = textLayer("Plain", 100), *has = textLayer("Has", 100);
  textOf(plain)->setColor(blue);
  textOf(has)->setFill(Shape::Fill::Radial);
  textOf(has)->setFillGradient(PhGradient({{0.0f, blue}, {1.0f, red}}));
  ASSERT_TRUE(PhOwnMotions::takes(change, {plain}));
  put(change, std::vector{plain, has}, 3.0);
  EXPECT_EQ(textOf(plain)->fill(), Shape::Fill::Linear);
  EXPECT_EQ(textOf(has)->fill(), Shape::Fill::Radial);
  for (const PhGradientStop &stop : stops(plain, 3.0))
    EXPECT_EQ(stop.color, blue);
  EXPECT_EQ(stops(has, 3.0)[1].color, red);
  for (PhLayer *each : {plain, has}) {
    const auto last = stops(each, 9.0);
    ASSERT_EQ(last.size(), ocean->gradient.stops().size());
    EXPECT_EQ(last[0].color, ocean->gradient.stops()[0].color);
  }
  steps.back()->undo();
  EXPECT_EQ(textOf(plain)->fill(), Shape::Fill::Solid);
  EXPECT_EQ(textOf(plain)->color(), blue);
  EXPECT_TRUE(stops(plain, 3.0).empty());

  // What its own colour does by keys stays, and no shape has any of a text.
  look(textOf(plain), "color", "Color",
       {{0.0, color(1, 1, 1)}, {5.0, color(0, 0, 0)}});
  EXPECT_FALSE(PhOwnMotions::placed(scene, host.get(), {plain->id()}, change,
                                    -1, 1.0, "Test")
                   .step);
  EXPECT_FALSE(PhOwnMotions::takes(change, {shape(Has::Fill)}));

  // Single colours, and each of the texts under a layer.
  PhLayer *lined = textLayer("Lined", 100);
  textOf(lined)->setOutlineWidth(4.0f);
  textOf(lined)->setColor(red);
  look(textOf(lined), "color", "Color",
       {{0.0, color(1, 0, 0)}, {1.0, color(0, 1, 0)}});
  look(textOf(lined), "outlineColor", "Color",
       {{0.0, color(1, 1, 1)}, {1.0, color(0, 1, 0)}});
  const auto single = saved(lined, "Single", {});
  PhLayer *group = canvas->createChild("Group");
  PhLayer *one = textLayer("One", 100), *two = textLayer("Two", 100);
  for (PhLayer *each : {one, two})
    each->moveTo(*group);
  textOf(one)->setColor(blue);
  put(single, group, 0.0);
  expectColor(textOf(one), "color", 0.0, blue);
  expectColor(textOf(one), "color", 9.0, PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  EXPECT_NE(keysOf(textOf(two), "color"), nullptr);
  EXPECT_EQ(keysOf(textOf(one), "outlineColor"), nullptr) << "it has none";
  EXPECT_FALSE(PhShapeLooks::isLook(*textOf(one), "fontSize"));
}

// Colours that flow do so without an edge wherever they are put.
TEST_F(PhOwnLooksTest, ColorsOfTextsFlowOnOtherTexts) {
  using Text = PhTextLayerComponent;
  using Spread = Shape::Spread;
  const auto textOf = [](PhLayer *layer) {
    return layer->getComponent<Text>();
  };
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 1.0f);
  const PhGradient mixed({{0.0f, red}, {1.0f, blue}});
  PhLayer *source = textLayer("Source", 100);
  textOf(source)->setFill(Shape::Fill::Linear);
  textOf(source)->setFillGradient(mixed);
  textOf(source)->setGradientEnd({0.25f, 0.75f});
  textOf(source)->setGradientOver(Text::GradientOver::Letters);
  run(PhGradientMotions::flowing(scene, host.get(), {source->id()}, false, 0.0,
                                 "Test"));
  ASSERT_EQ(textOf(source)->gradientSpread(), Spread::Reflect);
  const double way = at(textOf(source), "gradientOffset", 1e3);
  ASSERT_GE(way, 2.0);
  // It is the same at both ends, and there is nothing to ask.
  const auto side =
      PhShapeLooks::sideOf(timeline(), keysOn(source), componentOf());
  ASSERT_TRUE(side);
  EXPECT_TRUE(side->isKnown);
  const auto motion = saved(source, "Flow", {});

  PhLayer *plain = textLayer("Plain", 100), *open = textLayer("Open", 100),
          *around = textLayer("Around", 100), *cone = textLayer("Cone", 100);
  textOf(plain)->setColor({0.0f, 1.0f, 0.0f, 0.5f});
  for (PhLayer *each : {open, around, cone})
    textOf(each)->setFill(Shape::Fill::Linear);
  textOf(cone)->setFill(Shape::Fill::Angular);
  textOf(cone)->setGradientOffset(0.25f);
  textOf(open)->setFillGradient(PhGradient({{0.0f, blue}, {1.0f, red}}));
  textOf(around)->setFillGradient(
      PhGradient({{0.0f, blue}, {0.5f, red}, {1.0f, blue}}));
  put(motion, std::vector{plain, open, around, cone}, 0.0);
  EXPECT_EQ(textOf(plain)->fill(), Shape::Fill::Linear);
  EXPECT_EQ(textOf(plain)->gradientSpread(), Spread::Reflect);
  EXPECT_NEAR(textOf(plain)->gradientEnd().x(), 0.25f, 1e-5);
  EXPECT_EQ(textOf(plain)->gradientOver(), Text::GradientOver::Letters);
  EXPECT_EQ(textOf(open)->gradientOver(), Text::GradientOver::Text);
  const auto given = textOf(plain)->fillGradient().stops();
  ASSERT_EQ(given.size(), 2u);
  EXPECT_EQ(given[0].color, PhColor(1.0f, 0.0f, 0.0f, 0.5f));
  EXPECT_EQ(textOf(open)->gradientSpread(), Spread::Reflect);
  EXPECT_EQ(textOf(open)->fillGradient().stops()[0].color, blue);
  EXPECT_EQ(textOf(around)->gradientSpread(), Spread::Repeat);
  EXPECT_NEAR(at(textOf(plain), "gradientOffset", 1e3), way, 1e-4);
  EXPECT_NEAR(at(textOf(open), "gradientOffset", 1e3), way, 1e-4);
  EXPECT_NEAR(at(textOf(around), "gradientOffset", 1e3), way / 2.0, 1e-4);
  EXPECT_NEAR(at(textOf(cone), "gradientOffset", 0.0), 0.25, 1e-4);
  EXPECT_NEAR(at(textOf(cone), "gradientOffset", 1e3), 0.25 + way / 2.0, 1e-4);
  steps.back()->undo();
  EXPECT_EQ(textOf(plain)->fill(), Shape::Fill::Solid);
  EXPECT_EQ(textOf(plain)->gradientOver(), Text::GradientOver::Text);
  EXPECT_EQ(textOf(open)->gradientSpread(), Spread::Pad);

  // Where the colours change while they flow they are the same until then.
  run(PhGradientMotions::changed(scene, host.get(), {source->id()},
                                 *PhGradientMotions::find("ocean"), 1.0,
                                 "Test"));
  put(saved(source, "Both", {}), std::vector{plain, open}, 0.0);
  const auto first = [&](PhLayer *layer, double time) {
    return PhGradient::fromPlain(seen(textOf(layer), "fillGradient", time))
        ->stops()[0]
        .color;
  };
  EXPECT_EQ(first(plain, 0.5), PhColor(1.0f, 0.0f, 0.0f, 0.5f));
  EXPECT_EQ(first(open, 0.5), blue);
  EXPECT_EQ(first(plain, 9.0), first(open, 9.0));
  EXPECT_NEAR(at(textOf(plain), "gradientOffset", 1e3), way, 1e-4);
  steps.back()->undo();

  // They flow to the end there is, wherever they begin.
  auto longer = std::make_shared<PhTimeline>(timeline());
  longer->setDuration(10.0);
  ASSERT_TRUE(host->setProperty("timeline", PhVariant(longer)));
  run(PhGradientMotions::flowing(scene, host.get(), {source->id()}, false, 0.0,
                                 "Test"));
  const auto whole = saved(source, "Whole", true);
  put(whole, std::vector{plain, cone}, 4.0);
  for (PhLayer *each : {plain, cone}) {
    const auto &keys =
        keysOf(textOf(each), "gradientOffset")->channels()[0].keys();
    ASSERT_EQ(keys.size(), 2u);
    EXPECT_NEAR(keys[0].time, 4.0, 1e-6);
    EXPECT_NEAR(keys[1].time, 10.0, 1e-6);
  }
  EXPECT_NEAR(at(textOf(plain), "gradientOffset", 10.0), 4.0, 1e-4);
  EXPECT_NEAR(at(textOf(cone), "gradientOffset", 10.0), 2.25, 1e-4);
  steps.back()->undo();

  // A shape gets one from a shape as well.
  PhLayer *bar = shape(Has::Fill), *other = shape(Has::Fill);
  run(PhGradientMotions::flowing(scene, host.get(), {bar->id()}, true, 0.0,
                                 "Test"));
  const auto back = saved(bar, "Back", {});
  EXPECT_FALSE(PhOwnMotions::takes(back, {plain}));
  put(back, other, 0.0);
  EXPECT_EQ(of(other)->fill(), Shape::Fill::Linear);
  EXPECT_EQ(of(other)->gradientSpread(), Spread::Reflect);
  EXPECT_LE(at(of(other), "gradientOffset", 1e3), -2.0);
}

// What is inside of the letters and the line around them each have their own.
TEST_F(PhOwnLooksTest, ColorsOfOutlinesGoToOtherOutlines) {
  using Text = PhTextLayerComponent;
  using Spread = Shape::Spread;
  constexpr const char *kOffset = "outlineGradientOffset";
  const auto textOf = [](PhLayer *layer) {
    return layer->getComponent<Text>();
  };
  const auto flow = [&](PhLayer *layer) {
    run(PhGradientMotions::flowing(scene, host.get(), {layer->id()}, false, 0.0,
                                   "Test"));
  };
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 0.5f),
      green(0.0f, 1.0f, 0.0f, 1.0f);
  PhLayer *source = textLayer("Source", 100);
  textOf(source)->setOutlineWidth(4.0f);
  textOf(source)->setOutlineFill(Shape::Fill::Linear);
  textOf(source)->setOutlineGradient(PhGradient({{0.0f, red}, {1.0f, green}}));
  textOf(source)->setOutlineGradientEnd({0.25f, 0.75f});
  flow(source);
  const double way = at(textOf(source), kOffset, 1e3);
  ASSERT_GE(way, 2.0);
  const auto motion = saved(source, "Around", {});

  PhLayer *plain = textLayer("Plain", 100), *none = textLayer("None", 100),
          *cone = textLayer("Cone", 100);
  textOf(plain)->setColor(green);
  textOf(plain)->setOutlineWidth(8.0f);
  textOf(plain)->setOutlineColor(blue);
  textOf(cone)->setOutlineWidth(2.0f);
  textOf(cone)->setOutlineFill(Shape::Fill::Angular);
  EXPECT_FALSE(PhOwnMotions::takes(motion, {none})) << "it has no outline";
  put(motion, std::vector{plain, cone}, 0.0);
  EXPECT_EQ(textOf(plain)->fill(), Shape::Fill::Solid);
  EXPECT_EQ(textOf(plain)->color(), green);
  EXPECT_EQ(textOf(plain)->outlineFill(), Shape::Fill::Linear);
  EXPECT_EQ(textOf(plain)->outlineGradientSpread(), Spread::Reflect);
  EXPECT_NEAR(textOf(plain)->outlineGradientEnd().x(), 0.25f, 1e-5);
  EXPECT_NEAR(textOf(plain)->gradientEnd().x(), 1.0f, 1e-5);
  EXPECT_EQ(textOf(plain)->outlineGradient().stops()[0].color,
            PhColor(1.0f, 0.0f, 0.0f, 0.5f));
  EXPECT_NEAR(at(textOf(plain), kOffset, 1e3), way, 1e-4);
  EXPECT_NEAR(at(textOf(cone), kOffset, 1e3), way / 2.0, 1e-4);
  steps.back()->undo();
  EXPECT_EQ(textOf(plain)->outlineFill(), Shape::Fill::Solid);
  EXPECT_EQ(textOf(plain)->outlineColor(), blue);

  // Both at once, which are not mistaken for one another.
  textOf(source)->setFill(Shape::Fill::Angular);
  textOf(source)->setFillGradient(PhGradient({{0.0f, green}, {1.0f, red}}));
  flow(source);
  run(PhGradientMotions::changed(scene, host.get(), {source->id()},
                                 *PhGradientMotions::find("ocean"), 0.0,
                                 "Test"));
  put(saved(source, "Both", {}), std::vector{plain, none}, 0.0);
  EXPECT_EQ(textOf(plain)->fill(), Shape::Fill::Angular);
  EXPECT_EQ(textOf(plain)->outlineFill(), Shape::Fill::Linear);
  EXPECT_EQ(textOf(none)->fill(), Shape::Fill::Angular);
  EXPECT_EQ(textOf(none)->outlineFill(), Shape::Fill::Solid);
  EXPECT_EQ(keysOf(textOf(none), kOffset), nullptr);
  EXPECT_NEAR(at(textOf(plain), "gradientOffset", 1e3),
              at(textOf(source), "gradientOffset", 1e3), 1e-4);
  EXPECT_NEAR(at(textOf(plain), kOffset, 1e3), at(textOf(source), kOffset, 1e3),
              1e-4);
  const auto firstOf = [&](const char *path) {
    return PhGradient::fromPlain(seen(textOf(plain), path, 0.0))
        ->stops()[0]
        .color;
  };
  EXPECT_EQ(firstOf("fillGradient"), green);
  EXPECT_EQ(firstOf("outlineGradient"), PhColor(1.0f, 0.0f, 0.0f, 0.5f));
}

// Each Text Outline has what the one of its number did, or the last there is.
TEST_F(PhOwnLooksTest, TextOutlinesDoWhatOthersDid) {
  using Outline = PhTextOutlineLayerComponent;
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 0.5f);
  const auto lined = [&](const char *name, int count, float width) {
    PhLayer *layer = textLayer(name, 100);
    for (int i = 0; i < count; ++i) {
      auto made = std::make_shared<Outline>();
      made->setLineWidth(width);
      made->setLineColor(blue);
      layer->addComponent(made);
    }
    return std::pair(layer, layer->getComponents<Outline>());
  };
  const auto [source, from] = lined("Source", 2, 8.0f);
  look(from[0], "lineWidth", "float",
       {{0.0, PhVariant(0.0f)}, {1.0, PhVariant(8.0f)}});
  from[1]->setPaint(Shape::Fill::Linear);
  run(PhGradientMotions::flowing(scene, host.get(), {source->id()}, false, 0.0,
                                 "Test"));
  const auto motion = saved(source, "Rims", {});
  EXPECT_FALSE(PhOwnMotions::takes(motion, {textLayer("None", 100)}));
  EXPECT_FALSE(PhOwnMotions::takes(motion, {shape(Has::Both)}));

  const auto [other, to] = lined("Other", 3, 4.0f);
  put(motion, other, 0.0);
  EXPECT_NEAR(at(to[0], "lineWidth", 0.0), 0.0, 1e-5);
  EXPECT_NEAR(at(to[0], "lineWidth", 1.0), 4.0, 1e-5);
  EXPECT_EQ(to[0]->paint(), Shape::Fill::Solid);
  for (const Outline *each : {to[1], to[2]}) {
    EXPECT_EQ(keysOf(each, "lineWidth"), nullptr);
    EXPECT_EQ(each->paint(), Shape::Fill::Linear);
    EXPECT_NEAR(at(each, "gradientOffset", 1e3),
                at(from[1], "gradientOffset", 1e3), 1e-4);
  }
  steps.back()->undo();
  EXPECT_EQ(to[1]->paint(), Shape::Fill::Solid);
  EXPECT_EQ(to[1]->lineColor(), blue);

  // How far one is moved goes with that of the other, whatever its width.
  const auto [cast, shadow] = lined("Cast", 1, 0.0f);
  const auto [longer, its] = lined("Longer", 1, 0.0f);
  for (Outline *each : {shadow[0], its[0]})
    each->setStyle(Outline::Style::Shadow);
  shadow[0]->setOffset({6.0f, -4.0f});
  its[0]->setOffset({12.0f, -8.0f});
  look(shadow[0], "offset", "Vector2f",
       {{0.0, PhVariant(std::make_shared<PhVector2f>(0.0f, 0.0f))},
        {0.5, PhVariant(std::make_shared<PhVector2f>(9.0f, -6.0f))},
        {1.0, PhVariant(std::make_shared<PhVector2f>(6.0f, -4.0f))}});
  put(saved(cast, "Cast", {}), longer, 0.0);
  const PhVariant most = seen(its[0], "offset", 0.5);
  ASSERT_TRUE(most.getAs<PhVector2f>());
  EXPECT_NEAR(most.getAs<PhVector2f>()->x(), 18.0f, 1e-4f);
  EXPECT_NEAR(most.getAs<PhVector2f>()->y(), -12.0f, 1e-4f);
}

// A text that has none of them gets a shadow and an extrusion as they were, of
// the size of its letters, and one that has them keeps its own.
TEST_F(PhOwnLooksTest, ShadowsGoToTextsThatHaveNone) {
  using Outline = PhTextOutlineLayerComponent;
  using Style = Outline::Style;
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 1.0f);
  const auto cast = [&](const char *id, PhLayer *on, double time) {
    run(PhShadowMotions::placed(scene, host.get(), {on->id()},
                                *PhShadowMotions::find(id), time, "Test"));
  };
  const auto outlinesOf = [](PhLayer *layer) {
    return layer->getComponents<Outline>();
  };
  const auto with = [&](PhLayer *layer, Style style, PhVector2f offset) {
    auto made = std::make_shared<Outline>();
    made->setStyle(style);
    made->setLineWidth(style == Style::Line ? 4.0f : 0.0f);
    made->setLineColor(blue);
    made->setOffset(offset);
    layer->addComponent(made);
    return made.get();
  };
  const auto expectAt = [&](const Outline *outline, double time, float x) {
    const auto is = seen(outline, "offset", time).getAs<PhVector2f>();
    ASSERT_TRUE(is) << "at " << time;
    EXPECT_NEAR(is->x(), x, 1e-3f) << "at " << time;
    EXPECT_NEAR(is->y(), -x, 1e-3f) << "at " << time;
  };

  PhLayer *source = textLayer("Source", 100);
  cast("extrudeIn", source, 0.0);
  cast("shadowIn", source, 0.0);
  ASSERT_EQ(outlinesOf(source).size(), 2u);
  outlinesOf(source)[1]->setLineColor(red);
  const auto motion = saved(source, "Thick", {});
  EXPECT_EQ(PhOwnMotions::movedBy(motion),
            (std::vector<std::string>{"Extrusion", "Shadow"}));
  EXPECT_FALSE(PhOwnMotions::takes(motion, {shape(Has::Both)}));

  PhLayer *none = textLayer("None and more of it", 50);
  ASSERT_TRUE(PhOwnMotions::takes(motion, {none}));
  put(motion, none, 1.0);
  ASSERT_EQ(outlinesOf(none).size(), 2u);
  for (size_t i : {0u, 1u}) {
    const Outline *was = outlinesOf(source)[i], *is = outlinesOf(none)[i];
    EXPECT_EQ(is->style(), i == 0 ? Style::Extrusion : Style::Shadow);
    EXPECT_EQ(is->lineColor(), was->lineColor());
    EXPECT_EQ(is->lineWidth(), 0.0f);
    EXPECT_NEAR(is->offset().x(), was->offset().x() / 2.0f, 1e-3f);
    expectAt(is, 1.0, 0.0f);
    expectAt(is, 2.0, i == 0 ? 5.0f : 8.5f);
  }
  steps.back()->undo();
  EXPECT_TRUE(outlinesOf(none).empty());
  EXPECT_EQ(keysOn(none).size(), 0u);

  // It gets what it has not, under a line and over its own shadow.
  PhLayer *some = textLayer("Some", 100);
  const Outline *line = with(some, Style::Line, {0.0f, 0.0f});
  const Outline *own = with(some, Style::Shadow, {4.0f, -4.0f});
  put(motion, some, 0.0);
  const auto all = outlinesOf(some);
  ASSERT_EQ(all.size(), 3u);
  EXPECT_EQ(all[0], line);
  EXPECT_EQ(all[1]->style(), Style::Extrusion);
  EXPECT_EQ(all[2], own);
  EXPECT_EQ(own->lineColor(), blue);
  EXPECT_EQ(keysOf(line, "offset"), nullptr);
  expectAt(all[1], 1.0, 10.0f);
  expectAt(own, 1.0, 4.0f);

  // A shadow is under all there is, and a locked one stays the only one.
  PhLayer *thick = textLayer("Thick", 100);
  with(thick, Style::Extrusion, {10.0f, -10.0f});
  with(thick, Style::Extrusion, {10.0f, -10.0f});
  put(motion, thick, 0.0);
  ASSERT_EQ(outlinesOf(thick).size(), 3u);
  EXPECT_EQ(outlinesOf(thick)[2]->style(), Style::Shadow);
  PhLayer *fixed = textLayer("Fixed", 100);
  Outline *locked = with(fixed, Style::Shadow, {4.0f, -4.0f});
  locked->setLocked(true);
  put(motion, fixed, 0.0);
  EXPECT_EQ(outlinesOf(fixed).size(), 2u);
  EXPECT_EQ(keysOf(locked, "offset"), nullptr);

  // Of two that could have it, it is for the one that has one.
  PhLayer *moved = textLayer("Moved", 100);
  look(moved, "position", "Vector2f",
       {{0.0, PhVariant(std::make_shared<PhVector2f>(0.0f, 0.0f))},
        {1.0, PhVariant(std::make_shared<PhVector2f>(50.0f, 0.0f))}});
  const auto two = saved({source, moved}, "Two");
  ASSERT_EQ(two.layers.size(), 2u);
  PhLayer *first = textLayer("First", 100), *second = textLayer("Second", 100);
  with(second, Style::Extrusion, {2.0f, -2.0f});
  with(second, Style::Shadow, {2.0f, -2.0f});
  EXPECT_EQ(PhOwnMotions::assigned(two, {first, second}),
            (std::vector<PhObject *>{second, first}));
}

// Those that do not move go with what does where that is asked for, and a text
// that has them keeps its own.
TEST_F(PhOwnLooksTest, StillShadowsGoWithWhatMoves) {
  using Outline = PhTextOutlineLayerComponent;
  using Style = Outline::Style;
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 1.0f);
  const auto with = [&](PhLayer *layer, Style style, float x, PhColor color) {
    auto made = std::make_shared<Outline>();
    made->setStyle(style);
    made->setLineWidth(6.0f);
    made->setLineColor(color);
    made->setOffset({x, -x});
    layer->addComponent(made);
    return made.get();
  };
  const auto outlinesOf = [](PhLayer *layer) {
    return layer->getComponents<Outline>();
  };
  const auto at = [](float x) {
    return PhVariant(std::make_shared<PhVector2f>(x, -x));
  };
  PhLayer *source = textLayer("Source", 100);
  Outline *thick = with(source, Style::Extrusion, 10.0f, red);
  with(source, Style::Shadow, 20.0f, blue);
  EXPECT_FALSE(
      PhOwnMotions::hasOutlines(timeline(), keysOn(source), objectOf()))
      << "of nothing that moves";
  letters("riseIn", source, 1.0);
  EXPECT_TRUE(
      PhOwnMotions::hasOutlines(timeline(), keysOn(source), objectOf()));
  EXPECT_FALSE(saved(std::vector{source}, "Without").looks);

  const auto motion = saved(std::vector{source}, "With", {}, true);
  ASSERT_TRUE(motion.looks);
  EXPECT_EQ(motion.looks->modifiers.size(), 2u);
  EXPECT_TRUE(motion.looks->keys.tracks().empty());
  // By way of its letters, and the size of those.
  PhLayer *none = textLayer("None", 50), *bar = shape(Has::Both);
  EXPECT_TRUE(PhOwnMotions::takes(motion, {none}));
  EXPECT_FALSE(PhOwnMotions::takes(motion, {bar}));
  put(motion, none, 2.0);
  auto its = outlinesOf(none);
  ASSERT_EQ(its.size(), 2u);
  EXPECT_EQ(its[0]->style(), Style::Extrusion);
  EXPECT_EQ(its[1]->style(), Style::Shadow);
  EXPECT_EQ(its[0]->lineColor(), red);
  EXPECT_NEAR(its[0]->lineWidth(), 3.0f, 1e-4f);
  EXPECT_NEAR(its[0]->offset().x(), 5.0f, 1e-4f);
  EXPECT_NEAR(its[1]->offset().y(), -10.0f, 1e-4f);
  EXPECT_EQ(trackOf(its[0]), -1);
  EXPECT_EQ(all<Animator>(none).size(), 1u);
  // Again they are there.
  put(motion, none, 6.0);
  EXPECT_EQ(outlinesOf(none).size(), 2u);
  steps.back()->undo();
  steps.pop_back();
  steps.back()->undo();
  EXPECT_TRUE(outlinesOf(none).empty());
  steps.back()->execute();
  EXPECT_EQ(outlinesOf(none).size(), 2u);

  PhLayer *some = textLayer("Some", 100);
  const Outline *own = with(some, Style::Extrusion, 3.0f, blue);
  put(motion, some, 0.0);
  its = outlinesOf(some);
  ASSERT_EQ(its.size(), 2u);
  EXPECT_EQ(its[0], own);
  EXPECT_EQ(own->offset(), PhVector2f(3.0f, -3.0f));
  EXPECT_EQ(own->lineColor(), blue);

  // One that is held by keys is still too, as those have it; one that moves is
  // none, whether its keys are of the motion or not.
  look(thick, "offset", "Vector2f", {{0.0, at(30.0f)}, {1.0, at(30.0f)}});
  const auto held = saved(std::vector{source}, "Held", {}, true);
  PhLayer *other = textLayer("Other", 100);
  put(held, other, 0.0);
  ASSERT_EQ(outlinesOf(other).size(), 2u);
  EXPECT_NEAR(outlinesOf(other)[0]->offset().x(), 30.0f, 1e-4f);
  look(thick, "offset", "Vector2f", {{2.0, at(0.0f)}});
  auto keys = keysOn(source);
  std::erase_if(keys, [&](const PhKeyEdits::Key &key) {
    return key.track == trackOf(thick);
  });
  const auto apart = PhOwnMotions::made(timeline(), keys, {}, objectOf(), true);
  ASSERT_TRUE(apart && apart->looks);
  ASSERT_EQ(apart->looks->modifiers.size(), 1u);
  EXPECT_EQ(apart->looks->modifiers[0].component.value("style", ""), "Shadow");

  // The first extrusion stays, and the second one is what moves: so it is there
  // as well.
  PhLayer *two = textLayer("Two", 100);
  with(two, Style::Extrusion, 5.0f, red);
  look(with(two, Style::Extrusion, 10.0f, blue), "offset", "Vector2f",
       {{0.0, at(0.0f)}, {1.0, at(10.0f)}});
  const auto second = saved(std::vector{two}, "Second", {}, true);
  PhLayer *has = textLayer("Has", 100), *both = textLayer("Both", 100);
  with(has, Style::Extrusion, 2.0f, red);
  put(second, std::vector{has, both}, 0.0);
  for (PhLayer *each : {has, both}) {
    its = outlinesOf(each);
    ASSERT_EQ(its.size(), 2u);
    EXPECT_EQ(keysOf(its[0], "offset"), nullptr);
    EXPECT_NE(keysOf(its[1], "offset"), nullptr);
    EXPECT_EQ(its[1]->lineColor(), blue);
  }

  // Alone they are no motion.
  auto broken = motion;
  broken.parts.clear();
  broken.keys = {};
  std::string error;
  EXPECT_FALSE(PhOwnMotions::read(PhOwnMotions::save(broken, "None", error)));
  EXPECT_FALSE(PhOwnMotions::made(
      timeline(),
      {{trackOf(thick), 0, "offset", 0.0}, {trackOf(thick), 0, "offset", 1.0}},
      {}, objectOf(), true));
}
// So do its lines, the ones that move too, and the outline of its own.
TEST_F(PhOwnLooksTest, OutlinesGoWithWhatMoves) {
  using Outline = PhTextOutlineLayerComponent;
  using Style = Outline::Style;
  using Text = PhTextLayerComponent;
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 1.0f),
      green(0.0f, 1.0f, 0.0f, 1.0f);
  const auto with = [&](PhLayer *layer, Style style, float width,
                        PhColor color) {
    auto made = std::make_shared<Outline>();
    made->setStyle(style);
    made->setLineWidth(width);
    made->setLineColor(color);
    if (style != Style::Line)
      made->setOffset({8.0f, -8.0f});
    layer->addComponent(made);
    return made.get();
  };
  const auto outlinesOf = [](PhLayer *layer) {
    return layer->getComponents<Outline>();
  };
  const auto textOf = [](PhLayer *layer) {
    return layer->getComponent<Text>();
  };
  PhLayer *source = textLayer("Source", 100);
  with(source, Style::Line, 6.0f, red);
  Outline *moved = with(source, Style::Line, 10.0f, blue);
  with(source, Style::Shadow, 0.0f, blue);
  with(source, Style::Line, 0.0f, green); // not to be seen
  letters("riseIn", source, 0.0);
  look(moved, "lineColor", "Color",
       {{0.0, color(0, 1, 0)}, {1.0, color(0, 0, 1)}});
  // As before where that is not asked for.
  const auto without = saved(std::vector{source}, "Without");
  ASSERT_TRUE(without.looks);
  EXPECT_TRUE(without.looks->modifiers.empty());
  EXPECT_FALSE(without.looks->outline.isObject());

  textOf(source)->setOutlineWidth(4.0f);
  textOf(source)->setOutlineColor(green);
  textOf(source)->setOutlineBehind(false);
  const auto motion = saved(std::vector{source}, "With", {}, true);
  ASSERT_TRUE(motion.looks);
  EXPECT_EQ(motion.looks->modifiers.size(), 3u);
  EXPECT_TRUE(motion.looks->outline.isObject());

  PhLayer *none = textLayer("None", 50);
  ASSERT_TRUE(PhOwnMotions::takes(motion, {none}));
  put(motion, none, 2.0);
  auto its = outlinesOf(none);
  ASSERT_EQ(its.size(), 3u);
  EXPECT_EQ(its[0]->style(), Style::Line);
  EXPECT_EQ(its[1]->style(), Style::Line);
  EXPECT_EQ(its[2]->style(), Style::Shadow);
  EXPECT_NEAR(its[0]->lineWidth(), 3.0f, 1e-4f);
  EXPECT_NEAR(its[1]->lineWidth(), 5.0f, 1e-4f);
  EXPECT_EQ(its[0]->lineColor(), red);
  EXPECT_EQ(keysOf(its[0], "lineColor"), nullptr);
  expectColor(its[1], "lineColor", 2.0, green);
  expectColor(its[1], "lineColor", 3.0, blue);
  EXPECT_NEAR(textOf(none)->outlineWidth(), 2.0f, 1e-4f);
  EXPECT_EQ(textOf(none)->outlineColor(), green);
  EXPECT_FALSE(textOf(none)->outlineBehind());
  steps.back()->undo();
  EXPECT_TRUE(outlinesOf(none).empty());
  EXPECT_EQ(textOf(none)->outlineWidth(), 0.0f);
  EXPECT_NE(textOf(none)->outlineColor(), green);
  steps.back()->execute();
  EXPECT_NEAR(textOf(none)->outlineWidth(), 2.0f, 1e-4f);

  // One that has some keeps those, and gets what it has not.
  PhLayer *some = textLayer("Some", 100);
  const Outline *own = with(some, Style::Line, 3.0f, blue);
  textOf(some)->setOutlineWidth(1.0f);
  textOf(some)->setOutlineColor(red);
  put(motion, some, 0.0);
  its = outlinesOf(some);
  ASSERT_EQ(its.size(), 3u);
  EXPECT_EQ(its[0], own);
  EXPECT_EQ(own->lineWidth(), 3.0f);
  EXPECT_EQ(keysOf(own, "lineColor"), nullptr) << "the first one does not move";
  EXPECT_NE(keysOf(its[1], "lineColor"), nullptr);
  EXPECT_EQ(textOf(some)->outlineWidth(), 1.0f);
  EXPECT_EQ(textOf(some)->outlineColor(), red);
  PhLayer *fixed = textLayer("Fixed", 100);
  textOf(fixed)->setLocked(true);
  put(motion, fixed, 0.0);
  EXPECT_TRUE(outlinesOf(fixed).empty());
  EXPECT_EQ(textOf(fixed)->outlineWidth(), 0.0f);
}

// The colour of an outline moves on a text that gets one for it.
TEST_F(PhOwnLooksTest, AnOutlineThatMovesIsGiven) {
  using Text = PhTextLayerComponent;
  PhLayer *source = textLayer("Source", 100), *other = textLayer("Other", 50);
  auto *text = source->getComponent<Text>(), *its = other->getComponent<Text>();
  text->setOutlineWidth(4.0f);
  text->setOutlineColor({0.0f, 0.0f, 1.0f, 1.0f});
  look(text, "outlineColor", "Color",
       {{0.0, color(0, 1, 0)}, {1.0, color(0, 0, 1)}});
  EXPECT_TRUE(
      PhOwnMotions::hasOutlines(timeline(), keysOn(source), objectOf()));
  const auto without = saved(std::vector{source}, "Without", true);
  EXPECT_FALSE(PhOwnMotions::takes(without, {other}));
  const auto motion = saved(std::vector{source}, "With", true, true);
  ASSERT_TRUE(PhOwnMotions::takes(motion, {other}));
  put(motion, other, 1.0);
  EXPECT_NEAR(its->outlineWidth(), 2.0f, 1e-4f);
  expectColor(its, "outlineColor", 1.0, {0.0f, 1.0f, 0.0f, 1.0f});
  expectColor(its, "outlineColor", 2.0, {0.0f, 0.0f, 1.0f, 1.0f});
  steps.back()->undo();
  EXPECT_EQ(its->outlineWidth(), 0.0f);
  EXPECT_EQ(trackOf(its), -1);

  // A line that comes and goes by its width is as wide in between as it was.
  PhLayer *blink = textLayer("Blink", 100), *none = textLayer("None", 200);
  auto line = std::make_shared<PhTextOutlineLayerComponent>();
  line->setLineWidth(0.0f);
  blink->addComponent(line);
  setKeys(line.get(), "lineWidth", {{0.0, 0.0}, {1.0, 6.0}, {2.0, 0.0}});
  put(saved(std::vector{blink}, "Blink", {}, true), none, 0.0);
  const auto made = none->getComponents<PhTextOutlineLayerComponent>();
  ASSERT_EQ(made.size(), 1u);
  EXPECT_NEAR(at(made[0], "lineWidth", 1.0), 12.0, 1e-3);
  EXPECT_NEAR(at(made[0], "lineWidth", 2.0), 0.0, 1e-3);
}

// Of several layers each text has its own, and they go to what has them.
TEST_F(PhOwnLooksTest, StillShadowsAreOfTheirLayer) {
  using Outline = PhTextOutlineLayerComponent;
  const auto shade = [](PhLayer *layer) {
    auto made = std::make_shared<Outline>();
    made->setStyle(Outline::Style::Shadow);
    made->setOffset({5.0f, -5.0f});
    layer->addComponent(made);
  };
  PhLayer *plain = textLayer("Plain", 100), *cast = textLayer("Cast", 100);
  for (PhLayer *each : {plain, cast})
    look(each, "opacity", "float",
         {{0.0, PhVariant(0.0f)}, {1.0, PhVariant(1.0f)}});
  shade(cast);
  const auto motion = saved(std::vector{plain, cast}, "Two", {}, true);
  ASSERT_EQ(motion.layers.size(), 2u);
  EXPECT_FALSE(motion.layers[0].looks);
  ASSERT_TRUE(motion.layers[1].looks);

  PhLayer *bar = shape(Has::Both), *title = textLayer("Title", 100);
  EXPECT_EQ(PhOwnMotions::assigned(motion, {title, bar}),
            (std::vector<PhObject *>{bar, title}));
  put(motion, std::vector{bar, title}, 0.0);
  EXPECT_EQ(title->getComponents<Outline>().size(), 1u);
  EXPECT_TRUE(bar->getComponents<Outline>().empty());
  // What is no text has the rest of it.
  PhLayer *other = shape(Has::Both), *third = shape(Has::Both);
  put(motion, std::vector{other, third}, 0.0);
  EXPECT_NE(keysOf(third, "opacity"), nullptr);
}

// One that comes and goes again is as far aside in between as it was, or as it
// is there.
TEST_F(PhOwnLooksTest, AShadowThatComesAndGoesIsAMotion) {
  using Outline = PhTextOutlineLayerComponent;
  const auto cast = [&](const char *id, PhLayer *on, double time) {
    run(PhShadowMotions::placed(scene, host.get(), {on->id()},
                                *PhShadowMotions::find(id), time, "Test"));
  };
  const auto expectAt = [&](PhLayer *layer, double time, float x) {
    const auto outlines = layer->getComponents<Outline>();
    ASSERT_EQ(outlines.size(), 1u);
    const auto is = seen(outlines[0], "offset", time).getAs<PhVector2f>();
    ASSERT_TRUE(is) << "at " << time;
    EXPECT_NEAR(is->x(), x, 1e-3f) << "at " << time;
  };
  PhLayer *source = textLayer("Source", 100);
  cast("shadowIn", source, 0.0);
  cast("shadowOut", source, 2.0);
  const auto motion = saved(source, "Blink", {});

  PhLayer *none = textLayer("None", 200), *has = textLayer("Has", 100);
  auto shadow = std::make_shared<Outline>();
  shadow->setStyle(Outline::Style::Shadow);
  shadow->setOffset({3.0f, -3.0f});
  has->addComponent(shadow);
  put(motion, std::vector{none, has}, 0.0);
  // And again where it is gone.
  put(motion, std::vector{none, has}, 4.0);
  EXPECT_NEAR(none->getComponents<Outline>()[0]->offset().x(), 14.0f, 1e-3f);
  for (const double from : {0.0, 4.0}) {
    expectAt(none, from, 0.0f);
    expectAt(has, from, 0.0f);
    expectAt(none, from + 1.0, 14.0f);
    expectAt(has, from + 1.0, 3.0f);
    expectAt(none, from + 2.5, 0.0f);
    expectAt(has, from + 2.5, 0.0f);
  }
}

// A shape has what a modifier did there done to it too: by one it has, or by
// one it gets.
TEST_F(PhOwnLooksTest, ATrimLeavesAsMuchOfAnotherShape) {
  using Trim = PhShapeTrimLayerComponent;
  const auto trimmed = [&](float start, float end) {
    PhLayer *layer = shape(Has::Line);
    auto trim = std::make_shared<Trim>();
    trim->setStart(start);
    trim->setEnd(end);
    layer->addComponent(trim);
    return layer;
  };
  PhLayer *source = trimmed(0.0f, 0.5f);
  Trim *own = all<Trim>(source)[0];
  own->setAsOne(true);
  setKeys(own, "end", {{1.0, 0.0}, {2.0, 0.5}}, PhKeyInterp::Linear);
  setKeys(own, "offset", {{1.0, -0.25}, {2.0, 0.0}}, PhKeyInterp::Linear);
  const auto side =
      PhShapeLooks::sideOf(timeline(), keysOn(source), componentOf());
  ASSERT_TRUE(side);
  EXPECT_TRUE(side->isKnown);
  EXPECT_TRUE(side->comes);
  // It is what is seen that says so.
  const auto motion = saved(source, "Mine", false);
  ASSERT_TRUE(motion.looks);
  ASSERT_EQ(motion.looks->modifiers.size(), 1u);

  PhLayer *bare = shape(Has::Line), *has = trimmed(0.2f, 0.6f);
  Trim *its = all<Trim>(has)[0];
  its->setOffset(0.1f);
  ASSERT_TRUE(PhOwnMotions::takes(motion, {bare}));
  put(motion, std::vector{bare, has}, 3.0);
  ASSERT_EQ(all<Trim>(bare).size(), 1u);
  ASSERT_EQ(all<Trim>(has).size(), 1u);
  Trim *given = all<Trim>(bare)[0];
  EXPECT_TRUE(given->asOne());
  EXPECT_FALSE(its->asOne()) << "its own";
  EXPECT_FLOAT_EQ(given->end(), 0.5f) << "it is only shown";
  EXPECT_NEAR(at(given, "end", 3.0), 0.0, 1e-6);
  EXPECT_NEAR(at(given, "end", 3.5), 0.25, 1e-6);
  EXPECT_NEAR(at(given, "end", 4.0), 0.5, 1e-6);
  EXPECT_NEAR(at(its, "end", 3.0), 0.2, 1e-6);
  EXPECT_NEAR(at(its, "end", 4.0), 0.6, 1e-6);
  EXPECT_NEAR(at(its, "offset", 3.0), -0.15, 1e-6);
  EXPECT_NEAR(at(its, "offset", 4.0), 0.1, 1e-6);
  // Again it is the same one.
  put(motion, bare, 3.0);
  EXPECT_EQ(all<Trim>(bare).size(), 1u);
  EXPECT_NEAR(at(given, "end", 4.0), 0.5, 1e-6);
  steps.back()->undo();
  steps[steps.size() - 2]->undo();
  EXPECT_TRUE(all<Trim>(bare).empty());
  EXPECT_FLOAT_EQ(its->end(), 0.6f);
  EXPECT_EQ(keysOf(its, "end"), nullptr);

  // There and gone again, which says nothing of how much there is.
  PhLayer *both = trimmed(0.0f, 1.0f);
  Trim *passes = all<Trim>(both)[0];
  setKeys(passes, "end", {{0.0, 0.0}, {1.0, 1.0}});
  setKeys(passes, "start", {{1.0, 0.0}, {2.0, 1.0}});
  scene.setSceneState(PhScene::SceneState::Running);
  put(saved(both, "Pass"), has, 0.0);
  put(saved(both, "Pass"), bare, 0.0);
  scene.setSceneState(PhScene::SceneState::Stopped);
  EXPECT_FLOAT_EQ(its->end(), 0.2f) << "it begins";
  EXPECT_NEAR(at(its, "end", 1.0), 0.6, 1e-6);
  EXPECT_NEAR(at(its, "start", 2.0), 0.6, 1e-6);
  EXPECT_FLOAT_EQ(all<Trim>(bare)[0]->end(), 0.0f);
  EXPECT_NEAR(at(all<Trim>(bare)[0], "end", 1.0), 1.0, 1e-6);
}

TEST_F(PhOwnLooksTest, ModifiersGoByTheSizeOfTheShape) {
  using Offset = PhShapeOffsetLayerComponent;
  using Repeater = PhShapeRepeaterLayerComponent;
  using Round = PhShapeRoundLayerComponent;
  using Merge = PhShapeMergeLayerComponent;
  PhLayer *source = shape(Has::Fill);
  auto offset = std::make_shared<Offset>();
  offset->setAmount(0.0f);
  auto repeater = std::make_shared<Repeater>();
  repeater->setMove({50.0f, 0.0f});
  repeater->setRotation(10.0f);
  auto round = std::make_shared<Round>();
  source->addComponent(offset);
  source->addComponent(repeater);
  source->addComponent(round);
  setKeys(offset.get(), "amount", {{0.0, 0.0}, {0.5, 20.0}, {1.0, 0.0}});
  look(repeater.get(), "copies", "int",
       {{0.0, PhVariant(1)}, {1.0, PhVariant(3)}});
  look(repeater.get(), "move", "Vector2f",
       {{0.0, PhVariant(std::make_shared<PhVector2f>(0.0f, 0.0f))},
        {1.0, PhVariant(std::make_shared<PhVector2f>(50.0f, 0.0f))}},
       PhKeyInterp::Linear);
  const auto motion = saved(source, "Mine", {});
  ASSERT_TRUE(motion.looks);
  EXPECT_EQ(motion.looks->modifiers.size(), 2u) << "what is keyed";

  // Twice as large and with none of them.
  PhLayer *large = shape(Has::Fill);
  large->setSize({200.0f, 400.0f});
  put(motion, large, 2.0);
  ASSERT_EQ(all<Offset>(large).size(), 1u);
  ASSERT_EQ(all<Repeater>(large).size(), 1u);
  EXPECT_TRUE(all<Round>(large).empty());
  Repeater *given = all<Repeater>(large)[0];
  EXPECT_FLOAT_EQ(given->rotation(), 10.0f);
  EXPECT_EQ(given->move(), PhVector2f(100.0f, 0.0f));
  EXPECT_NEAR(at(all<Offset>(large)[0], "amount", 2.5), 40.0, 1e-4);
  EXPECT_NEAR(at(all<Offset>(large)[0], "amount", 3.0), 0.0, 1e-4);
  EXPECT_NEAR(at(given, "copies", 3.0), 3.0, 1e-6);
  EXPECT_NEAR(at(given, "move", 2.5), 50.0, 1e-4);

  // With its own, that goes another way.
  PhLayer *other = shape(Has::Fill);
  auto its = std::make_shared<Repeater>();
  its->setMove({0.0f, 80.0f});
  its->setCopies(6);
  other->addComponent(its);
  put(motion, other, 0.0);
  EXPECT_EQ(all<Repeater>(other).size(), 1u);
  const auto move = seen(its.get(), "move", 0.5).getAs<PhVector2f>();
  ASSERT_TRUE(move);
  EXPECT_NEAR(move->x(), 0.0f, 1e-4f);
  EXPECT_NEAR(move->y(), 40.0f, 1e-4f);
  EXPECT_NEAR(at(its.get(), "copies", 0.0), 1.0, 1e-6);
  EXPECT_NEAR(at(its.get(), "copies", 1.0), 6.0, 1e-6);
  EXPECT_EQ(its->copies(), 6);

  // One that somebody locked stays as it is.
  its->setLocked(true);
  const auto before = keysOf(its.get(), "copies")->endTime();
  put(motion, other, 5.0);
  EXPECT_EQ(keysOf(its.get(), "copies")->endTime(), before);

  // A file that has something else be one of them.
  auto odd = motion;
  for (auto &modifier : odd.looks->modifiers)
    modifier.component["__type"] = "ScriptLayerComponent";
  EXPECT_FALSE(PhOwnMotions::takes(odd, {shape(Has::Fill)}));

  // What is made of the shapes under a layer is no motion of a shape.
  PhLayer *merged = shape(Has::Fill);
  auto merge = std::make_shared<Merge>();
  merged->addComponent(merge);
  look(merge.get(), "showParts", "bool",
       {{0.0, PhVariant(false)}, {1.0, PhVariant(true)}});
  EXPECT_FALSE(
      PhOwnMotions::made(timeline(), keysOn(merged), true, objectOf()));
}

// With the rest of what a layer does, and with what draws it.
TEST_F(PhOwnLooksTest, TheyAreOneMotionWithAllElse) {
  PhLayer *source = shape(Has::Fill);
  draw("drawOn", source, 1.0);
  of(source)->setLineColor({1.0f, 0.0f, 0.0f, 1.0f});
  look(of(source), "lineColor", "Color",
       {{1.5, color(1, 1, 1)}, {2.0, color(1, 0, 0)}});
  const auto motion = saved(source);
  ASSERT_TRUE(motion.drawing);
  ASSERT_TRUE(motion.looks);
  EXPECT_NEAR(motion.looks->after, 0.5, 1e-6);
  PhLayer *other = shape(Has::Fill);
  put(motion, other, 3.0);
  EXPECT_NEAR(beginOf(of(other), "lineWidth"), 3.0, 1e-6);
  ASSERT_NE(keysOf(of(other), "lineColor"), nullptr) << "it has a line for it";
  expectColor(of(other), "lineColor", 3.5, PhColor(1.0f, 1.0f, 1.0f, 1.0f));

  // Each of several layers has its own.
  PhLayer *dot = shape(Has::Fill), *bar = shape(Has::Fill);
  dot->setName("Dot");
  bar->setName("Bar");
  look(of(dot), "fillColor", "Color",
       {{0.0, color(1, 1, 1)}, {1.0, color(0, 1, 0)}});
  setKeys(of(bar), "cornerRadius", {{0.5, 0.0}, {1.0, 20.0}});
  const auto both = saved(std::vector{dot, bar}, "Both");
  ASSERT_EQ(both.layers.size(), 2u);
  PhLayer *one = shape(Has::Fill), *two = shape(Has::Fill);
  one->setName("Bar");
  two->setName("Dot");
  put(both, std::vector{one, two}, 5.0);
  EXPECT_NE(keysOf(of(two), "fillColor"), nullptr);
  EXPECT_EQ(keysOf(of(one), "fillColor"), nullptr);
  EXPECT_NEAR(endOf(of(one), "cornerRadius"), 6.0, 1e-6);

  // A file that says something else of it.
  auto odd = saved(dot, "Odd", true);
  auto tracks = odd.looks->keys.tracks();
  auto &animation = tracks[0].clips[0].animation;
  auto properties = animation.tracks();
  properties[0].setChannels({properties[0].channels()[0]});
  animation.setTracks(properties);
  odd.looks->keys.setTracks(tracks);
  EXPECT_FALSE(PhOwnMotions::takes(odd, {two}));
  odd.looks->keys = {};
  std::string error;
  EXPECT_FALSE(
      PhOwnMotions::read(PhOwnMotions::save(odd, "Odd", error)).has_value());
}

// A file says nothing that is made as it says: only what these are.
TEST_F(PhOwnPartsTest, AFileOfAnythingElseIsNoMotion) {
  PhLayer *title = textLayer("Title", 100);
  letters("riseIn", title, 0.0);
  auto motion = saved(title);
  PhLayer *other = textLayer("Other", 100);
  auto strange = motion;
  strange.parts[0].component["__type"] = "ScriptLayerComponent";
  EXPECT_FALSE(PhOwnMotions::takes(strange, {other}));
  EXPECT_FALSE(PhOwnMotions::placed(scene, host.get(), {other->id()}, strange,
                                    -1, 0.0, "Test")
                   .step);
  // Set up for nothing one could go by, it is as it is saved.
  auto odd = motion;
  odd.parts[0].of = PhArchive::object(
      {{"fontSize", -1.0}, {"count", "x"}, {"vertical", PhArchive::array()}});
  put(odd, other, 0.0);
  EXPECT_FLOAT_EQ(all<Animator>(other)[0]->position().y(), -60.0f);
  // Keys of a part that is not there.
  odd.parts.clear();
  std::string error;
  EXPECT_FALSE(
      PhOwnMotions::read(PhOwnMotions::save(odd, "Odd", error)).has_value());
}

// By the time of the timeline, wherever its clips begin.
TEST_F(PhOwnDrawingTest, AShapeIsAsItWasWhereItsClipBeginsLater) {
  PhLayer *source = shape(Has::Line);
  of(source)->setLineEnd(0.6f);
  draw("drawOn", source, 1.0);
  draw("drawOff", source, 4.0);
  edit([&](PhTimeline &to) {
    auto tracks = to.tracks();
    tracks[static_cast<size_t>(trackOf(of(source)))].clips[0].start = 4.0;
    to.setTracks(tracks);
  });
  PhKeyEdits::Keys off;
  for (const PhKeyEdits::Key &key : keysOn(source))
    if (key.path == "lineStart" && key.time > 3.5)
      off.push_back(key);
  ASSERT_EQ(off.size(), 2u);
  EXPECT_NEAR(PhKeyEdits::beginOf(timeline(), off), 8.0, 1e-6);
  // As the playhead shows it.
  of(source)->setLineEnd(0.0f);
  const auto motion =
      PhOwnMotions::made(timeline(), off, std::nullopt, objectOf());
  ASSERT_TRUE(motion);
  PhLayer *one = shape(Has::Line), *other = shape(Has::Line);
  draw("drawOff", one, 1.0);
  put(*motion, other, 1.0);
  expectSame(curvesOf(other), curvesOf(one));
}

namespace {

// A title in a bar, with a line of its own to come, and what goes as they do.
class PhOwnLayersTest : public PhOwnDrawingTest {
protected:
  struct Titles {
    PhLayer *group, *bar, *title, *old;
  };
  Titles titles(const char *group, const char *bar, const char *title,
                const char *old, bool barIsLast = false) {
    Titles made{};
    made.group = canvas->createChild(group);
    const auto addBar = [&] {
      made.bar = shape(Has::Fill, made.group);
      made.bar->setName(bar);
    };
    if (!barIsLast)
      addBar();
    made.title = textLayer("Hello", 100);
    made.old = textLayer("Bye", 100);
    if (barIsLast)
      addBar();
    for (PhLayer *each : {made.title, made.old})
      each->moveTo(*made.group);
    made.title->setName(title);
    made.old->setName(old);
    if (barIsLast)
      made.bar->moveTo(*made.group);
    return made;
  }
  void move(PhLayer *layer, const char *preset, double time) {
    edit([&](PhTimeline &to) {
      int track = trackOf(layer);
      if (track < 0)
        track = trackIn(to, *layer);
      PhMotionPresets::put(to, track, time, *PhMotionPresets::find(preset),
                           PhMotionPresets::subjectOf(*layer));
    });
  }
  // The group fades in, its bar is drawn, the title comes in by its letters and
  // the old one goes as somebody has keyed it.
  Titles keyed() {
    const Titles made = titles("Lower Third", "Bar", "Title", "Old");
    move(made.group, "fadeIn", 1.0);
    draw("drawOn", made.bar, 1.4);
    letters("riseIn", made.title, 2.0);
    setKeys(made.old, "opacity", {{1.2, 1.0}, {1.8, 0.0}});
    return made;
  }
  static std::vector<PhLayer *> allOf(const Titles &titles) {
    return {titles.old, titles.title, titles.group, titles.bar};
  }
  void expectAt(const Titles &from, const Titles &on, double by) {
    for (double time = 0.0; time < 5.0; time += 0.05) {
      ASSERT_NEAR(at(on.group, "opacity", by + time),
                  at(from.group, "opacity", 1.0 + time), 1e-5)
          << time;
      ASSERT_NEAR(at(of(on.bar), "lineEnd", by + time),
                  at(of(from.bar), "lineEnd", 1.0 + time), 1e-5)
          << time;
      ASSERT_NEAR(at(all<Animator>(on.title)[0], "progress", by + time),
                  at(all<Animator>(from.title)[0], "progress", 1.0 + time),
                  1e-5)
          << time;
      ASSERT_NEAR(at(on.old, "opacity", by + time),
                  at(from.old, "opacity", 1.0 + time), 1e-5)
          << time;
    }
  }
};

} // namespace

// All of them together, each when it did, on as many others.
TEST_F(PhOwnLayersTest, SeveralLayersAreOneMotion) {
  const Titles from = keyed();
  const auto motion = saved(allOf(from), "Lower Third");
  ASSERT_EQ(motion.layers.size(), 4u);
  EXPECT_TRUE(motion.isRooted);
  EXPECT_TRUE(motion.keys.tracks().empty());
  const std::pair<const char *, double> are[] = {
      {"Lower Third", 0.0}, {"Bar", 0.4}, {"Title", 1.0}, {"Old", 0.2}};
  for (size_t i = 0; i < 4; ++i) {
    EXPECT_EQ(motion.layers[i].name, are[i].first) << "from the top";
    EXPECT_NEAR(motion.layers[i].after, are[i].second, 1e-6);
  }

  // By the group alone, by what is in it, and by their names.
  const Titles group = titles("One", "Two", "Three", "Four");
  put(motion, group.group, 3.0);
  ASSERT_NO_FATAL_FAILURE(expectAt(from, group, 3.0));
  EXPECT_FLOAT_EQ(group.old->opacity(), 1.0f) << "as it is by itself";
  const size_t tracks = timeline().tracks().size();
  steps.back()->undo();
  EXPECT_EQ(timeline().tracks().size(), tracks - 4);
  EXPECT_TRUE(all<Animator>(group.title).empty());

  const Titles mixed = titles("One", "Two", "Three", "Four", true);
  put(motion, allOf(mixed), 0.0);
  ASSERT_NO_FATAL_FAILURE(expectAt(from, mixed, 0.0));
  // The old one is above the title here, and called what the title was.
  const Titles named = titles("Lower Third", "Bar", "Old", "Title");
  put(motion, named.group, 0.0);
  EXPECT_TRUE(all<Animator>(named.title).empty());
  EXPECT_EQ(all<Animator>(named.old).size(), 1u);
  EXPECT_NEAR(at(named.title, "opacity", 5.0), 0.0, 1e-5);
}

// Where only what texts are in moves, they have their outlines with that.
TEST_F(PhOwnLayersTest, TextsOfAGroupThatMovesLookAsTheyDid) {
  using Outline = PhTextOutlineLayerComponent;
  using Text = PhTextLayerComponent;
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 1.0f);
  const auto line = [](PhLayer *layer, PhColor color) {
    auto made = std::make_shared<Outline>();
    made->setLineWidth(6.0f);
    made->setLineColor(color);
    layer->addComponent(made);
  };
  const auto outlinesOf = [](PhLayer *layer) {
    return layer->getComponents<Outline>();
  };
  const Titles from = titles("Lower Third", "Bar", "Title", "Old");
  line(from.title, red);
  from.title->getComponent<Text>()->setOutlineWidth(4.0f);
  from.title->getComponent<Text>()->setOutlineColor(blue);
  EXPECT_FALSE(
      PhOwnMotions::hasOutlines(timeline(), keysOn(from.group), objectOf()))
      << "of nothing that moves";
  move(from.group, "fadeIn", 1.0);
  EXPECT_TRUE(
      PhOwnMotions::hasOutlines(timeline(), keysOn(from.group), objectOf()));
  EXPECT_TRUE(saved(std::vector{from.group}, "Without").texts.empty());

  // One motion, for as many groups as there are.
  const auto motion = saved(std::vector{from.group}, "With", {}, true);
  EXPECT_TRUE(motion.layers.empty());
  ASSERT_EQ(motion.texts.size(), 2u);
  EXPECT_TRUE(motion.texts[0].looks);
  EXPECT_FALSE(motion.texts[1].looks);
  // By their names, or else from the top.
  const Titles named = titles("Named", "Bar", "Old", "Title");
  const Titles other = titles("Other", "Strip", "Name", "Role", true);
  for (PhLayer *each : {named.old, other.title})
    each->getComponent<Text>()->setFontSize(50);
  put(motion, std::vector{named.group, other.group}, 2.0);
  const auto expectIts = [&](PhLayer *layer) {
    const auto its = outlinesOf(layer);
    ASSERT_EQ(its.size(), 1u) << layer->name();
    EXPECT_EQ(its[0]->lineColor(), red);
    EXPECT_NEAR(its[0]->lineWidth(), 3.0f, 1e-4f);
    EXPECT_NEAR(layer->getComponent<Text>()->outlineWidth(), 2.0f, 1e-4f);
    EXPECT_EQ(layer->getComponent<Text>()->outlineColor(), blue);
  };
  expectIts(named.old);
  expectIts(other.title);
  for (PhLayer *each : {named.title, other.old}) {
    EXPECT_TRUE(outlinesOf(each).empty());
    EXPECT_EQ(each->getComponent<Text>()->outlineWidth(), 0.0f);
  }
  for (const Titles &each : {named, other})
    EXPECT_NEAR(beginOf(each.group, "opacity"), 2.0, 1e-6);
  steps.back()->undo();
  EXPECT_TRUE(outlinesOf(other.title).empty());
  EXPECT_EQ(other.title->getComponent<Text>()->outlineWidth(), 0.0f);
  EXPECT_EQ(trackOf(other.group), -1);
  steps.back()->execute();
  expectIts(other.title);

  // A text by itself has the look of one, and what has none the rest of it.
  PhLayer *alone = textLayer("Alone", 50), *bar = shape(Has::Fill);
  put(motion, std::vector{alone, bar}, 0.0);
  expectIts(alone);
  EXPECT_NE(keysOf(bar, "opacity"), nullptr);
  // What a prefab has made is not to be changed here, nor what is locked.
  const Titles made = titles("Made", "Bar", "Title", "Old");
  made.title->setFlag(PhNodeFlag::OfPrefab, true);
  put(motion, made.group, 0.0);
  EXPECT_TRUE(outlinesOf(made.title).empty());
  const Titles locked = titles("Locked", "Bar", "Title", "Old");
  locked.title->setLocked(true);
  put(motion, locked.group, 0.0);
  EXPECT_TRUE(outlinesOf(locked.title).empty());

  // One with a motion of its own has its look with that.
  letters("riseIn", from.title, 1.0);
  line(from.old, blue);
  const auto both =
      saved(std::vector{from.group, from.title}, "Both", {}, true);
  ASSERT_EQ(both.layers.size(), 2u);
  ASSERT_EQ(both.layers[0].texts.size(), 1u);
  EXPECT_EQ(both.layers[0].texts[0].name, "Old");
  EXPECT_TRUE(both.layers[1].looks);
  const Titles last = titles("Last", "Strip", "Name", "Role");
  put(both, last.group, 0.0);
  ASSERT_EQ(outlinesOf(last.title).size(), 1u);
  EXPECT_EQ(outlinesOf(last.title)[0]->lineColor(), red);
  EXPECT_EQ(all<Animator>(last.title).size(), 1u);
  ASSERT_EQ(outlinesOf(last.old).size(), 1u);
  EXPECT_EQ(outlinesOf(last.old)[0]->lineColor(), blue);
  EXPECT_EQ(last.old->getComponent<Text>()->outlineWidth(), 0.0f);

  // Without what moves it is no motion.
  auto broken = motion;
  broken.keys = {};
  std::string error;
  EXPECT_FALSE(PhOwnMotions::read(PhOwnMotions::save(broken, "None", error)));
}

// A set of layers with nothing around them goes on what is in a group, and not
// on that; and there is something for two of them at least.
TEST_F(PhOwnLayersTest, LayersOfNoGroupGoOnWhatIsInOne) {
  const Titles from = keyed();
  const auto motion = saved({from.title, from.bar}, "Two");
  ASSERT_EQ(motion.layers.size(), 2u);
  EXPECT_FALSE(motion.isRooted);
  EXPECT_NEAR(motion.layers[0].after, 0.0, 1e-6);
  EXPECT_NEAR(motion.layers[1].after, 0.6, 1e-6);

  const Titles on = titles("One", "Two", "Three", "Four");
  on.title->setLocked(true);
  const auto are = PhOwnMotions::assigned(motion, {on.group});
  ASSERT_EQ(are.size(), 2u);
  EXPECT_EQ(are[0], on.bar);
  EXPECT_EQ(are[1], on.old) << "the other is locked";
  EXPECT_TRUE(PhOwnMotions::takes(motion, {on.group}));
  EXPECT_TRUE(PhOwnMotions::takes(motion, {on.bar, on.old}));
  EXPECT_FALSE(PhOwnMotions::takes(motion, {on.old}));
  EXPECT_FALSE(PhOwnMotions::takes(motion, {on.bar, nullptr, on.bar}));
  EXPECT_FALSE(PhOwnMotions::takes(motion, {}));
  // Letters are for a text, though a shape above it has an opacity as well.
  const auto both = PhOwnMotions::assigned(
      saved({from.group, from.title}, "Fade and Rise"), {on.bar, on.old});
  EXPECT_EQ(both[0], on.bar);
  EXPECT_EQ(both[1], on.old);
  const auto turned = PhOwnMotions::assigned(
      saved({from.old, from.title}, "Rise and Fade"), {on.old, on.bar});
  EXPECT_EQ(turned[0], on.old) << "the title comes first in its group";
  EXPECT_EQ(turned[1], on.bar);

  // One that has a turn to come waits for it as it begins, and one of a single
  // layer is that.
  PhLayer *first = shape(Has::Fill), *late = shape(Has::Fill);
  edit([&](PhTimeline &to) {
    const int track = trackIn(to, *late);
    auto tracks = to.tracks();
    auto &clip = tracks[static_cast<size_t>(track)].clips.emplace_back();
    clip.start = 9.0;
    clip.animation.track("rotation", "float").channel(0).insertKey({0.5, 3.0});
    to.setTracks(tracks);
  });
  move(from.bar, "popIn", 1.0);
  move(from.title, "fadeIn", 3.0);
  const auto waits = saved({from.bar, from.title}, "Later");
  const auto plain = PhOwnMotions::made(timeline(), keysOn(from.group),
                                        std::nullopt, objectOf());
  ASSERT_TRUE(plain);
  EXPECT_TRUE(plain->layers.empty());
  EXPECT_EQ(plain->keys.tracks().size(), 1u);
  auto two = waits;
  two.layers[1] = *plain;
  two.layers[1].after = 2.0;
  put(two, {first, late}, 5.0);
  const auto &clips =
      timeline().tracks()[static_cast<size_t>(trackOf(late))].clips;
  EXPECT_NEAR(clips[0].start, 5.0, 1e-6);
  EXPECT_NEAR(at(late, "opacity", 0.0), 0.0, 1e-6);
  EXPECT_NEAR(beginOf(late, "opacity"), 2.0, 1e-6);
  EXPECT_NEAR(beginOf(late, "rotation"), 4.5, 1e-6) << "where it was";
}

// Where somebody says so each goes on what that one chose, and one of them on
// nothing.
TEST_F(PhOwnLayersTest, LayersGoWhereTheyAreTold) {
  const Titles from = keyed();
  const auto motion = saved(allOf(from), "Lower Third");
  const Titles on = titles("One", "Two", "Three", "Four");
  on.bar->setLocked(true);
  using Objects = std::vector<PhObject *>;
  EXPECT_EQ(PhOwnMotions::choices(motion.layers[0], {on.old, on.group}),
            (Objects{on.group, on.title, on.old}))
      << "from the top, each once, and none that is locked";
  EXPECT_EQ(PhOwnMotions::choices(motion.layers[2], {on.group}),
            (Objects{on.title, on.old}))
      << "letters";
  EXPECT_EQ(PhOwnMotions::movedBy(motion.layers[0]),
            std::vector<std::string>{"opacity"});
  EXPECT_EQ(PhOwnMotions::movedBy(motion.layers[1]).size(), 3u);
  EXPECT_EQ(PhOwnMotions::movedBy(motion.layers[2]),
            std::vector<std::string>{PhTextMotions::find("riseIn")->name});

  run(PhOwnMotions::placedOn(scene, host.get(),
                             {"", "", on.old->id(), on.title->id()}, motion,
                             2.0, "Test"));
  EXPECT_EQ(trackOf(on.group), -1);
  EXPECT_TRUE(all<Animator>(on.title).empty());
  ASSERT_EQ(all<Animator>(on.old).size(), 1u);
  EXPECT_NEAR(beginOf(all<Animator>(on.old)[0], "progress"), 3.0, 1e-6);
  EXPECT_NEAR(beginOf(on.title, "opacity"), 2.2, 1e-6);
  EXPECT_FALSE(PhOwnMotions::placedOn(scene, host.get(), {"", "", "x", ""},
                                      motion, 0.0, "Test")
                   .step);
}

// Files of several that say something else are none, or of fewer.
TEST_F(PhOwnLayersTest, AFileOfLayersMayBeBroken) {
  const Titles from = keyed();
  auto motion = saved(allOf(from), "Lower Third");
  std::string error;
  motion.layers[0].after = -1.0;
  motion.layers[1].drawing.reset();
  auto read = PhOwnMotions::read(PhOwnMotions::save(motion, "Odd", error));
  ASSERT_TRUE(read) << error;
  ASSERT_EQ(read->layers.size(), 2u);
  EXPECT_FALSE(read->isRooted);
  EXPECT_EQ(read->layers[1].name, "Old");
  // The last one there is goes on any by itself.
  motion.layers[2].after = std::nan("");
  read = PhOwnMotions::read(PhOwnMotions::save(motion, "Odd", error));
  ASSERT_TRUE(read) << error;
  EXPECT_TRUE(read->layers.empty());
  EXPECT_TRUE(PhOwnMotions::takes(*read, {from.old}));
  const fs::path file = top / "user/motions/None.motion";
  std::ofstream(file) << "name = \"x\"\nlayers = 3\n";
  EXPECT_FALSE(PhOwnMotions::read(PhFilePath::toUtf8(file)));
  EXPECT_FALSE(
      PhOwnMotions::placed(scene, host.get(), {}, motion, -1, 0.0, "Test")
          .step);
}
