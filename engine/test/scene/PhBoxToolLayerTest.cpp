#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/PhTextWriting.hpp"
#include "scene/composite/components/PhBoxToolLayerComponent.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"

#include <memory>
#include <string>

#include <gtest/gtest.h>

// Shapes and texts dragged out by the mouse as a person does, on a canvas in
// the middle of the view, a unit of the scene to a pixel.
namespace {

using Kind = PhShapeLayerComponent::Kind;
using Makes = PhBoxToolLayerComponent::Makes;

void expectNear(const PhVector2f &a, const PhVector2f &b, float eps = 1e-2f) {
  EXPECT_NEAR(a.x(), b.x(), eps);
  EXPECT_NEAR(a.y(), b.y(), eps);
}

class PhBoxToolLayerTest : public ::testing::Test {
protected:
  void SetUp() override {
    auto &engine = PhEngine::instance();
    if (!engine.findSubsystem<PhCommandServer>())
      engine.registerSubsystem(std::make_unique<PhCommandServer>());
    commands = engine.findSubsystem<PhCommandServer>();
    commands->clear();
    scene.setViewportSize(1000, 1000);
    scene.setViewZoom(1.0f);
    scene.setViewOffset(0.0f, 0.0f);
    scene.setSnapEnabled(false);
    canvas = scene.rootLayer()->createChild("Canvas");
    canvas->setSize({800.0f, 600.0f});
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
    tool = std::make_shared<PhBoxToolLayerComponent>();
    scene.rootLayer()->addComponent(tool);
    scene.addPriorityEventHandler(tool.get());
  }
  void TearDown() override {
    scene.removePriorityEventHandler(tool.get());
    commands->clear();
  }

  // All places are the world's.
  bool button(PhMouseButtonEvent::Action action, const PhVector2f &world,
              uint32_t modifiers = 0) {
    const PhVector2f at = scene.worldToViewport(world);
    return scene.dispatchEvent(
        PhMouseButtonEvent{.button = PhMouseButtonEvent::Button::Left,
                           .action = action,
                           .x = at.x(),
                           .y = at.y(),
                           .modifiers = modifiers});
  }
  void press(const PhVector2f &world) {
    EXPECT_TRUE(button(PhMouseButtonEvent::Action::Press, world));
  }
  void move(const PhVector2f &world, uint32_t modifiers = 0) {
    const PhVector2f at = scene.worldToViewport(world);
    scene.dispatchEvent(PhMouseMoveEvent{.x = at.x(),
                                         .y = at.y(),
                                         .dx = 0.0f,
                                         .dy = 0.0f,
                                         .modifiers = modifiers});
  }
  PhBoxToolLayerComponent::Drawn
  drag(const PhVector2f &from, const PhVector2f &to, uint32_t modifiers = 0) {
    press(from);
    move(to, modifiers);
    EXPECT_TRUE(tool->isDragging());
    EXPECT_TRUE(button(PhMouseButtonEvent::Action::Release, to, modifiers));
    EXPECT_FALSE(tool->isDragging());
    return tool->takeDrawn();
  }
  PhBoxToolLayerComponent::Drawn click(const PhVector2f &at) {
    press(at);
    EXPECT_TRUE(button(PhMouseButtonEvent::Action::Release, at));
    return tool->takeDrawn();
  }
  PhLayer *layerOf(const PhBoxToolLayerComponent::Drawn &drawn) {
    return drawn.layerId.empty()
               ? nullptr
               : dynamic_cast<PhLayer *>(scene.findObjectById(drawn.layerId));
  }
  static PhTextLayerComponent *textOf(PhLayer *layer) {
    return layer ? layer->getComponent<PhTextLayerComponent>() : nullptr;
  }
  static PhVector2f upperLeft(const PhLayer *layer) {
    const PhRectf bounds = layer->worldBounds();
    return {bounds.min().x(), bounds.max().y()};
  }

  PhCommandServer *commands = nullptr;
  PhSceneComposite scene;
  PhLayer *canvas = nullptr;
  std::shared_ptr<PhBoxToolLayerComponent> tool;
};

} // namespace

