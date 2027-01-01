#include "timeline/PhShadowMotions.hpp"

#include <animation/PhAnimationTrack.hpp>
#include <animation/PhTimeline.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTextOutlineLayerComponent.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Outline = PhShadowMotions::Outline;
using Style = Outline::Style;
using Text = PhTextLayerComponent;

const PhColor kWhite(1.0f, 1.0f, 1.0f, 1.0f), kBlack(0.0f, 0.0f, 0.0f, 1.0f);

class PhShadowMotionsTest : public ::testing::Test {
protected:
  void SetUp() override {
    canvas = scene.createLayer("Canvas");
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
    host = std::make_shared<PhTimelineLayerComponent>();
    host->setAutoPlay(false);
    canvas->addComponent(host);
    text = textIn("Title");
    layer = text->layer();
  }
  Text *textIn(const char *name) {
    auto made = std::make_shared<Text>();
    made->setText("Title");
    made->setFontSize(100);
    Text *raw = made.get();
    canvas->createChild(name)->addComponent(std::move(made));
    return raw;
  }
  Outline *add(Style style, const PhVector2f &offset) {
    auto made = std::make_shared<Outline>();
    made->setStyle(style);
    made->setOffset(offset);
    Outline *raw = made.get();
    layer->addComponent(std::move(made));
    return raw;
  }
  std::vector<Outline *> outlines() const {
    return layer->getComponents<Outline>();
  }
  bool put(const char *motion, double time) {
    const auto *found = PhShadowMotions::find(motion);
    EXPECT_TRUE(found) << motion;
    auto placed = PhShadowMotions::placed(scene, host.get(), {layer->id()},
                                          *found, time, "Test");
    if (!placed.step)
      return false;
    EXPECT_FALSE(placed.keys.empty());
    placed.step->execute();
    steps.push_back(std::move(placed.step));
    return true;
  }
  const std::vector<PhTimelineTrack> &tracks() {
    return host->player().activeTimeline().tracks();
  }
  PhVector2f at(const Outline *of, double time) {
    for (const PhTimelineTrack &track : tracks())
      if (track.target == of->id())
        for (const PhTimelineClip &clip : track.clips)
          if (const auto *keys = clip.animation.findTrack("offset"))
            return *keys->sample(time - clip.start).getAs<PhVector2f>();
    ADD_FAILURE() << "no keys";
    return {0.0f, 0.0f};
  }
  void expectAt(const Outline *of, double time, const PhVector2f &offset,
                float off = 1e-3f) {
    const PhVector2f is = at(of, time);
    EXPECT_NEAR(is.x(), offset.x(), off) << "at " << time;
    EXPECT_NEAR(is.y(), offset.y(), off) << "at " << time;
  }

  PhSceneComposite scene;
  PhLayer *canvas = nullptr;
  PhLayer *layer = nullptr;
  Text *text = nullptr;
  std::shared_ptr<PhTimelineLayerComponent> host;
  std::vector<std::unique_ptr<PhCommand>> steps;
};

} // namespace

TEST_F(PhShadowMotionsTest, ATextWithNoShadowGetsOne) {
  ASSERT_TRUE(put("shadowIn", 1.0));
  ASSERT_EQ(outlines().size(), 1u);
  Outline *shadow = outlines()[0];
  EXPECT_EQ(shadow->style(), Style::Shadow);
  EXPECT_EQ(shadow->lineWidth(), 0.0f);
  ASSERT_EQ(tracks().size(), 1u);
  EXPECT_EQ(tracks()[0].name, "Title › Shadow In");
  expectAt(shadow, 0.0, {0.0f, 0.0f});
  expectAt(shadow, 1.0, {0.0f, 0.0f});
  expectAt(shadow, 1.6, {7.0f, -7.0f});
  expectAt(shadow, 9.0, {7.0f, -7.0f});

  // It goes the same way back, and comes as far again.
  ASSERT_TRUE(put("shadowOut", 3.0));
  EXPECT_EQ(outlines().size(), 1u);
  EXPECT_EQ(tracks().size(), 1u);
  expectAt(shadow, 2.0, {7.0f, -7.0f});
  expectAt(shadow, 3.0, {7.0f, -7.0f});
  expectAt(shadow, 3.5, {0.0f, 0.0f});
  ASSERT_TRUE(put("shadowIn", 5.0));
  expectAt(shadow, 5.0, {0.0f, 0.0f});
  expectAt(shadow, 5.6, {7.0f, -7.0f});

  for (size_t i = steps.size(); i-- > 0;)
    steps[i]->undo();
  EXPECT_TRUE(outlines().empty());
  EXPECT_TRUE(tracks().empty());
  steps[0]->execute();
  EXPECT_EQ(outlines().size(), 1u);
}

