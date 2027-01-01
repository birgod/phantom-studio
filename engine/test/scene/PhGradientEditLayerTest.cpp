#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "core/PhGradient.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhGradientEditLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapePartLayerComponents.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "scene/composite/components/PhTextOutlineLayerComponent.hpp"

#include <memory>
#include <numbers>
#include <vector>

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
  bool doubleClick(const PhVector2f &local) {
    press(local);
    release(local);
    press(local); // Qt tells of the second one before the double-click
    return tool->doubleClick(inView(local));
  }
  PhVector2f stop(int which) const {
    PhVector2f at(-1.0f, -1.0f);
    EXPECT_TRUE(tool->stopAt(which, at)) << which;
    return at;
  }
  void setStops(std::vector<PhGradientStop> stops) {
    shape->setFillGradient(PhGradient(std::move(stops)));
  }
  std::vector<float> positions() const {
    std::vector<float> all;
    const PhGradient gradient = shape->fillGradient();
    for (const PhGradientStop &each : gradient.stops())
      all.push_back(each.position);
    return all;
  }
  void expectPositions(const std::vector<float> &expected) const {
    const std::vector<float> all = positions();
    ASSERT_EQ(all.size(), expected.size());
    for (size_t i = 0; i < all.size(); ++i)
      EXPECT_NEAR(all[i], expected[i], 2e-3f) << i;
  }
  PhColor colorOf(int which) const {
    return shape->fillGradient().stops().at(static_cast<size_t>(which)).color;
  }
  void click(const PhVector2f &local) {
    EXPECT_TRUE(press(local));
    release(local);
  }

  static inline const PhColor kRed{1.0f, 0.0f, 0.0f, 1.0f};
  static inline const PhColor kGreen{0.0f, 1.0f, 0.0f, 1.0f};
  static inline const PhColor kBlue{0.0f, 0.0f, 1.0f, 0.5f};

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

// Beside the way, and so clear of its ends.
TEST_F(PhGradientEditLayerTest, AColourIsDraggedAlongTheWay) {
  setStops({{0.0f, kRed}, {0.5f, kGreen}, {1.0f, kBlue}});
  expectNear(stop(0), {0.0f, 0.4f});
  expectNear(stop(1), {0.5f, 0.4f});
  EXPECT_FALSE(tool->hasSelection());
  // Only what it goes along the way counts.
  drag({0.51f, 0.4f}, {0.71f, 0.9f});
  expectPositions({0.0f, 0.7f, 1.0f});
  EXPECT_EQ(tool->selectedStop(), 1);
  // Past another one, it is the same colour that is dragged and chosen.
  drag(stop(1), {-0.5f, 0.4f});
  expectPositions({0.0f, 0.0f, 1.0f});
  EXPECT_EQ(colorOf(1), kGreen);
  commands->undo();
  drag(stop(0), {0.9f, 0.4f});
  expectPositions({0.7f, 0.9f, 1.0f});
  EXPECT_EQ(colorOf(1), kRed);
  EXPECT_EQ(tool->selectedStop(), 1);
  commands->undo();
  commands->undo();
  expectPositions({0.0f, 0.5f, 1.0f});
  EXPECT_EQ(colorOf(0), kRed);
  EXPECT_FALSE(commands->canUndo());
  // In twentieths.
  drag(stop(1), {0.63f, 0.4f}, PhModShift);
  expectPositions({0.0f, 0.65f, 1.0f});
  // The ends of the gradient stay where they are.
  expectNear(shape->gradientStart(), {0.0f, 0.5f}, 0.0f);
  expectNear(shape->gradientEnd(), {1.0f, 0.5f}, 0.0f);
  click({1.0f, 0.5f});
  EXPECT_FALSE(tool->hasSelection()) << "an end is chosen, and no colour";
}

TEST_F(PhGradientEditLayerTest, TwoColoursMeetInAHardEdge) {
  setStops({{0.0f, kRed}, {0.4f, kGreen}, {0.6f, kBlue}, {1.0f, kRed}});
  scene.setSnapEnabled(true);
  drag(stop(1), {0.594f, 0.4f});
  EXPECT_EQ(positions()[1], positions()[2]);
  EXPECT_EQ(colorOf(1), kGreen) << "it came from before the other";
  EXPECT_EQ(tool->selectedStop(), 1);
  // Of the two at one place, the chosen one is taken, and a click leaves it.
  click(stop(1));
  EXPECT_EQ(tool->selectedStop(), 1);
  EXPECT_EQ(colorOf(1), kGreen);
  drag(stop(1), {0.5f, 0.4f});
  EXPECT_EQ(colorOf(1), kGreen);
  // From the other side.
  drag(stop(2), {0.51f, 0.4f});
  EXPECT_EQ(positions()[1], positions()[2]);
  EXPECT_EQ(colorOf(2), kBlue);
  drag(stop(2), {0.51f, 0.4f}, PhModAlt);
  EXPECT_NE(positions()[1], positions()[2]);
}