TEST_F(PhBoxToolLayerTest, ABoxBecomesAShapeAsLargeAsIt) {
  tool->setMakes(Makes::Ellipse);
  // From any of its corners.
  PhLayer *layer = layerOf(drag({100.0f, 80.0f}, {-100.0f, -20.0f}));
  ASSERT_NE(layer, nullptr);
  EXPECT_EQ(layer->parent(), canvas);
  EXPECT_EQ(layer->name(), "Ellipse");
  EXPECT_NE(layer->getComponent<PhRendererLayerComponent>(), nullptr);
  EXPECT_EQ(layer->getComponent<PhShapeLayerComponent>()->kind(),
            Kind::Ellipse);
  expectNear(layer->size(), {200.0f, 100.0f});
  expectNear(layer->position(), {0.0f, 30.0f});
  EXPECT_TRUE(tool->takeDrawn().layerId.empty()) << "told once";

  commands->undo();
  EXPECT_EQ(canvas->childCount(), 0u);
  EXPECT_FALSE(commands->canUndo());
  commands->redo();
  EXPECT_EQ(canvas->childCount(), 1u);

  const std::pair<Makes, Kind> others[] = {{Makes::Rectangle, Kind::Rectangle},
                                           {Makes::Polygon, Kind::Polygon},
                                           {Makes::Star, Kind::Star}};
  for (const auto &[makes, kind] : others) {
    tool->setMakes(makes);
    layer = layerOf(drag({0.0f, 0.0f}, {50.0f, 40.0f}));
    ASSERT_NE(layer, nullptr);
    EXPECT_EQ(layer->getComponent<PhShapeLayerComponent>()->kind(), kind);
  }
}

TEST_F(PhBoxToolLayerTest, ShiftIsAsWideAsHighAndAltAroundThePress) {
  PhLayer *square = layerOf(drag({0.0f, 0.0f}, {-100.0f, 30.0f}, PhModShift));
  ASSERT_NE(square, nullptr);
  expectNear(square->size(), {100.0f, 100.0f});
  expectNear(square->position(), {-50.0f, 50.0f});

  PhLayer *around = layerOf(drag({10.0f, 20.0f}, {60.0f, 50.0f}, PhModAlt));
  ASSERT_NE(around, nullptr);
  expectNear(around->size(), {100.0f, 60.0f});
  expectNear(around->position(), {10.0f, 20.0f});

  PhLayer *both =
      layerOf(drag({10.0f, 20.0f}, {60.0f, 30.0f}, PhModAlt | PhModShift));
  ASSERT_NE(both, nullptr);
  expectNear(both->size(), {100.0f, 100.0f});
  expectNear(both->position(), {10.0f, 20.0f});
}

TEST_F(PhBoxToolLayerTest, AClickIsAShapeOfItsUsualSizeAround) {
  PhLayer *layer = layerOf(click({40.0f, -30.0f}));
  ASSERT_NE(layer, nullptr);
  expectNear(layer->position(), {40.0f, -30.0f});
  expectNear(layer->size(), {240.0f, 240.0f}); // of a canvas 600 high
}

TEST_F(PhBoxToolLayerTest, ItGoesToWhatIsNearAndElseToWholePixels) {
  scene.setViewZoom(0.5f);
  PhLayer *rounded = layerOf(drag({0.3f, 0.2f}, {101.4f, 51.3f}));
  ASSERT_NE(rounded, nullptr);
  expectNear(rounded->size(), {101.0f, 51.0f}, 0.0f);
  PhLayer *free = layerOf(drag({0.25f, 0.0f}, {101.5f, 51.5f}, PhModCtrl));
  ASSERT_NE(free, nullptr);
  EXPECT_NEAR(free->size().x(), 101.5f, 1e-2f);

  scene.setSnapEnabled(true);
  PhLayer *snapped = layerOf(drag({-392.0f, 295.0f}, {-6.0f, 100.0f}));
  ASSERT_NE(snapped, nullptr);
  expectNear(upperLeft(snapped), {-400.0f, 300.0f}); // the canvas' corner
  EXPECT_NEAR(snapped->worldBounds().max().x(), 0.0f, 1e-2f) << "its middle";
}

TEST_F(PhBoxToolLayerTest, OneThatIsLetGoOfMakesNothing) {
  press({0.0f, 0.0f});
  move({100.0f, 100.0f});
  tool->cancel();
  EXPECT_FALSE(tool->isDragging());
  button(PhMouseButtonEvent::Action::Release, {100.0f, 100.0f});
  EXPECT_TRUE(tool->takeDrawn().layerId.empty());
  EXPECT_EQ(canvas->childCount(), 0u);
  EXPECT_FALSE(commands->canUndo());
}

TEST_F(PhBoxToolLayerTest, ATextBeginsWhereTheClickIs) {
  tool->setMakes(Makes::Text);
  const auto drawn = click({-200.0f, 100.0f});
  EXPECT_TRUE(drawn.isNew);
  PhLayer *layer = layerOf(drawn);
  ASSERT_NE(textOf(layer), nullptr);
  EXPECT_EQ(layer->parent(), canvas);
  EXPECT_EQ(textOf(layer)->text(), "Text");
  EXPECT_EQ(textOf(layer)->wrapLength(), 0.0f);
  EXPECT_NEAR(layer->worldBounds().min().x(), -200.0f, 1e-2f);
  EXPECT_NEAR(layer->position().y(), 100.0f, 1e-2f);

  // There again, it is that text and no other.
  const auto again = click({layer->position().x(), 100.0f});
  EXPECT_FALSE(again.isNew);
  EXPECT_EQ(again.layerId, drawn.layerId);
  EXPECT_EQ(canvas->childCount(), 1u);
}

