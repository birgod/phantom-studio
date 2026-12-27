#include "timeline/PhOwnMotions.hpp"

#include "timeline/PhMotionPresets.hpp"
#include "timeline/PhShineMotions.hpp"
#include "timeline/PhTextMotions.hpp"
#include "timeline/PhTimelineEdits.hpp"
#include "timeline/PhWipeMotions.hpp"
#include <animation/PhTimeline.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <os/PhFilePath.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <numbers>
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
  EXPECT_FALSE(
      PhOwnMotions::comesTo(timeline, keys, layerAt(-100.0, 300.0, 0.0, 2.0)));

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
  // All that is keyed of a layer and what is on it, by way of its file.
  PhOwnMotions::Motion saved(PhLayer *of, const char *name = "Mine") {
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
    const auto motion = PhOwnMotions::made(
        timeline(), keys, true, [&](const std::string &target) {
          return dynamic_cast<PhComponent *>(scene.findObjectById(target));
        });
    EXPECT_TRUE(motion);
    std::string error;
    const std::string id = PhOwnMotions::save(*motion, name, error);
    const auto read = PhOwnMotions::read(id);
    EXPECT_TRUE(read) << error;
    return read.value_or(PhOwnMotions::Motion{});
  }
  void put(const PhOwnMotions::Motion &motion, PhLayer *on, double time) {
    run(PhOwnMotions::placed(scene, host.get(), {on->id()}, motion, -1, time,
                             "Test"));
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

  PhSceneComposite scene;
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
  EXPECT_FALSE(PhOwnMotions::takes(motion, *plain));
  EXPECT_TRUE(PhOwnMotions::takes(motion, *longer));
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

// A file says nothing that is made as it says: only what these are.
TEST_F(PhOwnPartsTest, AFileOfAnythingElseIsNoMotion) {
  PhLayer *title = textLayer("Title", 100);
  letters("riseIn", title, 0.0);
  auto motion = saved(title);
  PhLayer *other = textLayer("Other", 100);
  auto strange = motion;
  strange.parts[0].component["__type"] = "ScriptLayerComponent";
  EXPECT_FALSE(PhOwnMotions::takes(strange, *other));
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