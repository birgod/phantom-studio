#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhPenLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"

#include <memory>
#include <vector>

#include <gtest/gtest.h>

// Paths drawn by the mouse as a person does, on a canvas in the middle of the
// view, a unit of the scene to a pixel.
namespace {

using Interpolation = PhSplineInterpolation;
using Kind = PhShapeLayerComponent::Kind;

void expectNear(const PhVector2f &a, const PhVector2f &b, float eps = 1e-2f) {
  EXPECT_NEAR(a.x(), b.x(), eps);
  EXPECT_NEAR(a.y(), b.y(), eps);
}

class PhPenLayerTest : public ::testing::Test {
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
    pen = std::make_shared<PhPenLayerComponent>();
    scene.rootLayer()->addComponent(pen);
    scene.addPriorityEventHandler(pen.get());
  }
  void TearDown() override {
    scene.removePriorityEventHandler(pen.get());
    commands->clear();
  }

  // All places are the world's.
  bool button(PhMouseButtonEvent::Action action, const PhVector2f &world,
              uint32_t modifiers) {
    const PhVector2f at = scene.worldToViewport(world);
    return scene.dispatchEvent(
        PhMouseButtonEvent{.button = PhMouseButtonEvent::Button::Left,
                           .action = action,
                           .x = at.x(),
                           .y = at.y(),
                           .modifiers = modifiers});
  }
  void press(const PhVector2f &world, uint32_t modifiers = 0) {
    EXPECT_TRUE(button(PhMouseButtonEvent::Action::Press, world, modifiers));
  }
  void release(const PhVector2f &world, uint32_t modifiers = 0) {
    EXPECT_TRUE(button(PhMouseButtonEvent::Action::Release, world, modifiers));
  }
  void move(const PhVector2f &world, uint32_t modifiers = 0) {
    const PhVector2f at = scene.worldToViewport(world);
    scene.dispatchEvent(PhMouseMoveEvent{.x = at.x(),
                                         .y = at.y(),
                                         .dx = 0.0f,
                                         .dy = 0.0f,
                                         .modifiers = modifiers});
  }
  void click(const PhVector2f &world, uint32_t modifiers = 0) {
    press(world, modifiers);
    release(world, modifiers);
  }
  void pull(const PhVector2f &from, const PhVector2f &to,
            uint32_t modifiers = 0) {
    press(from);
    move(to, modifiers);
    release(to, modifiers);
  }

  // What the pen is done with, or null.
  PhLayer *drawn() {
    return dynamic_cast<PhLayer *>(scene.findObjectById(pen->takeDrawn()));
  }
  static PhShapeLayerComponent *shapeOf(PhLayer *layer) {
    return layer ? layer->getComponent<PhShapeLayerComponent>() : nullptr;
  }
  // The points of a layer's path as they are seen.
  static std::vector<PhSplineKnot2f> inWorld(PhLayer *layer) {
    auto knots = shapeOf(layer)->vectorShape().knots();
    const PhMatrix4f m = layer->renderMatrix();
    const auto way = [&](const PhVector2f &v) {
      return PhVector2f(m(0, 0) * v.x() + m(0, 1) * v.y(),
                        m(1, 0) * v.x() + m(1, 1) * v.y());
    };
    for (PhSplineKnot2f &knot : knots) {
      knot.position = way(knot.position) + PhVector2f(m(0, 3), m(1, 3));
      knot.inTangent = way(knot.inTangent);
      knot.outTangent = way(knot.outTangent);
    }
    return knots;
  }

  PhCommandServer *commands = nullptr;
  PhSceneComposite scene;
  PhLayer *canvas = nullptr;
  std::shared_ptr<PhPenLayerComponent> pen;
};

} // namespace

