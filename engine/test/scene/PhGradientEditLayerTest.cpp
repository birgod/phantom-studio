#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhGradientEditLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapePartLayerComponents.hpp"

#include <memory>
#include <numbers>

#include <gtest/gtest.h>

// The handles of a gradient, taken by the mouse as a person does.
namespace {

using Fill = PhShapeLayerComponent::Fill;
using Handle = PhGradientEditLayerComponent::Handle;

void expectNear(const PhVector2f &a, const PhVector2f &b, float eps = 1e-3f) {
  EXPECT_NEAR(a.x(), b.x(), eps);
  EXPECT_NEAR(a.y(), b.y(), eps);
}

// A layer twice as wide as it is high in the middle of the view, a unit of the
// scene to a pixel: (0, 0) is at (300, 600) of the view, (1, 1) at (700, 400).
class PhGradientEditLayerTest : public ::testing::Test {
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
    node = scene.rootLayer()->createChild("Shape");
    node->setSize({400.0f, 200.0f});
    shape = std::make_shared<PhShapeLayerComponent>();
    shape->setFill(Fill::Linear);
    node->addComponent(shape);
    tool = std::make_shared<PhGradientEditLayerComponent>();
    node->addComponent(tool);
  }
  void TearDown() override { commands->clear(); }

  static PhVector2f inView(const PhVector2f &local) {
    return {300.0f + local.x() * 400.0f, 600.0f - local.y() * 200.0f};
  }
  PhVector2f handle(Handle which) const {
    PhVector2f at(-1.0f, -1.0f);
    EXPECT_TRUE(tool->handleAt(which, at));
    return at;
  }
  bool has(Handle which) const {
    PhVector2f at(0.0f, 0.0f);
    return tool->handleAt(which, at);
  }

  bool button(PhMouseButtonEvent::Action action, const PhVector2f &local,
              uint32_t modifiers = 0) {
    const PhVector2f at = inView(local);
    return tool->onEvent(
        PhMouseButtonEvent{.button = PhMouseButtonEvent::Button::Left,
                           .action = action,
                           .x = at.x(),
                           .y = at.y(),
                           .modifiers = modifiers});
  }
  bool press(const PhVector2f &local) {
    return button(PhMouseButtonEvent::Action::Press, local);
  }
  void release(const PhVector2f &local) {
    button(PhMouseButtonEvent::Action::Release, local);
  }
  void move(const PhVector2f &local, uint32_t modifiers = 0) {
    const PhVector2f at = inView(local);
    tool->onEvent(PhMouseMoveEvent{.x = at.x(),
                                   .y = at.y(),
                                   .dx = 0.0f,
                                   .dy = 0.0f,
                                   .modifiers = modifiers});
  }
  void drag(const PhVector2f &from, const PhVector2f &to,
            uint32_t modifiers = 0) {
    EXPECT_TRUE(press(from));
    move(to, modifiers);
    release(to);
  }
  void click(const PhVector2f &local) {
    EXPECT_TRUE(press(local));
    release(local);
  }

  PhCommandServer *commands = nullptr;
  PhSceneComposite scene;
  PhLayer *node = nullptr;
  std::shared_ptr<PhShapeLayerComponent> shape;
  std::shared_ptr<PhGradientEditLayerComponent> tool;
};

} // namespace

TEST_F(PhGradientEditLayerTest, TheEndsOfALinearOneAreMovedAlone) {
  EXPECT_FALSE(has(Handle::Aspect));
  EXPECT_FALSE(has(Handle::Focus));
  // Taken a little off its middle, it does not jump.
  drag({1.01f, 0.5f}, {0.81f, 0.9f});
  expectNear(shape->gradientEnd(), {0.8f, 0.9f});
  expectNear(shape->gradientStart(), {0.0f, 0.5f});
  drag({0.0f, 0.5f}, {-0.2f, 0.1f});
  expectNear(shape->gradientStart(), {-0.2f, 0.1f});
  expectNear(shape->gradientEnd(), {0.8f, 0.9f});

  commands->undo();
  expectNear(shape->gradientStart(), {0.0f, 0.5f});
  expectNear(shape->gradientEnd(), {0.8f, 0.9f});
  commands->undo();
  expectNear(shape->gradientEnd(), {1.0f, 0.5f});
  EXPECT_FALSE(commands->canUndo());
  commands->redo();
  expectNear(shape->gradientEnd(), {0.8f, 0.9f});
}

TEST_F(PhGradientEditLayerTest, TheWayTakesAllOfItAlongInOneStep) {
  drag({0.5f, 0.5f}, {0.6f, 0.3f});
  expectNear(shape->gradientStart(), {0.1f, 0.3f});
  expectNear(shape->gradientEnd(), {1.1f, 0.3f});
  commands->undo();
  expectNear(shape->gradientStart(), {0.0f, 0.5f});
  expectNear(shape->gradientEnd(), {1.0f, 0.5f});
  EXPECT_FALSE(commands->canUndo());
  // Along one axis only, the one it goes further on.
  drag({0.5f, 0.5f}, {0.6f, 0.45f}, PhModShift);
  expectNear(shape->gradientStart(), {0.1f, 0.5f});
}