TEST_F(PhGradientEditLayerTest, TwoClicksOnTheWayMakeAColourThere) {
  setStops({{0.0f, kRed}, {1.0f, kGreen}});
  EXPECT_TRUE(doubleClick({0.25f, 0.5f}));
  move({0.252f, 0.5f}); // a hand is never quite still
  release({0.252f, 0.5f});
  expectPositions({0.0f, 0.25f, 1.0f});
  EXPECT_NEAR(colorOf(1).r, 0.75f, 1e-3f);
  EXPECT_NEAR(colorOf(1).g, 0.25f, 1e-3f);
  EXPECT_EQ(tool->selectedStop(), 1);
  EXPECT_FALSE(tool->takeColorRequest());
  commands->undo();
  expectPositions({0.0f, 1.0f});
  EXPECT_FALSE(commands->canUndo());
  // Held, it is dragged on, in the same step.
  EXPECT_TRUE(doubleClick({0.25f, 0.5f}));
  move({0.6f, 0.5f});
  release({0.6f, 0.5f});
  expectPositions({0.0f, 0.6f, 1.0f});
  EXPECT_NEAR(colorOf(1).r, 0.75f, 1e-3f);
  commands->undo();
  expectPositions({0.0f, 1.0f});
  EXPECT_FALSE(commands->canUndo());
  EXPECT_FALSE(doubleClick({0.5f, 0.8f}));
  EXPECT_FALSE(doubleClick({1.0f, 0.5f})) << "its end is there";
  expectPositions({0.0f, 1.0f});
}

// The first of the clicks has gone on to the other gradient by then.
TEST_F(PhGradientEditLayerTest, TwoClicksAreOnTheGradientThatHadTheHandles) {
  auto over = std::make_shared<PhShapeFillLayerComponent>();
  over->setFill(Fill::Linear);
  node->addComponent(over);
  EXPECT_TRUE(doubleClick({0.5f, 0.5f}));
  release({0.5f, 0.5f});
  EXPECT_EQ(tool->edited(), over.get());
  EXPECT_EQ(over->fillGradient().stops().size(), 3u);
  EXPECT_EQ(shape->fillGradient().stops().size(), 2u);
}

TEST_F(PhGradientEditLayerTest, TwoClicksOnAColourAskForAnother) {
  setStops({{0.0f, kRed}, {0.5f, kGreen}, {1.0f, kBlue}});
  EXPECT_TRUE(doubleClick(stop(2)));
  release(stop(2));
  EXPECT_EQ(tool->selectedStop(), 2);
  EXPECT_EQ(tool->takeColorRequest(), kBlue);
  EXPECT_FALSE(tool->takeColorRequest()) << "asked once";
  EXPECT_FALSE(commands->canUndo());
  tool->answerColorRequest(kGreen);
  EXPECT_EQ(colorOf(2), kGreen);
  tool->answerColorRequest(kRed);
  EXPECT_EQ(colorOf(2), kGreen) << "answered once";
  commands->undo();
  EXPECT_EQ(colorOf(2), kBlue);
  EXPECT_FALSE(commands->canUndo());
  // Gone or another one meanwhile.
  EXPECT_TRUE(doubleClick(stop(1)));
  release(stop(1));
  EXPECT_TRUE(tool->takeColorRequest());
  setStops({{0.0f, kRed}, {0.7f, kGreen}, {1.0f, kBlue}});
  tool->answerColorRequest(kRed);
  EXPECT_EQ(colorOf(1), kGreen);
}

TEST_F(PhGradientEditLayerTest, TheChosenColourIsTakenAway) {
  setStops({{0.0f, kRed}, {0.5f, kGreen}, {1.0f, kBlue}});
  tool->removeSelection();
  expectPositions({0.0f, 0.5f, 1.0f});
  click(stop(1));
  tool->removeSelection();
  expectPositions({0.0f, 1.0f});
  tool->removeSelection();
  expectPositions({0.0f, 1.0f}); // no gradient is of less than two
  commands->undo();
  expectPositions({0.0f, 0.5f, 1.0f});
  EXPECT_FALSE(commands->canUndo());
  // One that an undo has taken away is not chosen any more.
  click(stop(2));
  setStops({{0.0f, kRed}, {1.0f, kBlue}});
  EXPECT_FALSE(tool->hasSelection());
}

