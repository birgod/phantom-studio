#include "timeline/PhGradientMotions.hpp"

#include "timeline/PhMorphMotions.hpp"
#include "timeline/PhShapeMotions.hpp"
#include <animation/PhAnimationTrack.hpp>
#include <animation/PhTimeline.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <core/PhColor.hpp>
#include <core/PhGradient.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShapePartLayerComponents.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTextOutlineLayerComponent.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>
#include <scene/prefab/PhPrefabUse.hpp>

#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Shape = PhShapeLayerComponent;
using Fill = Shape::Fill;
using Spread = Shape::Spread;
using Text = PhTextLayerComponent;

const PhColor kRed(1.0f, 0.0f, 0.0f, 1.0f), kBlue(0.0f, 0.0f, 1.0f, 1.0f);

class PhGradientMotionsTest : public ::testing::Test {
protected:
  void SetUp() override {
    canvas = scene.createLayer("Canvas");
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
    host = std::make_shared<PhTimelineLayerComponent>();
    host->setAutoPlay(false);
    canvas->addComponent(host);
  }
  template <typename T> T *on(PhLayer *layer) {
    auto made = std::make_shared<T>();
    T *raw = made.get();
    layer->addComponent(std::move(made));
    return raw;
  }
  template <typename T> T *layerWith(PhLayer *under = nullptr) {
    PhLayer *layer = (under ? under : canvas)->createChild("Layer");
    on<PhRendererLayerComponent>(layer);
    return on<T>(layer);
  }
  const PhTimeline &timeline() { return host->player().activeTimeline(); }
  void lasts(double seconds) {
    auto edited = std::make_shared<PhTimeline>(timeline());
    edited->setDuration(seconds);
    ASSERT_TRUE(host->setProperty("timeline", PhVariant(edited)));
  }
  bool run(PhMotionSteps::Placed placed) {
    if (!placed.step)
      return false;
    EXPECT_FALSE(placed.keys.empty());
    placed.step->execute();
    steps.push_back(std::move(placed.step));
    return true;
  }
  bool flow(const PhObject *of, double time, bool back = false) {
    return run(PhGradientMotions::flowing(scene, host.get(), {of->id()}, back,
                                          time, "Test"));
  }
  bool change(const PhObject *of, const char *scheme, double time) {
    return run(PhGradientMotions::changed(scene, host.get(), {of->id()},
                                          *PhGradientMotions::find(scheme),
                                          time, "Test"));
  }
  std::vector<double> timesOf(const PhObject *of, const char *path) {
    std::vector<double> times;
    for (const PhTimelineTrack &track : timeline().tracks())
      if (track.target == of->id())
        for (const PhTimelineClip &clip : track.clips)
          if (const auto *keys = clip.animation.findTrack(path))
            for (const PhKeyframe &key : keys->channels()[0].keys())
              times.push_back(clip.start + key.time);
    return times;
  }
  PhVariant at(const PhObject *of, const char *path, double time) {
    for (const PhTimelineTrack &track : timeline().tracks())
      if (track.target == of->id())
        for (const PhTimelineClip &clip : track.clips)
          if (const auto *keys = clip.animation.findTrack(path))
            return keys->sample(time - clip.start);
    return {};
  }
  double offsetAt(const PhObject *of, double time) {
    return at(of, "gradientOffset", time).toDouble();
  }
  PhGradient colorsAt(const PhObject *of, double time,
                      const char *path = "fillGradient") {
    const auto gradient = PhGradient::fromPlain(at(of, path, time));
    EXPECT_TRUE(gradient) << path << " at " << time;
    return gradient.value_or(PhGradient());
  }
  static void expectSame(const PhGradient &is, const PhGradient &as) {
    for (float place = 0.0f; place <= 1.0f; place += 0.05f) {
      const PhColor a = is.color(place), b = as.color(place);
      EXPECT_NEAR(a.r, b.r, 1e-3f) << place;
      EXPECT_NEAR(a.g, b.g, 1e-3f) << place;
      EXPECT_NEAR(a.b, b.b, 1e-3f) << place;
      EXPECT_NEAR(a.a, b.a, 1e-3f) << place;
    }
  }