TEST_F(PhGradientEditLayerTest, ShiftTurnsTheEndInSteps) {
  drag({1.0f, 0.5f}, {0.5f, 1.45f}, PhModShift);
  // 45 degrees as it is seen, though the layer is twice as wide as high.
  const PhVector2f way(shape->gradientEnd() - shape->gradientStart());
  EXPECT_NEAR(way.x() * 400.0f, way.y() * 200.0f, 0.01f);
  EXPECT_NEAR(way.x() * 400.0f, 195.0f, 0.5f);
}

TEST_F(PhGradientEditLayerTest, TheMiddleOfARoundOneTakesItAlong) {
  shape->setFill(Fill::Radial);
  shape->setGradientAspect(0.5f);
  drag(handle(Handle::Start), {0.4f, 0.7f});
  expectNear(shape->gradientStart(), {0.4f, 0.7f});
  expectNear(shape->gradientEnd(), {0.9f, 0.7f});
  EXPECT_EQ(shape->gradientAspect(), 0.5f);
  commands->undo();
  expectNear(shape->gradientStart(), {0.5f, 0.5f});
  expectNear(shape->gradientEnd(), {1.0f, 0.5f});
}

TEST_F(PhGradientEditLayerTest, TheSideMakesAnEllipseOfTheCircle) {
  shape->setFill(Fill::Radial);
  // 200 pixels from the middle, as the end is.
  expectNear(handle(Handle::Aspect), {0.5f, 1.5f});
  drag({0.5f, 1.5f}, {0.7f, 1.0f});
  EXPECT_NEAR(shape->gradientAspect(), 0.5f, 1e-3f);
  expectNear(handle(Handle::Aspect), {0.5f, 1.0f});
  // Nearly a circle is one, unless told otherwise.
  drag({0.5f, 1.0f}, {0.5f, 1.48f});
  EXPECT_EQ(shape->gradientAspect(), 1.0f);
  drag({0.5f, 1.5f}, {0.5f, 1.48f}, PhModAlt);
  EXPECT_NEAR(shape->gradientAspect(), 0.98f, 1e-3f);
  // On the way itself it is as thin as can still be taken hold of.
  drag(handle(Handle::Aspect), {0.5f, 0.5f});
  EXPECT_GT(shape->gradientAspect(), 0.0f);
  EXPECT_FALSE(has(Handle::None));

  shape->setFill(Fill::Angular);
  EXPECT_TRUE(has(Handle::Aspect));
  EXPECT_FALSE(has(Handle::Focus));
}

TEST_F(PhGradientEditLayerTest, TheFocusIsBesideTheMiddleItIsIn) {
  shape->setFill(Fill::Radial);
  // Away from the end, where it can be told from the middle.
  const PhVector2f beside = handle(Handle::Focus);
  EXPECT_LT(beside.x(), 0.47f);
  EXPECT_NEAR(beside.y(), 0.5f, 1e-3f);
  drag(beside, {0.6f, 0.75f});
  // Half as far as the end is, a quarter to the left of the way there.
  expectNear(shape->gradientFocus(), {0.2f, 0.25f});
  expectNear(handle(Handle::Focus), {0.6f, 0.75f});

  // Seen elsewhere in a flat one, and still under the mouse.
  shape->setGradientAspect(0.5f);
  expectNear(handle(Handle::Focus), {0.6f, 0.625f});
  drag({0.6f, 0.625f}, {0.7f, 0.625f});
  expectNear(shape->gradientFocus(), {0.4f, 0.25f});

  drag({0.7f, 0.625f}, {0.7f, 0.7f}, PhModShift);
  expectNear(shape->gradientFocus(), {0.4f, 0.0f});
  // No further than the rim, and back in the middle near it.
  drag({0.7f, 0.5f}, {1.4f, 0.5f});
  expectNear(shape->gradientFocus(), {1.0f, 0.0f});
  commands->undo();
  drag({0.7f, 0.5f}, {0.51f, 0.5f});
  expectNear(shape->gradientFocus(), {0.0f, 0.0f}, 0.0f);
}

TEST_F(PhGradientEditLayerTest, TheEndsLandOnTheLayersOwnPlaces) {
  scene.setSnapEnabled(true);
  drag({1.0f, 0.5f}, {0.985f, 0.97f});
  expectNear(shape->gradientEnd(), {1.0f, 1.0f}, 0.0f);
  drag({1.0f, 1.0f}, {0.985f, 0.97f}, PhModAlt);
  expectNear(shape->gradientEnd(), {0.985f, 0.97f});
  scene.setSnapEnabled(false);
  drag({0.985f, 0.97f}, {0.99f, 0.52f});
  expectNear(shape->gradientEnd(), {0.99f, 0.52f});
}

