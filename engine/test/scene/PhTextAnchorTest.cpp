#include "scene/composite/PhTextAnchor.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimeline.hpp"
#include "command/PhCommand.hpp"
#include "command/PhCommandFollower.hpp"
#include "command/PhCommandServer.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "resource/font/PhFileFontResource.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "scene/composite/components/PhTimelineLayerComponent.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include <gtest/gtest.h>

// A text that is edited begins where it did.
namespace {

std::shared_ptr<PhFileFontResource>
fontOf(std::initializer_list<const char *> candidates) {
  for (const char *candidate : candidates)
    if (std::filesystem::exists(candidate)) {
      auto font = std::make_shared<PhFileFontResource>();
      font->setSourcePath(candidate);
      return font;
    }
  return nullptr;
}

void expectNear(const PhVector2f &a, const PhVector2f &b, float eps = 2e-2f) {
  EXPECT_NEAR(a.x(), b.x(), eps);
  EXPECT_NEAR(a.y(), b.y(), eps);
}

class PhTextAnchorTest : public ::testing::Test {
protected:
  void SetUp() override {
    font = fontOf({"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                   "/usr/share/fonts/TTF/DejaVuSans.ttf",
                   "/System/Library/Fonts/Supplemental/Arial.ttf",
                   "C:/Windows/Fonts/arial.ttf"});
    other = fontOf({"/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
                    "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
                    "/System/Library/Fonts/Supplemental/Courier New.ttf",
                    "C:/Windows/Fonts/cour.ttf"});
    if (!font || !other)
      GTEST_SKIP() << "no fonts on this computer";
    auto &engine = PhEngine::instance();
    if (!engine.findSubsystem<PhCommandServer>())
      engine.registerSubsystem(std::make_unique<PhCommandServer>());
    commands = engine.findSubsystem<PhCommandServer>();
    commands->clear();
    layer = scene.rootLayer()->createChild("Title");
    layer->setPosition({30.0f, -20.0f});
    layer->setRotation(25.0f);
    layer->setScale({1.5f, 0.75f});
    text = std::make_shared<PhTextLayerComponent>();
    layer->addComponent(text);
    text->setFont(PhRef<PhFontResource>(font));
    text->setFontSize(100);
    text->setText("Title");
  }
  void TearDown() override {
    if (!commands)
      return;
    commands->setFollower(nullptr);
    commands->clear();
  }

  void edit(const char *property, PhVariant value) {
    PhPropertyEditSession session;
    session.apply(commands, text.get(), property, std::move(value));
  }
  // Of the layer, 0 to 1 across it, in the world.
  PhVector2f inWorld(float x, float y) const {
    const PhMatrix4f m = layer->renderMatrix();
    return {m(0, 0) * x + m(0, 1) * y + m(0, 3),
            m(1, 0) * x + m(1, 1) * y + m(1, 3)};
  }
  PhVector2f beginning() const {
    const PhVector2f at = text->beginning();
    return inWorld(at.x() / layer->size().x(), at.y() / layer->size().y());
  }
  void expectLeftAlone(const char *property, PhVariant value) {
    const PhVector2f position = layer->position(), pivot = layer->pivot();
    const PhVector2f size = layer->size();
    edit(property, std::move(value));
    EXPECT_NE(layer->size(), size);
    EXPECT_EQ(layer->position(), position);
    EXPECT_EQ(layer->pivot(), pivot);
    commands->undo();
    EXPECT_FALSE(commands->canUndo());
  }
  void key(const PhObject &object, const char *property, const char *type) {
    auto timeline = std::make_shared<PhTimelineLayerComponent>();
    scene.rootLayer()->createChild("Timeline")->addComponent(timeline);
    PhTimeline keyed;
    auto &track = keyed.addTrack(PhTimelineTrackKind::Animation);
    track.target = object.id();
    track.clips.emplace_back().animation.track(property, type);
    timeline->player().setTimeline(keyed);
  }