TEST_F(PhPenLayerTest, ClicksMakeCornersAndTheFirstPointClosesThem) {
  click({-100.0f, -50.0f});
  EXPECT_TRUE(pen->isDrawing());
  click({100.0f, -50.0f});
  click({0.0f, 150.0f});
  EXPECT_FALSE(commands->canUndo()) << "nothing is made before it is done";
  click({-97.0f, -52.0f}); // close to it is on it
  EXPECT_FALSE(pen->isDrawing());

  PhLayer *layer = drawn();
  ASSERT_NE(layer, nullptr);
  EXPECT_EQ(layer->parent(), canvas);
  EXPECT_EQ(layer->name(), "Path");
  EXPECT_NE(layer->getComponent<PhRendererLayerComponent>(), nullptr);
  expectNear(layer->size(), {200.0f, 200.0f});
  expectNear(layer->position(), {0.0f, 50.0f});
  const auto *shape = shapeOf(layer);
  EXPECT_EQ(shape->kind(), Kind::Path);
  EXPECT_TRUE(shape->closed());
  EXPECT_EQ(shape->interpolation(), Interpolation::Linear);
  EXPECT_EQ(shape->fill(), PhShapeLayerComponent::Fill::Solid);
  EXPECT_EQ(shape->lineWidth(), 0.0f);
  const auto knots = inWorld(layer);
  ASSERT_EQ(knots.size(), 3u);
  expectNear(knots[0].position, {-100.0f, -50.0f});
  expectNear(knots[2].position, {0.0f, 150.0f});
  EXPECT_EQ(drawn(), nullptr) << "told once";

  // All of it is one step.
  commands->undo();
  EXPECT_EQ(canvas->childCount(), 0u);
  EXPECT_FALSE(commands->canUndo());
  commands->redo();
  EXPECT_EQ(canvas->childCount(), 1u);
}

TEST_F(PhPenLayerTest, APressThatIsPulledMakesARoundPoint) {
  click({-200.0f, 0.0f});
  pull({0.0f, 0.0f}, {60.0f, 40.0f});
  click({200.0f, 0.0f});
  pen->finish();

  PhLayer *layer = drawn();
  ASSERT_NE(layer, nullptr);
  const auto *shape = shapeOf(layer);
  EXPECT_FALSE(shape->closed());
  EXPECT_EQ(shape->interpolation(), Interpolation::Bezier);
  EXPECT_TRUE(shape->vectorShape().outline().isSmooth(1));
  const auto knots = inWorld(layer);
  ASSERT_EQ(knots.size(), 3u);
  expectNear(knots[1].outTangent, {60.0f, 40.0f});
  expectNear(knots[1].inTangent, {-60.0f, -40.0f});
  EXPECT_EQ(knots[0].outTangent.norm(), 0.0f);

  // It is a line, or there would be nothing of it to see.
  EXPECT_GT(shape->lineWidth(), 0.0f);
  EXPECT_EQ(shape->lineColor(), shape->fillColor());
  // As large as the curve, which does not go as far as its handles.
  EXPECT_NEAR(layer->size().x(), 400.0f, 0.1f);
  EXPECT_LT(layer->size().y(), 40.0f);
  EXPECT_GT(layer->size().y(), 10.0f);
}

TEST_F(PhPenLayerTest, AStraightLineHasALayerToo) {
  click({-100.0f, 20.0f});
  click({100.0f, 20.0f});
  pen->finish();
  PhLayer *layer = drawn();
  ASSERT_NE(layer, nullptr);
  expectNear(layer->size(), {200.0f, 1.0f});
  const auto knots = inWorld(layer);
  expectNear(knots[0].position, {-100.0f, 20.0f});
  expectNear(knots[1].position, {100.0f, 20.0f});
}

TEST_F(PhPenLayerTest, ASinglePointIsNothing) {
  click({10.0f, 10.0f});
  pen->finish();
  EXPECT_FALSE(pen->isDrawing());
  EXPECT_EQ(drawn(), nullptr);
  EXPECT_EQ(canvas->childCount(), 0u);
  EXPECT_FALSE(commands->canUndo());
}

TEST_F(PhPenLayerTest, PointsAreTakenBackOneByOne) {
  click({0.0f, 0.0f});
  click({100.0f, 0.0f});
  click({100.0f, 100.0f});
  pen->takeBack();
  click({50.0f, 200.0f});
  pen->finish();
  const auto knots = inWorld(drawn());
  ASSERT_EQ(knots.size(), 3u);
  expectNear(knots[2].position, {50.0f, 200.0f});

  click({-300.0f, 0.0f});
  click({-200.0f, 0.0f});
  pen->takeBack();
  EXPECT_TRUE(pen->isDrawing());
  pen->takeBack();
  EXPECT_FALSE(pen->isDrawing());
  pen->takeBack();
  pen->finish();
  EXPECT_EQ(drawn(), nullptr);
}