// They lie on one another as they are made, and each can be got at.
TEST_F(PhGradientEditLayerTest, AClickGoesOnToTheGradientBelow) {
  auto over = std::make_shared<PhShapeFillLayerComponent>();
  over->setFill(Fill::Linear);
  node->addComponent(over);
  auto line = std::make_shared<PhShapeLineLayerComponent>();
  node->addComponent(line);
  EXPECT_EQ(tool->edited(), over.get()) << "the one in front";
  drag({1.0f, 0.5f}, {1.0f, 0.9f});
  expectNear(over->gradientEnd(), {1.0f, 0.9f});
  expectNear(shape->gradientEnd(), {1.0f, 0.5f});

  // Both start at one place.
  click({0.0f, 0.5f});
  EXPECT_EQ(tool->edited(), shape.get());
  click({0.0f, 0.5f});
  EXPECT_EQ(tool->edited(), over.get());
  // The other one's end is there to be taken at once.
  drag({1.0f, 0.5f}, {0.8f, 0.2f});
  EXPECT_EQ(tool->edited(), shape.get());
  expectNear(shape->gradientEnd(), {0.8f, 0.2f});
  commands->undo();
  expectNear(shape->gradientEnd(), {1.0f, 0.5f});
  commands->undo();
  expectNear(over->gradientEnd(), {1.0f, 0.5f});
  EXPECT_FALSE(commands->canUndo()) << "a click is no step";

  // One that is not seen has no handles, whichever was taken.
  shape->setFill(Fill::Solid);
  EXPECT_EQ(tool->edited(), over.get());
  over->setEnabled(false);
  EXPECT_FALSE(tool->hasTarget());
  line->setPaint(Fill::Angular);
  EXPECT_EQ(tool->edited(), line.get());
}

TEST_F(PhGradientEditLayerTest, PuttingItAwayKeepsWhatWasDragged) {
  EXPECT_TRUE(press({1.0f, 0.5f}));
  move({0.8f, 0.5f});
  tool->finish();
  node->removeComponent(tool.get());
  EXPECT_FALSE(tool->isDragging());
  expectNear(shape->gradientEnd(), {0.8f, 0.5f});
  commands->undo();
  expectNear(shape->gradientEnd(), {1.0f, 0.5f});
}

// The one below it is not what was dragged.
TEST_F(PhGradientEditLayerTest, AGradientGoneInADragLeavesTheOthersAlone) {
  auto over = std::make_shared<PhShapeFillLayerComponent>();
  over->setFill(Fill::Radial);
  node->addComponent(over);
  shape->setGradientEnd({0.7f, 0.1f});
  for (const bool byRelease : {true, false}) {
    over->setFill(Fill::Radial);
    EXPECT_TRUE(press({1.0f, 0.5f}));
    move({0.9f, 0.9f});
    EXPECT_EQ(tool->edited(), over.get());
    over->setFill(Fill::Solid);
    byRelease ? release({0.9f, 0.9f}) : move({0.8f, 0.8f});
    EXPECT_FALSE(tool->isDragging());
    expectNear(shape->gradientEnd(), {0.7f, 0.1f}, 0.0f);
    expectNear(shape->gradientStart(), {0.0f, 0.5f}, 0.0f);
    EXPECT_FALSE(commands->canUndo());
    over->setGradientEnd({1.0f, 0.5f});
  }
}

TEST_F(PhGradientEditLayerTest, AClickAndAMissChangeNothing) {
  EXPECT_FALSE(press({0.5f, 0.8f})) << "off the gradient";
  click({1.0f, 0.5f});
  EXPECT_FALSE(commands->canUndo());
  node->setLocked(true);
  EXPECT_FALSE(press({1.0f, 0.5f}));
  node->setLocked(false);
  shape->setFill(Fill::Solid);
  EXPECT_FALSE(tool->hasTarget());
  EXPECT_FALSE(press({1.0f, 0.5f}));
}

// A turned layer is dragged where the mouse is all the same.
TEST_F(PhGradientEditLayerTest, ATurnedLayerFollowsTheMouse) {
  node->setRotation(std::numbers::pi_v<float> / 2.0f);
  const float turn = node->rotation();
  ASSERT_NE(turn, 0.0f);
  scene.setViewZoom(2.0f);
  const PhMatrix4f &m = node->renderMatrix();
  const auto seen = [&](const PhVector2f &p) {
    return scene.worldToViewport({m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 3),
                                  m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 3)});
  };
  const PhVector2f from = seen({1.0f, 0.5f}), to = seen({0.7f, 0.2f});
  using Action = PhMouseButtonEvent::Action;
  const auto at = [&](Action action, const PhVector2f &p) {
    return tool->onEvent(
        PhMouseButtonEvent{.button = PhMouseButtonEvent::Button::Left,
                           .action = action,
                           .x = p.x(),
                           .y = p.y(),
                           .modifiers = 0});
  };
  EXPECT_TRUE(at(Action::Press, from));
  tool->onEvent(PhMouseMoveEvent{
      .x = to.x(), .y = to.y(), .dx = 0.0f, .dy = 0.0f, .modifiers = 0});
  EXPECT_TRUE(at(Action::Release, to));
  expectNear(shape->gradientEnd(), {0.7f, 0.2f});
}