  std::shared_ptr<PhFileFontResource> font, other;
  PhCommandServer *commands = nullptr;
  PhSceneComposite scene;
  PhLayer *layer = nullptr;
  std::shared_ptr<PhTextLayerComponent> text;
};

} // namespace

TEST_F(PhTextAnchorTest, TheSideItIsAlignedToStays) {
  for (const auto &[align, side] : {std::pair(PhTextAlign::Left, 0.0f),
                                    std::pair(PhTextAlign::Center, 0.5f),
                                    std::pair(PhTextAlign::Right, 1.0f)}) {
    text->setText("Title");
    text->setAlign(align);
    commands->clear();
    const PhVector2f position = layer->position(), was = inWorld(side, 0.5f);
    const float width = layer->size().x();
    edit("text", PhVariant("A title that is longer"));
    EXPECT_GT(layer->size().x(), width * 2.0f);
    expectNear(inWorld(side, 0.5f), was);
    expectNear(layer->pivot(), {0.5f, 0.5f}, 0.0f);

    commands->undo();
    EXPECT_FALSE(commands->canUndo()) << "all of it is one step";
    EXPECT_EQ(text->text(), "Title");
    EXPECT_EQ(layer->position(), position);
    commands->redo();
    expectNear(inWorld(side, 0.5f), was);
    commands->undo();
  }
}

TEST_F(PhTextAnchorTest, WhateverMakesItLargerLeavesTheFirstLine) {
  text->setText("Two lines\nof a title");
  commands->clear();
  const PhVector2f position = layer->position();
  for (const auto &[property, value] : {
           std::pair("text", PhVariant("Now\nthere are\nthree of them")),
           std::pair("fontSize", PhVariant(37)),
           std::pair("font", PhVariant(std::shared_ptr<PhFontResource>(other))),
           std::pair("letterSpacing", PhVariant(0.4f)),
           std::pair("lineSpacing", PhVariant(1.7f)),
           std::pair("wrapLength", PhVariant(180.0f)),
       }) {
    SCOPED_TRACE(property);
    const PhVector2f was = beginning(), size = layer->size();
    edit(property, value);
    EXPECT_NE(layer->size(), size);
    expectNear(beginning(), was);
  }
  while (commands->canUndo())
    commands->undo();
  EXPECT_EQ(layer->position(), position);
}

TEST_F(PhTextAnchorTest, LinesThatGoDownBeginAtTheTopRight) {
  text->setVertical(true);
  commands->clear();
  const PhVector2f was = beginning(), corner = inWorld(1.0f, 1.0f);
  edit("text", PhVariant("Longer\nand two"));
  expectNear(beginning(), was);
  expectNear(inWorld(1.0f, 1.0f), corner);
}

// Turned round, it begins elsewhere in any case.
TEST_F(PhTextAnchorTest, AnotherSideOrDirectionDoesNotMoveIt) {
  text->setWrapLength(900.0f);
  commands->clear();
  const PhVector2f position = layer->position();
  edit("align", PhVariant(static_cast<int>(PhTextAlign::Right)));
  EXPECT_EQ(text->align(), PhTextAlign::Right);
  edit("vertical", PhVariant(true));
  EXPECT_EQ(layer->position(), position);
}

TEST_F(PhTextAnchorTest, AGestureIsOneStepFromWhereItBegan) {
  const PhVector2f position = layer->position(), was = beginning();
  PhPropertyEditSession session;
  session.begin();
  for (const int size : {101, 140, 90, 33, 180}) {
    session.apply(commands, text.get(), "fontSize", PhVariant(size));
    expectNear(beginning(), was);
  }
  session.end(commands);
  expectNear(beginning(), was);
  commands->undo();
  EXPECT_FALSE(commands->canUndo());
  EXPECT_EQ(layer->position(), position);
  EXPECT_EQ(text->fontSize(), 100);

  // Back at where it was there is nothing to undo.
  commands->clear();
  session.begin();
  for (const int size : {130, 100})
    session.apply(commands, text.get(), "fontSize", PhVariant(size));
  session.end(commands);
  EXPECT_FALSE(commands->canUndo());
  EXPECT_EQ(layer->position(), position);
}