TEST_F(PhPenLayerTest, TheLastPointGivesUpItsHandleOrGetsAnother) {
  click({-200.0f, 0.0f});
  pull({0.0f, 0.0f}, {60.0f, 40.0f});
  click({0.0f, 0.0f});
  click({200.0f, 0.0f});
  pen->finish();
  auto knots = inWorld(drawn());
  ASSERT_EQ(knots.size(), 3u);
  EXPECT_EQ(knots[1].outTangent.norm(), 0.0f);
  expectNear(knots[1].inTangent, {-60.0f, -40.0f});

  pen->setContinued({});
  click({-200.0f, -100.0f});
  pull({0.0f, -100.0f}, {60.0f, -60.0f});
  pull({0.0f, -100.0f}, {0.0f, -160.0f});
  click({200.0f, -100.0f});
  pen->finish();
  knots = inWorld(drawn());
  ASSERT_EQ(knots.size(), 3u);
  expectNear(knots[1].outTangent, {0.0f, -60.0f});
  expectNear(knots[1].inTangent, {-60.0f, -40.0f});
}

TEST_F(PhPenLayerTest, AltPullsOneHandleAlone) {
  click({-200.0f, 0.0f});
  press({0.0f, 0.0f});
  move({60.0f, 40.0f});
  move({0.0f, 80.0f}, PhModAlt);
  release({0.0f, 80.0f}, PhModAlt);
  click({200.0f, 0.0f});
  pen->finish();
  const auto knots = inWorld(drawn());
  expectNear(knots[1].inTangent, {-60.0f, -40.0f});
  expectNear(knots[1].outTangent, {0.0f, 80.0f});
}

TEST_F(PhPenLayerTest, ShiftKeepsToStepsOf45Degrees) {
  click({0.0f, 0.0f});
  click({100.0f, 8.0f}, PhModShift);
  press({90.0f, 100.0f}, PhModShift); // straight up from there
  move({200.0f, 190.0f}, PhModShift);
  release({200.0f, 190.0f}, PhModShift);
  pen->finish();
  const auto knots = inWorld(drawn());
  ASSERT_EQ(knots.size(), 3u);
  expectNear(knots[1].position, {100.0f, 0.0f});
  expectNear(knots[2].position, {100.0f, 100.0f});
  EXPECT_NEAR(knots[2].outTangent.x(), knots[2].outTangent.y(), 1e-2f);
  EXPECT_GT(knots[2].outTangent.x(), 90.0f);
}

TEST_F(PhPenLayerTest, PointsSnapToTheCanvasUnlessAltIsHeld) {
  scene.setSnapEnabled(true);
  click({-395.0f, -293.0f});
  click({4.0f, 100.0f});
  click({393.0f, 100.0f}, PhModAlt);
  pen->finish();
  const auto knots = inWorld(drawn());
  ASSERT_EQ(knots.size(), 3u);
  expectNear(knots[0].position, {-400.0f, -300.0f});
  expectNear(knots[1].position, {0.0f, 100.0f});
  expectNear(knots[2].position, {393.0f, 100.0f});
}

TEST_F(PhPenLayerTest, ThePathIsClosedByACurve) {
  // Round at its first point: closed by a click, it is round there still.
  pull({-100.0f, 0.0f}, {-100.0f, 60.0f});
  click({100.0f, 0.0f});
  click({-100.0f, 0.0f});
  PhLayer *layer = drawn();
  ASSERT_NE(layer, nullptr) << "two points around something bent";
  EXPECT_TRUE(shapeOf(layer)->closed());
  auto knots = inWorld(layer);
  ASSERT_EQ(knots.size(), 3u) << "a closed path has three";
  expectNear(knots[0].inTangent, {0.0f, -60.0f});

  // Pulled, the way that leaves there turns along and is as long as it was.
  pull({-100.0f, 200.0f}, {-100.0f, 260.0f});
  click({100.0f, 200.0f});
  click({0.0f, 100.0f});
  pull({-100.0f, 200.0f}, {-20.0f, 200.0f});
  knots = inWorld(drawn());
  ASSERT_EQ(knots.size(), 3u);
  expectNear(knots[0].inTangent, {-80.0f, 0.0f});
  expectNear(knots[0].outTangent, {60.0f, 0.0f});

  // With Alt only the way back bends.
  pull({-100.0f, -200.0f}, {-100.0f, -140.0f});
  click({100.0f, -200.0f});
  click({0.0f, -280.0f});
  pull({-100.0f, -200.0f}, {-20.0f, -200.0f}, PhModAlt);
  knots = inWorld(drawn());
  expectNear(knots[0].inTangent, {-80.0f, 0.0f});
  expectNear(knots[0].outTangent, {0.0f, 60.0f});
}