TEST_F(PhBoxToolLayerTest, ATextIsAsWideAsItsBox) {
  tool->setMakes(Makes::Text);
  PhLayer *layer = layerOf(drag({250.0f, -50.0f}, {-150.0f, 50.0f}));
  ASSERT_NE(textOf(layer), nullptr);
  EXPECT_NEAR(textOf(layer)->wrapLength(), 400.0f, 1e-2f);
  expectNear(upperLeft(layer), {-150.0f, 50.0f});
}

TEST_F(PhBoxToolLayerTest, WhatIsWrittenIntoANewTextIsAPartOfMakingIt) {
  tool->setMakes(Makes::Text);
  const auto drawn = click({-200.0f, 100.0f});
  PhLayer *layer = layerOf(drawn);
  ASSERT_NE(textOf(layer), nullptr);
  const PhVector2f corner = upperLeft(layer);

  PhTextWriting writing;
  ASSERT_TRUE(writing.begin(scene, drawn.layerId, true));
  EXPECT_EQ(writing.before(), "Text");
  for (const char *text : {"", "L", "Lower", "Lower Third\nof two lines"}) {
    ASSERT_TRUE(writing.write(scene, text));
    EXPECT_EQ(textOf(layer)->text(), text);
    expectNear(upperLeft(layer), corner, 0.05f);
  }
  ASSERT_TRUE(writing.bounds(scene).has_value());
  EXPECT_NEAR(writing.bounds(scene)->width(), layer->size().x(), 1e-2f);
  writing.finish(scene);
  EXPECT_FALSE(writing.isWriting());

  commands->undo();
  EXPECT_EQ(canvas->childCount(), 0u);
  EXPECT_FALSE(commands->canUndo());
  commands->redo();
  ASSERT_EQ(canvas->childCount(), 1u);
  EXPECT_EQ(textOf(canvas->getChild(0))->text(), "Lower Third\nof two lines");
}

TEST_F(PhBoxToolLayerTest, ANewTextThatIsLeftEmptyGoesAgain) {
  tool->setMakes(Makes::Text);
  PhTextWriting writing;
  ASSERT_TRUE(writing.begin(scene, click({0.0f, 0.0f}).layerId, true));
  writing.write(scene, "");
  writing.finish(scene);
  EXPECT_EQ(canvas->childCount(), 0u);
  EXPECT_FALSE(commands->canUndo());

  // Also where something else was done meanwhile, which stays.
  ASSERT_TRUE(writing.begin(scene, click({0.0f, 0.0f}).layerId, true));
  tool->setMakes(Makes::Rectangle);
  drag({100.0f, 100.0f}, {200.0f, 200.0f});
  writing.write(scene, "");
  writing.finish(scene);
  ASSERT_EQ(canvas->childCount(), 1u);
  EXPECT_EQ(canvas->getChild(0)->name(), "Rectangle");
}

TEST_F(PhBoxToolLayerTest, WritingATextThatWasThereIsOneStep) {
  tool->setMakes(Makes::Text);
  const auto drawn = click({0.0f, 0.0f});
  PhLayer *layer = layerOf(drawn);
  ASSERT_NE(textOf(layer), nullptr);
  commands->clear();
  const PhVector2f place = layer->position();
  const PhVector2f corner = upperLeft(layer);

  PhTextWriting writing;
  ASSERT_TRUE(writing.begin(scene, drawn.layerId, false));
  writing.finish(scene);
  EXPECT_FALSE(commands->canUndo()) << "nothing was written";

  ASSERT_TRUE(writing.begin(scene, drawn.layerId, false));
  writing.write(scene, "A");
  expectNear(upperLeft(layer), corner);
  writing.write(scene, "Another");
  expectNear(upperLeft(layer), corner);
  writing.finish(scene);
  EXPECT_EQ(textOf(layer)->text(), "Another");
  expectNear(upperLeft(layer), corner);
  commands->undo();
  EXPECT_EQ(textOf(layer)->text(), "Text");
  EXPECT_EQ(layer->position(), place);
  EXPECT_FALSE(commands->canUndo());
  commands->redo();
  EXPECT_EQ(textOf(layer)->text(), "Another");

  layer->setLocked(true);
  EXPECT_FALSE(writing.begin(scene, drawn.layerId, false));
  layer->setLocked(false);
  EXPECT_FALSE(writing.begin(scene, canvas->id(), false)) << "no text";

  // Its layer goes while it is written.
  ASSERT_TRUE(writing.begin(scene, drawn.layerId, false));
  canvas->takeChild(layer);
  EXPECT_FALSE(writing.write(scene, "Gone"));
  writing.finish(scene);
}