  PhSceneComposite scene;
  PhLayer *canvas = nullptr;
  std::shared_ptr<PhTimelineLayerComponent> host;
  std::vector<std::unique_ptr<PhCommand>> steps;
};

} // namespace

// To the end of the timeline, and there as it was at its beginning.
TEST_F(PhGradientMotionsTest, ColorsFlowOnWhenItPlaysAgain) {
  lasts(10.0);
  auto *shape = layerWith<Shape>();
  shape->setFill(Fill::Linear);
  shape->setFillGradient(PhGradient({{0.0f, kRed}, {1.0f, kBlue}}));
  ASSERT_TRUE(flow(shape, 1.0));
  EXPECT_EQ(shape->gradientSpread(), Spread::Reflect)
      << "which leaves no edge between two colours";
  EXPECT_EQ(timesOf(shape, "gradientOffset"), (std::vector{1.0, 10.0}));
  EXPECT_NEAR(offsetAt(shape, 0.0), 0.0, 1e-6);
  EXPECT_NEAR(offsetAt(shape, 10.0), 4.0, 1e-6) << "twice to and fro";
  EXPECT_NEAR(offsetAt(shape, 5.5), 2.0, 1e-6) << "as fast all the way";

  // It turns where it is, and comes to the same again.
  const double turn = offsetAt(shape, 4.0);
  ASSERT_TRUE(flow(shape, 4.0, true));
  EXPECT_NEAR(offsetAt(shape, 2.5), 2.0 / 3.0, 1e-3) << "as it was until then";
  EXPECT_NEAR(offsetAt(shape, 4.0), turn, 1e-6);
  EXPECT_LT(offsetAt(shape, 5.0), turn - 0.2);
  EXPECT_NEAR(std::remainder(offsetAt(shape, 10.0), 2.0), 0.0, 1e-5);

  // One step each, with what is set besides.
  steps.back()->undo();
  EXPECT_NEAR(offsetAt(shape, 10.0), 4.0, 1e-6);
  steps.front()->undo();
  EXPECT_TRUE(timesOf(shape, "gradientOffset").empty());
  EXPECT_EQ(shape->gradientSpread(), Spread::Pad);
}

TEST_F(PhGradientMotionsTest, AFlowGoesRoundAsTheGradientDoes) {
  lasts(6.0);
  auto *closed = layerWith<Shape>();
  closed->setFill(Fill::Radial);
  closed->setFillGradient(
      PhGradient({{0.0f, kRed}, {0.5f, kBlue}, {1.0f, kRed}}));
  ASSERT_TRUE(flow(closed, 0.0));
  EXPECT_EQ(closed->gradientSpread(), Spread::Repeat);
  EXPECT_NEAR(offsetAt(closed, 6.0), 2.0, 1e-6);

  auto *stripes = layerWith<Shape>();
  stripes->setFill(Fill::Linear);
  stripes->setGradientSpread(Spread::Repeat);
  ASSERT_TRUE(flow(stripes, 0.0, true));
  EXPECT_EQ(stripes->gradientSpread(), Spread::Repeat) << "as somebody set it";
  EXPECT_NEAR(offsetAt(stripes, 6.0), -2.0, 1e-6);

  auto *around = layerWith<Text>();
  around->setFill(Fill::Angular);
  ASSERT_TRUE(flow(around, 0.0));
  EXPECT_EQ(around->gradientSpread(), Spread::Pad);
  EXPECT_NEAR(offsetAt(around, 6.0), 2.0, 1e-6);

  // At the end of the timeline there is one round of it, past that.
  auto *late = layerWith<Text>();
  late->setFill(Fill::Angular);
  ASSERT_TRUE(flow(late, 5.5));
  EXPECT_EQ(timesOf(late, "gradientOffset"), (std::vector{5.5, 8.5}));
  EXPECT_NEAR(offsetAt(late, 8.5), 1.0, 1e-6);
}