TEST_F(PhPenLayerTest, TwoPointsOfAStraightLineDoNotClose) {
  click({-100.0f, 0.0f});
  click({100.0f, 0.0f});
  click({-100.0f, 0.0f});
  EXPECT_TRUE(pen->isDrawing());
  pen->finish();
  PhLayer *layer = drawn();
  ASSERT_NE(layer, nullptr);
  EXPECT_FALSE(shapeOf(layer)->closed());
}

// Where it was drawn, whatever became of the canvas.
TEST_F(PhPenLayerTest, OnACanvasThatIsTurnedAndScaled) {
  canvas->setPosition({50.0f, -30.0f});
  canvas->setRotation(30.0f);
  canvas->setScale({2.0f, 0.5f});
  click({0.0f, 0.0f});
  pull({80.0f, 10.0f}, {100.0f, 40.0f});
  click({60.0f, 90.0f});
  pen->finish();
  PhLayer *layer = drawn();
  ASSERT_NE(layer, nullptr);
  EXPECT_EQ(layer->parent(), canvas);
  EXPECT_EQ(layer->rotation(), 0.0f);
  const auto knots = inWorld(layer);
  expectNear(knots[0].position, {0.0f, 0.0f}, 0.05f);
  expectNear(knots[1].position, {80.0f, 10.0f}, 0.05f);
  expectNear(knots[1].outTangent, {20.0f, 30.0f}, 0.05f);
  expectNear(knots[2].position, {60.0f, 90.0f}, 0.05f);
}

TEST_F(PhPenLayerTest, WhatIsDrawnGoesOnTheCanvasItBeginsOn) {
  PhLayer *other = scene.rootLayer()->createChild("Other");
  other->setSize({200.0f, 200.0f});
  other->setPosition({300.0f, 0.0f});
  other->addComponent(std::make_shared<PhCanvasLayerComponent>());
  click({300.0f, 0.0f});
  click({0.0f, 0.0f});
  pen->finish();
  PhLayer *first = drawn();
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(first->parent(), other);
  pen->setContinued({});
  click({0.0f, 0.0f});
  click({300.0f, 0.0f});
  pen->finish();
  EXPECT_EQ(drawn()->parent(), canvas);
  click({-450.0f, -450.0f}); // beside them all
  click({-450.0f, 450.0f});
  pen->finish();
  PhLayer *third = drawn();
  ASSERT_NE(third, nullptr);
  EXPECT_EQ(third->parent(), canvas);
  EXPECT_EQ(third->name(), "Path (1)");
}

TEST_F(PhPenLayerTest, AnOpenPathGoesOnFromEitherEnd) {
  click({0.0f, 0.0f});
  click({100.0f, 0.0f});
  pen->finish();
  PhLayer *layer = drawn();
  ASSERT_NE(layer, nullptr);
  expectNear(layer->size(), {100.0f, 1.0f});

  // From the last one, which it is known by without being selected.
  click({100.0f, 0.0f});
  EXPECT_TRUE(pen->isDrawing());
  click({100.0f, 100.0f});
  pen->finish();
  EXPECT_EQ(drawn(), layer);
  EXPECT_EQ(canvas->childCount(), 1u);
  auto knots = inWorld(layer);
  ASSERT_EQ(knots.size(), 3u);
  expectNear(knots[2].position, {100.0f, 100.0f});
  EXPECT_EQ(shapeOf(layer)->interpolation(), Interpolation::Linear);
  // Its layer goes along.
  expectNear(layer->size(), {100.0f, 100.0f});
  expectNear(layer->position(), {50.0f, 50.0f});
  expectNear(layer->pivot(), {0.5f, 0.5f});

  // From the first one the new points are before it, though the layer moves
  // meanwhile.
  click({0.0f, 0.0f});
  pull({-100.0f, 0.0f}, {-100.0f, 50.0f});
  layer->setPosition(layer->position() + PhVector2f(0.0f, 30.0f));
  click({-200.0f, 30.0f});
  pen->finish();
  knots = inWorld(layer);
  ASSERT_EQ(knots.size(), 5u);
  expectNear(knots[0].position, {-200.0f, 30.0f});
  expectNear(knots[1].position, {-100.0f, 30.0f});
  expectNear(knots[1].inTangent, {0.0f, 50.0f});
  expectNear(knots[1].outTangent, {0.0f, -50.0f});
  expectNear(knots[4].position, {100.0f, 130.0f});

  commands->undo();
  EXPECT_EQ(shapeOf(layer)->vectorShape().pointCount(), 3u);
  commands->undo();
  EXPECT_EQ(shapeOf(layer)->vectorShape().pointCount(), 2u);
  EXPECT_EQ(shapeOf(layer)->interpolation(), Interpolation::Linear);
  expectNear(layer->size(), {100.0f, 1.0f});
}