// Around the rim, as a clock goes from the way to the end on.
TEST_F(PhGradientEditLayerTest, TheColoursOfAnAngularOneAreAroundIt) {
  shape->setFill(Fill::Angular);
  shape->setGradientStart({0.5f, 0.5f});
  shape->setGradientEnd({0.75f, 0.5f}); // 100 pixels to the right
  setStops({{0.0f, kRed}, {0.25f, kGreen}, {1.0f, kBlue}});
  expectNear(stop(1), {0.5f, 0.5f - 120.0f / 200.0f});
  // The first and the last one on their sides of the end.
  EXPECT_LT(stop(0).y(), 0.49f);
  EXPECT_GT(stop(2).y(), 0.51f);
  // A quarter further.
  drag(stop(1), {0.2f, 0.5f});
  expectPositions({0.0f, 0.5f, 1.0f});
  // Not past where it begins anew, however far it is dragged around.
  EXPECT_TRUE(press(stop(1)));
  for (const PhVector2f &at : {PhVector2f(0.5f, 1.1f), PhVector2f(0.8f, 0.45f),
                               PhVector2f(0.5f, 0.1f)})
    move(at);
  release({0.5f, 0.1f});
  expectPositions({0.0f, 1.0f, 1.0f});
  commands->undo();

  // A new one on the rim, and none on the way.
  EXPECT_FALSE(doubleClick({0.6f, 0.5f}));
  const float eighth = std::numbers::sqrt2_v<float> / 2.0f;
  const PhVector2f rim(0.5f + 0.25f * eighth, 0.5f + 0.5f * eighth);
  EXPECT_TRUE(doubleClick(rim));
  release(rim);
  expectPositions({0.0f, 0.5f, 0.875f, 1.0f});
  EXPECT_EQ(tool->selectedStop(), 2);
}