// One colour cannot be seen to flow.
TEST_F(PhGradientMotionsTest, OneColorGetsAnotherBesideIt) {
  auto *text = layerWith<Text>();
  text->setColor(PhColor(1.0f, 0.0f, 0.0f, 0.5f));
  ASSERT_TRUE(flow(text, 0.0));
  EXPECT_EQ(text->fill(), Fill::Linear);
  EXPECT_EQ(text->gradientSpread(), Spread::Reflect);
  expectSame(text->fillGradient(),
             PhGradient({{0.0f, PhColor(1.0f, 0.0f, 0.0f, 0.5f)},
                         {1.0f, PhColor(1.0f, 1.0f, 0.0f, 0.5f)}}));
  EXPECT_TRUE(timesOf(text, "fillGradient").empty());
  EXPECT_NEAR(offsetAt(text, 4.0), 2.0, 1e-6);
  steps.back()->undo();
  EXPECT_EQ(text->fill(), Fill::Solid);

  // White has none beside it.
  auto *white = layerWith<Text>();
  white->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  ASSERT_TRUE(flow(white, 0.0));
  EXPECT_EQ(white->fillGradient(),
            PhGradientMotions::schemes().front().gradient);

  // Keys of the colour would be gone.
  auto *keyed = layerWith<Text>();
  auto edited = std::make_shared<PhTimeline>(timeline());
  PhTimelineTrack &track =
      edited->addTrack(PhTimelineTrackKind::Animation, "Color");
  track.target = keyed->id();
  track.clips.emplace_back();
  auto &property = track.clips[0].animation.track("color", "Color");
  property.ensureChannels(4);
  for (size_t c = 0; c < 4; ++c)
    property.channel(c).insertKey({0.0, 1.0});
  ASSERT_TRUE(host->setProperty("timeline", PhVariant(edited)));
  EXPECT_FALSE(flow(keyed, 0.0));
  EXPECT_EQ(keyed->fill(), Fill::Solid);
  ASSERT_TRUE(change(keyed, "ocean", 1.0));
  EXPECT_EQ(keyed->fill(), Fill::Solid);
  const auto color = at(keyed, "color", 5.0).getAs<PhColor>();
  ASSERT_TRUE(color);
  EXPECT_NEAR(color->g,
              PhGradientMotions::find("ocean")->gradient.color(0.5f).g, 1e-3f);
}