TEST_F(PhTextAnchorTest, WhatIsNoStepLeavesTheLayer) {
  const PhVector2f position = layer->position();
  PhPropertyEditSession session;
  session.apply(nullptr, text.get(), "text", PhVariant("As it plays"));
  EXPECT_EQ(text->text(), "As it plays");
  EXPECT_EQ(layer->position(), position);

  session.leaveLayers();
  session.apply(commands, text.get(), "text", PhVariant("As in a snapshot"));
  EXPECT_EQ(layer->position(), position);
}

// ── Where the place is no single one ─────────────────────────────────────────

TEST_F(PhTextAnchorTest, OneThatIsMovedByKeysHasItsPivotElsewhere) {
  key(*layer, "position", "Vector2f");
  const PhVector2f position = layer->position(), was = beginning();
  for (const char *words : {"A title that is longer", "Short", "Title"}) {
    edit("text", PhVariant(words));
    expectNear(beginning(), was);
    EXPECT_EQ(layer->position(), position);
  }
  expectNear(layer->pivot(), {0.5f, 0.5f}, 1e-4f);
  while (commands->canUndo())
    commands->undo();
  EXPECT_EQ(layer->pivot(), PhVector2f(0.5f, 0.5f));
}

TEST_F(PhTextAnchorTest, OneThatIsScaledByKeysKeepsItsPivotInTheMiddle) {
  key(*layer, "scale", "Vector2f");
  const PhVector2f was = beginning();
  edit("text", PhVariant("A title that is longer"));
  expectNear(beginning(), was);
  EXPECT_EQ(layer->pivot(), PhVector2f(0.5f, 0.5f));
}

TEST_F(PhTextAnchorTest, WhatIsUnderItStays) {
  PhLayer *child = layer->createChild("Child");
  child->setPosition({10.0f, 20.0f});
  const PhVector2f there = child->worldBounds().center(), was = beginning();
  edit("text", PhVariant("A title that is longer"));
  expectNear(beginning(), was);
  expectNear(child->worldBounds().center(), there);
}

TEST_F(PhTextAnchorTest, APivotThatWasPutOnItsSideStaysThere) {
  layer->setPivot({0.0f, 0.5f});
  const PhVector2f position = layer->position(), was = beginning();
  edit("text", PhVariant("A title that is longer"));
  expectNear(beginning(), was);
  EXPECT_EQ(layer->position(), position);
  expectNear(layer->pivot(), {0.0f, 0.5f}, 1e-5f);
}

// ── Where it stays as it is ──────────────────────────────────────────────────

TEST_F(PhTextAnchorTest, ALockedLayerStays) {
  layer->setTransformLocked(true);
  expectLeftAlone("text", PhVariant("A title that is longer"));
}

TEST_F(PhTextAnchorTest, WhatIsAnimatedLeavesTheLayer) {
  key(*text, "fontSize", "int");
  expectLeftAlone("fontSize", PhVariant(150));
}

TEST_F(PhTextAnchorTest, AnExpressionOfTheSizeLeavesTheLayer) {
  PhObjectExpressions::set(*text, "fontSize", "100");
  expectLeftAlone("fontSize", PhVariant(150));
}

TEST_F(PhTextAnchorTest, AnEditThatIsKeyedLeavesTheLayer) {
  struct Keys : PhCommandFollower {
    bool follows(PhObject &, std::string_view property) override {
      return property == "position";
    }
    std::unique_ptr<PhCommand> after(const PhCommand &) override {
      return nullptr;
    }
  };
  commands->setFollower(std::make_shared<Keys>());
  expectLeftAlone("text", PhVariant("A title that is longer"));
}