TEST_F(PhGradientEditLayerTest, TheColoursOfALineAreItsOwn) {
  auto line = std::make_shared<PhShapeLineLayerComponent>();
  line->setPaint(Fill::Linear);
  line->setLineGradient(
      PhGradient({{0.0f, kRed}, {0.5f, kGreen}, {1.0f, kBlue}}));
  node->addComponent(line);
  drag(stop(1), {0.3f, 0.4f});
  EXPECT_NEAR(line->lineGradient().stops()[1].position, 0.3f, 1e-3f);
  tool->removeSelection();
  EXPECT_EQ(line->lineGradient().stops().size(), 2u);
  commands->undo();
  commands->undo();
  EXPECT_EQ(line->lineGradient().stops()[1].position, 0.5f);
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

TEST_F(PhGradientEditLayerTest, ATextHasThemToo) {
  auto text = std::make_shared<PhTextLayerComponent>();
  node->removeComponent(shape.get());
  node->addComponent(text);
  node->setSize({400.0f, 200.0f});
  EXPECT_FALSE(has(Handle::End)) << "of one colour";
  text->setFill(Fill::Linear);
  drag({1.0f, 0.5f}, {0.8f, 0.9f});
  expectNear(text->gradientEnd(), {0.8f, 0.9f});
  commands->undo();
  expectNear(text->gradientEnd(), {1.0f, 0.5f});
  EXPECT_TRUE(doubleClick({0.5f, 0.5f}));
  release({0.5f, 0.5f});
  EXPECT_EQ(text->fillGradient().stops().size(), 3u);
  commands->undo();
  EXPECT_EQ(text->fillGradient().stops().size(), 2u);
}

// One over each letter is on the first of them, and is moved by that.
TEST_F(PhGradientEditLayerTest, OneOverEachLetterIsOnTheFirst) {
  auto text = std::make_shared<PhTextLayerComponent>();
  node->removeComponent(shape.get());
  node->addComponent(text);
  text->setText("HHHH");
  text->setFontSize(200);
  text->setFill(Fill::Linear);
  text->setGradientOver(PhTextLayerComponent::GradientOver::Letters);
  text->onUpdateContent();
  const auto part = text->gradientPart(text->gradientOver());
  if (!part)
    GTEST_SKIP() << "no font available on host";
  expectNear(handle(Handle::Start), {0.0f, 0.5f});
  expectNear(handle(Handle::End), {part->on.width(), 0.5f});
  // The view is as the fixture has it for a layer of another size.
  const PhVector2f size = node->size();
  const auto inFixture = [&](const PhVector2f &place) {
    const PhVector2f local(part->on.x() + place.x() * part->on.width(),
                           part->on.y() + place.y() * part->on.height());
    return PhVector2f(0.5f + (local.x() - 0.5f) * size.x() / 400.0f,
                      0.5f + (local.y() - 0.5f) * size.y() / 200.0f);
  };
  drag(inFixture({1.0f, 0.5f}), inFixture({0.5f, 1.0f}));
  expectNear(text->gradientEnd(), {0.5f, 1.0f}, 1e-2f);
  expectNear(text->gradientStart(), {0.0f, 0.5f}, 1e-2f);
  commands->undo();
  drag(inFixture({0.5f, 0.5f}), inFixture({0.6f, 0.3f}));
  expectNear(text->gradientStart(), {0.1f, 0.3f}, 1e-2f);
  expectNear(text->gradientEnd(), {1.1f, 0.3f}, 1e-2f);
  commands->undo();
  // And so are its colours.
  text->setFillGradient(
      PhGradient({{0.0f, kRed}, {0.5f, kGreen}, {1.0f, kBlue}}));
  EXPECT_LT(stop(1).x(), part->on.width());
  EXPECT_GT(stop(1).x(), 0.0f);
}

// A click on both goes from one to the other, though they are of one component.
TEST_F(PhGradientEditLayerTest, TheOutlineOfATextHasThemToo) {
  auto text = std::make_shared<PhTextLayerComponent>();
  node->removeComponent(shape.get());
  node->addComponent(text);
  node->setSize({400.0f, 200.0f});
  text->setOutlineFill(Fill::Linear);
  EXPECT_FALSE(has(Handle::End)) << "it has no outline";
  text->setOutlineWidth(4.0f);
  drag({1.0f, 0.5f}, {0.8f, 0.9f});
  expectNear(text->outlineGradientEnd(), {0.8f, 0.9f});
  expectNear(text->gradientEnd(), {1.0f, 0.5f}, 0.0f);
  commands->undo();
  expectNear(text->outlineGradientEnd(), {1.0f, 0.5f});

  // What is in front of the other has them first.
  text->setFill(Fill::Linear);
  text->setGradientEnd({1.0f, 0.2f});
  for (const bool isBehind : {true, false}) {
    text->setOutlineBehind(isBehind);
    tool = std::make_shared<PhGradientEditLayerComponent>();
    node->addComponent(tool);
    expectNear(handle(Handle::End), {1.0f, isBehind ? 0.2f : 0.5f});
    click({0.0f, 0.5f});
    expectNear(handle(Handle::End), {1.0f, isBehind ? 0.5f : 0.2f});
    node->removeComponent(tool.get());
  }
  node->addComponent(tool);
  click({1.0f, 0.5f});
  EXPECT_TRUE(doubleClick({0.5f, 0.5f}));
  release({0.5f, 0.5f});
  EXPECT_EQ(text->outlineGradient().stops().size(), 3u);
  EXPECT_EQ(text->fillGradient().stops().size(), 2u);
  tool->removeSelection();
  EXPECT_EQ(text->outlineGradient().stops().size(), 2u);
  commands->undo();
  commands->undo();
  EXPECT_EQ(text->outlineGradient().stops().size(), 2u);

  // And so has each line around that.
  auto around = std::make_shared<PhTextOutlineLayerComponent>();
  node->addComponent(around);
  text->setOutlineFill(Fill::Solid);
  text->setFill(Fill::Solid);
  around->setPaint(Fill::Linear);
  EXPECT_EQ(tool->edited(), around.get());
  drag({1.0f, 0.5f}, {0.7f, 0.1f});
  expectNear(around->gradientEnd(), {0.7f, 0.1f});
  EXPECT_TRUE(doubleClick({0.35f, 0.3f}));
  release({0.35f, 0.3f});
  EXPECT_EQ(around->lineGradient().stops().size(), 3u);
  commands->undo();
  commands->undo();
  expectNear(around->gradientEnd(), {1.0f, 0.5f});
  EXPECT_EQ(around->lineGradient().stops().size(), 2u);
}