TEST_F(PhGradientMotionsTest, ColorsTurnIntoAScheme) {
  std::set<std::string> ids;
  for (const auto &scheme : PhGradientMotions::schemes()) {
    EXPECT_TRUE(ids.insert(scheme.id).second) << "twice";
    EXPECT_GT(scheme.gradient.stops().size(), 1u) << scheme.id;
  }
  EXPECT_EQ(PhGradientMotions::find("none"), nullptr);
  const PhGradient ocean = PhGradientMotions::find("ocean")->gradient;
  const PhGradient fire = PhGradientMotions::find("fire")->gradient;

  auto *text = layerWith<Text>();
  text->setColor(kRed);
  ASSERT_TRUE(change(text, "ocean", 1.0));
  EXPECT_EQ(text->fill(), Fill::Linear);
  expectSame(colorsAt(text, 0.0), PhGradient({{0.0f, kRed}, {1.0f, kRed}}));
  expectSame(colorsAt(text, 1.0), PhGradient({{0.0f, kRed}, {1.0f, kRed}}));
  expectSame(colorsAt(text, 9.0), ocean);
  const PhColor middle = colorsAt(text, 1.6).color(0.0f);
  EXPECT_NEAR(middle.b, 0.5f, 0.01f) << "half way there";

  // Another one from there on, and while they flow.
  ASSERT_TRUE(change(text, "fire", 3.0));
  expectSame(colorsAt(text, 3.0), ocean);
  expectSame(colorsAt(text, 9.0), fire);
  ASSERT_TRUE(flow(text, 0.0));
  EXPECT_EQ(text->gradientSpread(), Spread::Reflect)
      << "though it is of one colour there";
  expectSame(colorsAt(text, 9.0), fire);
  for (auto step = steps.rbegin(); step != steps.rend(); ++step)
    (*step)->undo();
  EXPECT_EQ(text->fill(), Fill::Solid);
  EXPECT_TRUE(timeline().tracks().empty());

  // One that goes round without an edge does so in its new colours, and what
  // is seen through stays so.
  const PhColor faint(1.0f, 0.0f, 0.0f, 0.25f);
  auto *around = layerWith<Shape>();
  around->setFill(Fill::Angular);
  around->setFillGradient(
      PhGradient({{0.0f, faint}, {0.5f, kBlue}, {1.0f, faint}}));
  ASSERT_TRUE(change(around, "ocean", 0.0));
  EXPECT_EQ(colorsAt(around, 9.0).color(0.0f),
            colorsAt(around, 9.0).color(1.0f));
  around->setFillGradient(PhGradient({{0.0f, faint}, {1.0f, faint}}));
  steps.back()->undo();
  ASSERT_TRUE(change(around, "ocean", 0.0));
  EXPECT_NEAR(colorsAt(around, 9.0).color(0.3f).a, 0.25f, 1e-4f);
}

// The line around the letters flows by itself, or beside what is inside.
TEST_F(PhGradientMotionsTest, TheOutlineOfATextHasItsOwn) {
  lasts(10.0);
  constexpr const char *kOffset = "outlineGradientOffset";
  auto *text = layerWith<Text>();
  text->setOutlineWidth(4.0f);
  ASSERT_TRUE(flow(text, 0.0));
  EXPECT_EQ(text->fill(), Fill::Linear) << "most of it is inside";
  EXPECT_EQ(text->outlineFill(), Fill::Solid);
  EXPECT_TRUE(timesOf(text, kOffset).empty());
  steps.back()->undo();

  text->setOutlineFill(Fill::Linear);
  text->setOutlineGradient(PhGradient({{0.0f, kRed}, {1.0f, kBlue}}));
  ASSERT_TRUE(flow(text, 0.0));
  EXPECT_EQ(text->fill(), Fill::Solid);
  EXPECT_EQ(text->outlineGradientSpread(), Spread::Reflect);
  EXPECT_EQ(text->gradientSpread(), Spread::Pad);
  EXPECT_EQ(timesOf(text, kOffset), (std::vector{0.0, 10.0}));
  EXPECT_NEAR(at(text, kOffset, 10.0).toDouble(), 6.0, 1e-6);
  EXPECT_TRUE(timesOf(text, "gradientOffset").empty());
  steps.back()->undo();
  EXPECT_EQ(text->outlineGradientSpread(), Spread::Pad);

  text->setFill(Fill::Angular);
  ASSERT_TRUE(flow(text, 0.0, true));
  EXPECT_LT(at(text, kOffset, 10.0).toDouble(), -1.0);
  EXPECT_LT(offsetAt(text, 10.0), -1.0);
  ASSERT_TRUE(change(text, "ocean", 0.0));
  for (const char *path : {"fillGradient", "outlineGradient"})
    EXPECT_GT(colorsAt(text, 9.0, path).stops().size(), 2u) << path;

  // Each line around that has them as well.
  auto *around = on<PhTextOutlineLayerComponent>(text->layer());
  ASSERT_TRUE(flow(text, 0.0));
  EXPECT_EQ(around->paint(), Fill::Solid);
  steps.back()->undo();
  around->setPaint(Fill::Linear);
  ASSERT_TRUE(flow(text, 0.0));
  EXPECT_EQ(timesOf(around, "gradientOffset"), (std::vector{0.0, 10.0}));
  around->setLineWidth(0.0f);
  steps.back()->undo();
  ASSERT_TRUE(flow(text, 0.0));
  EXPECT_TRUE(timesOf(around, "gradientOffset").empty());

  // Letters that are nothing but a line get one for it.
  auto *hollow = layerWith<Text>();
  hollow->setFill(Fill::None);
  hollow->setOutlineWidth(4.0f);
  hollow->setOutlineColor(kRed);
  ASSERT_TRUE(change(hollow, "fire", 0.0));
  EXPECT_EQ(hollow->fill(), Fill::None);
  EXPECT_EQ(hollow->outlineFill(), Fill::Linear);
  expectSame(colorsAt(hollow, 0.0, "outlineGradient"),
             PhGradient({{0.0f, kRed}, {1.0f, kRed}}));
}