TEST_F(PhPenLayerTest, AnOpenPathIsClosedAtItsOtherEnd) {
  click({0.0f, 0.0f});
  click({100.0f, 0.0f});
  click({100.0f, 100.0f});
  pen->finish();
  PhLayer *layer = drawn();
  click({100.0f, 100.0f});
  click({0.0f, 0.0f});
  EXPECT_FALSE(pen->isDrawing());
  EXPECT_EQ(drawn(), layer);
  EXPECT_TRUE(shapeOf(layer)->closed());
  EXPECT_EQ(shapeOf(layer)->vectorShape().pointCount(), 3u);

  // Closed, it has no ends.
  click({0.0f, 0.0f});
  click({-100.0f, 0.0f});
  pen->finish();
  EXPECT_NE(drawn(), layer);
  EXPECT_EQ(canvas->childCount(), 2u);
}

TEST_F(PhPenLayerTest, TakingAnEndAndLeavingItChangesNothing) {
  click({0.0f, 0.0f});
  click({100.0f, 0.0f});
  pen->finish();
  PhLayer *layer = drawn();
  commands->clear();
  click({100.0f, 0.0f});
  pen->finish();
  click({100.0f, 0.0f});
  click({200.0f, 0.0f});
  pen->takeBack();
  pen->takeBack();
  EXPECT_FALSE(pen->isDrawing());
  EXPECT_FALSE(commands->canUndo());
  EXPECT_EQ(shapeOf(layer)->vectorShape().pointCount(), 2u);
  EXPECT_EQ(drawn(), nullptr);

  layer->setLocked(true);
  click({100.0f, 0.0f});
  click({200.0f, 0.0f});
  pen->finish();
  EXPECT_NE(drawn(), layer) << "a locked one is left alone";
}

// Its layer may be undone or deleted while the path goes on.
TEST_F(PhPenLayerTest, APathWhoseLayerIsGoneIsLetGo) {
  click({0.0f, 0.0f});
  click({100.0f, 0.0f});
  pen->finish();
  drawn();
  click({100.0f, 0.0f});
  click({200.0f, 0.0f});
  commands->undo();
  pen->finish();
  EXPECT_FALSE(pen->isDrawing());
  EXPECT_EQ(drawn(), nullptr);
  EXPECT_EQ(canvas->childCount(), 0u);

  click({100.0f, 0.0f}); // a new one, there is no end here any more
  click({200.0f, 0.0f});
  pen->finish();
  EXPECT_EQ(inWorld(drawn()).size(), 2u);
}

TEST_F(PhPenLayerTest, TheViewCanBeMovedWhileAPathIsDrawn) {
  click({0.0f, 0.0f});
  scene.setViewZoom(4.0f);
  scene.setViewOffset(-200.0f, 90.0f);
  click({50.0f, 0.0f});
  click({50.0f, 4.0f}); // 16 pixels off now, so another point
  pen->finish();
  const auto knots = inWorld(drawn());
  ASSERT_EQ(knots.size(), 3u);
  expectNear(knots[1].position, {50.0f, 0.0f});
  expectNear(knots[2].position, {50.0f, 4.0f});
}