// As far as somebody has set them, all at once, and no others.
TEST_F(PhShadowMotionsTest, AllOfASortGoTogether) {
  Outline *line = add(Style::Line, {0.0f, 0.0f});
  Outline *body = add(Style::Extrusion, {12.0f, -8.0f});
  Outline *rim = add(Style::Extrusion, {12.0f, -8.0f});
  Outline *shadow = add(Style::Shadow, {-20.0f, -20.0f});
  ASSERT_TRUE(put("extrudeIn", 0.0));
  EXPECT_EQ(outlines().size(), 4u);
  EXPECT_EQ(tracks().size(), 2u);
  for (const Outline *each : {body, rim}) {
    expectAt(each, 0.0, {0.0f, 0.0f});
    expectAt(each, 0.7, {12.0f, -8.0f});
    EXPECT_GT(at(each, 0.5).x(), 12.0f) << "past it and back";
  }
  EXPECT_EQ(shadow->offset(), PhVector2f(-20.0f, -20.0f));
  EXPECT_EQ(line->offset(), PhVector2f(0.0f, 0.0f));

  // Somebody has set it anew meanwhile.
  body->setOffset({5.0f, -3.0f});
  ASSERT_TRUE(put("extrudeIn", 0.3));
  expectAt(body, 1.0, {5.0f, -3.0f});

  // Around goes whatever is moved aside.
  ASSERT_TRUE(put("shadowAround", 2.0));
  EXPECT_EQ(outlines().size(), 4u);
  EXPECT_EQ(tracks().size(), 3u);

  shadow->setLocked(true);
  ASSERT_FALSE(put("shadowOut", 6.0));
  EXPECT_EQ(outlines().size(), 4u) << "and no other instead";
}

// Where the keys move the thing itself it is not taken for how far that goes
// while it is on its way.
TEST_F(PhShadowMotionsTest, GoesAsFarWhileTheScenePlays) {
  Outline *shadow = add(Style::Shadow, {12.0f, -8.0f});
  scene.start();
  ASSERT_TRUE(put("shadowIn", 0.0));
  EXPECT_EQ(shadow->offset(), PhVector2f(0.0f, 0.0f)) << "as it begins";
  shadow->setOffset({5.0f, -3.0f});
  ASSERT_TRUE(put("shadowIn", 0.3));
  expectAt(shadow, 0.9, {12.0f, -8.0f});
  ASSERT_TRUE(put("shadowOut", 2.0));
  shadow->setOffset({0.0f, 0.0f});
  ASSERT_TRUE(put("shadowIn", 4.0));
  expectAt(shadow, 4.6, {12.0f, -8.0f});
  scene.stop();
}

TEST_F(PhShadowMotionsTest, AShadowTurnsOnceAround) {
  Outline *shadow = add(Style::Shadow, {10.0f, 0.0f});
  ASSERT_TRUE(put("shadowAround", 1.0));
  expectAt(shadow, 1.0, {10.0f, 0.0f});
  expectAt(shadow, 2.25, {-10.0f, 0.0f});
  expectAt(shadow, 3.5, {10.0f, 0.0f});
  EXPECT_LT(at(shadow, 1.9).y(), -5.0f) << "down first, as a clock goes";
  // As far away all the time, and with no jolt at either end.
  for (double time = 1.0; time <= 3.5; time += 0.05)
    EXPECT_NEAR(at(shadow, time).norm(), 10.0f, 0.15f) << time;
  EXPECT_NEAR(at(shadow, 1.02).y(), 0.0f, 0.1f);

  ASSERT_TRUE(put("shadowAround", 3.5));
  expectAt(shadow, 2.25, {-10.0f, 0.0f});
  expectAt(shadow, 4.75, {-10.0f, 0.0f});
  ASSERT_TRUE(put("shadowOut", 6.5));
  expectAt(shadow, 7.0, {0.0f, 0.0f});
}

TEST_F(PhShadowMotionsTest, AShadowIsUnderAnExtrusion) {
  ASSERT_TRUE(put("shadowIn", 0.0));
  ASSERT_TRUE(put("extrudeIn", 0.0));
  auto all = outlines();
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0]->style(), Style::Extrusion);
  EXPECT_EQ(all[1]->style(), Style::Shadow);
  steps.back()->undo();
  steps.front()->undo();
  ASSERT_TRUE(outlines().empty());
  ASSERT_TRUE(put("extrudeIn", 0.0));
  // Past how far that will be, and not how it is now.
  ASSERT_TRUE(put("shadowIn", 0.0));
  expectAt(outlines()[0], 1.0, {10.0f, -10.0f});
  expectAt(outlines()[1], 1.0, {17.0f, -17.0f});
}

TEST_F(PhShadowMotionsTest, ItsColourCanBeToldFromWhatIsThere) {
  const auto light = [&](Style style) {
    const PhColor color =
        PhShadowMotions::outlineFor(*text, style)->lineColor();
    EXPECT_EQ(color.a, 1.0f);
    return color.g;
  };
  text->setColor(kWhite);
  EXPECT_NEAR(light(Style::Shadow), 0.4f, 1e-3f);
  text->setOutlineWidth(4.0f);
  text->setOutlineColor(PhColor(0.4f, 0.4f, 0.4f, 1.0f));
  EXPECT_LT(light(Style::Extrusion), 0.25f);
  text->setOutlineWidth(0.0f);
  text->setColor(kBlack);
  EXPECT_NEAR(light(Style::Extrusion), 0.5f, 1e-3f);
}

TEST_F(PhShadowMotionsTest, OnlyATextTakesThem) {
  const auto *motion = PhShadowMotions::find("shadowIn");
  ASSERT_TRUE(motion);
  const PhLayer *none = canvas->createChild("None");
  EXPECT_FALSE(PhShadowMotions::placed(scene, host.get(), {none->id()}, *motion,
                                       0.0, "Test")
                   .step);
  EXPECT_EQ(none->componentCount(), 0u);
  layer->setLocked(true);
  EXPECT_FALSE(put("shadowIn", 0.0));
  EXPECT_TRUE(outlines().empty());
}