// Whatever of a layer has a gradient, or else what most of it is filled with.
TEST_F(PhGradientMotionsTest, EachHasItWhereItsColorsAre) {
  PhLayer *group = canvas->createChild("Group");
  EXPECT_FALSE(PhGradientMotions::takes(*group));
  auto *shape = layerWith<Shape>(group);
  auto *line = on<PhShapeLineLayerComponent>(shape->layer());
  line->setLineWidth(3.0f);
  auto *text = layerWith<Text>(group);
  auto *hidden = layerWith<Text>(group);
  hidden->layer()->setActive(false);
  auto *outlined = layerWith<Text>(group);
  outlined->setFill(Fill::None);
  EXPECT_FALSE(PhGradientMotions::takes(*outlined));
  EXPECT_FALSE(flow(outlined, 0.0));
  EXPECT_TRUE(PhGradientMotions::takes(*group));

  ASSERT_TRUE(flow(group, 0.0));
  for (const PhObject *each :
       {static_cast<PhObject *>(shape), static_cast<PhObject *>(text)})
    EXPECT_EQ(timesOf(each, "gradientOffset").size(), 2u);
  // None goes on for longer because another is there.
  EXPECT_EQ(timesOf(shape, "gradientOffset"), timesOf(text, "gradientOffset"));
  EXPECT_TRUE(timesOf(line, "gradientOffset").empty());
  EXPECT_TRUE(timesOf(hidden, "gradientOffset").empty());
  steps.back()->undo();

  line->setPaint(Fill::Linear);
  ASSERT_TRUE(flow(shape, 0.0));
  EXPECT_EQ(shape->fill(), Fill::Solid);
  EXPECT_EQ(timesOf(line, "gradientOffset").size(), 2u);
  ASSERT_TRUE(change(shape, "neon", 0.0));
  expectSame(colorsAt(line, 9.0, "lineGradient"),
             PhGradientMotions::find("neon")->gradient);

  shape->layer()->setLocked(true);
  EXPECT_FALSE(flow(shape, 0.0));
}

// What a prefab shows is made anew from its file, and whatever was done to it
// is gone then.
TEST_F(PhGradientMotionsTest, WhatAPrefabShowsIsLeftAlone) {
  PhLayer *use = canvas->createChild("Use");
  auto *shape = layerWith<Shape>(use);
  auto *text = layerWith<Text>(use);
  const auto takesAny = [&] {
    return PhGradientMotions::takes(*use) ||
           !PhShapeMotions::shapesOf(*use).empty() ||
           !PhMorphMotions::othersFor(scene, {use->id()}).empty();
  };
  layerWith<Shape>();
  EXPECT_TRUE(takesAny());
  for (PhLayer *each : {shape->layer(), text->layer()})
    PhPrefabUse::mark(*each, true);
  EXPECT_FALSE(takesAny());
  EXPECT_FALSE(flow(use, 0.0));
  EXPECT_FALSE(change(use, PhGradientMotions::schemes()[0].id, 0.0));
}
