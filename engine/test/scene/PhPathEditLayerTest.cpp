#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhPathEditLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"

#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

// The points and handles of a path, taken by the mouse as a person does.
namespace {

using Interpolation = PhSplineInterpolation;

void expectNear(const PhVector2f &a, const PhVector2f &b, float eps = 1e-3f) {
  EXPECT_NEAR(a.x(), b.x(), eps);
  EXPECT_NEAR(a.y(), b.y(), eps);
}

float turned(const PhVector2f &a, const PhVector2f &b) {
  return a.x() * b.y() - a.y() * b.x();
}

// How far apart two outlines of as many pieces are at most.
float apart(const std::vector<PhVector2f> &a,
            const std::vector<PhVector2f> &b) {
  EXPECT_EQ(a.size(), b.size());
  float most = 0.0f;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
    most = std::max(most, PhVector2f(a[i] - b[i]).norm());
  return most;
}

// A layer twice as wide as it is high in the middle of the view, a unit of the
// scene to a pixel: (0, 0) is at (300, 600) of the view, (1, 1) at (700, 400).
class PhPathEditLayerTest : public ::testing::Test {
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
    shape->setKind(PhShapeLayerComponent::Kind::Path);
    node->addComponent(shape);
    editor = std::make_shared<PhPathEditLayerComponent>();
    node->addComponent(editor);
    square(Interpolation::Linear);
  }
  void TearDown() override { commands->clear(); }

  // Its points at 0.2 and 0.8 each way, the first at the bottom left and round
  // to the left from there.
  void square(Interpolation interpolation) {
    PhVectorShape2d made;
    made.setInterpolation(interpolation);
    shape->setVectorShape(made);
  }
  static PhVector2f inView(const PhVector2f &local) {
    return {300.0f + local.x() * 400.0f, 600.0f - local.y() * 200.0f};
  }
  PhSplineKnot2f knot(int i) const {
    return shape->vectorShape().knots().at(static_cast<size_t>(i));
  }

  bool press(const PhVector2f &local, uint32_t modifiers = 0) {
    const PhVector2f at = inView(local);
    return editor->onEvent(
        PhMouseButtonEvent{.button = PhMouseButtonEvent::Button::Left,
                           .action = PhMouseButtonEvent::Action::Press,
                           .x = at.x(),
                           .y = at.y(),
                           .modifiers = modifiers});
  }
  void move(const PhVector2f &local, uint32_t modifiers = 0) {
    const PhVector2f at = inView(local);
    editor->onEvent(PhMouseMoveEvent{.x = at.x(),
                                     .y = at.y(),
                                     .dx = 0.0f,
                                     .dy = 0.0f,
                                     .modifiers = modifiers});
  }
  void release(const PhVector2f &local) {
    const PhVector2f at = inView(local);
    editor->onEvent(
        PhMouseButtonEvent{.button = PhMouseButtonEvent::Button::Left,
                           .action = PhMouseButtonEvent::Action::Release,
                           .x = at.x(),
                           .y = at.y(),
                           .modifiers = 0});
  }
  void click(const PhVector2f &local) {
    press(local);
    release(local);
  }
  void drag(const PhVector2f &from, const PhVector2f &to,
            uint32_t modifiers = 0) {
    EXPECT_TRUE(press(from, modifiers));
    move(to, modifiers);
    release(to);
  }
  bool doubleClick(const PhVector2f &local) {
    click(local);
    press(local); // Qt tells of the second one before the double-click
    const bool taken = editor->doubleClick(inView(local));
    move(local); // a hand is never quite still
    release(local);
    return taken;
  }

  PhCommandServer *commands = nullptr;
  PhSceneComposite scene;
  PhLayer *node = nullptr;
  std::shared_ptr<PhShapeLayerComponent> shape;
  std::shared_ptr<PhPathEditLayerComponent> editor;
};

} // namespace

TEST_F(PhPathEditLayerTest, ADoubleClickRoundsACornerAndAnotherMakesItOne) {
  EXPECT_TRUE(doubleClick({0.2f, 0.2f}));
  EXPECT_EQ(shape->interpolation(), Interpolation::Bezier);
  const PhSplineKnot2f round = knot(0);
  expectNear(round.position, {0.2f, 0.2f});
  EXPECT_GT(round.outTangent.norm(), 0.05f);
  expectNear(round.inTangent, PhVector2f(round.outTangent * -1.0f));
  // The sides that do not end there are as straight as they were.
  EXPECT_EQ(knot(1).outTangent.norm(), 0.0f);
  EXPECT_EQ(knot(2).inTangent.norm(), 0.0f);

  EXPECT_TRUE(doubleClick({0.2f, 0.2f}));
  EXPECT_EQ(knot(0).outTangent.norm(), 0.0f);
  EXPECT_EQ(knot(0).inTangent.norm(), 0.0f);

  commands->undo();
  expectNear(knot(0).outTangent, round.outTangent);
  commands->undo();
  EXPECT_EQ(shape->interpolation(), Interpolation::Linear);
  EXPECT_FALSE(commands->canUndo());
  EXPECT_FALSE(doubleClick({0.5f, 0.5f})) << "not on a point";
}

TEST_F(PhPathEditLayerTest, TheOtherHandleStaysOppositeAndAsLong) {
  doubleClick({0.2f, 0.2f});
  const PhSplineKnot2f before = knot(0);
  const PhVector2f from(before.position + before.outTangent);
  const PhVector2f to(0.45f, 0.25f);
  drag(from, to);

  const PhSplineKnot2f after = knot(0);
  expectNear(after.position, before.position);
  expectNear(PhVector2f(after.position + after.outTangent), to);
  const auto seen = [](const PhVector2f &tangent) {
    return PhVector2f(tangent.x() * 400.0f, tangent.y() * 200.0f);
  };
  const PhVector2f out = seen(after.outTangent), in = seen(after.inTangent);
  EXPECT_NEAR(turned(out, in) / (out.norm() * in.norm()), 0.0f, 1e-3f);
  EXPECT_LT(out.dot(in), 0.0f);
  EXPECT_NEAR(in.norm(), seen(before.inTangent).norm(), 0.05f);

  // The whole drag is one step.
  commands->undo();
  expectNear(knot(0).outTangent, before.outTangent);
  expectNear(knot(0).inTangent, before.inTangent);
}

TEST_F(PhPathEditLayerTest, AltMovesOneHandleAloneAndItStaysACorner) {
  doubleClick({0.2f, 0.2f});
  const PhSplineKnot2f before = knot(0);
  drag(PhVector2f(before.position + before.outTangent), {0.45f, 0.25f},
       PhModAlt);
  expectNear(knot(0).inTangent, before.inTangent);
  expectNear(PhVector2f(knot(0).position + knot(0).outTangent), {0.45f, 0.25f});

  // Without Alt from then on too.
  drag({0.45f, 0.25f}, {0.4f, 0.1f});
  expectNear(knot(0).inTangent, before.inTangent);
}

// What the curve was made by gives way to handles, and no point but the one
// taken changes.
TEST_F(PhPathEditLayerTest, AHandleOfAnyCurveCanBeTaken) {
  for (const auto kind : {Interpolation::CatmullRom, Interpolation::Monotone}) {
    square(kind);
    shape->setVectorShape([&] {
      auto uneven = shape->vectorShape();
      uneven.setPoints(
          {{0.2f, 0.2f}, {0.7f, 0.3f}, {0.9f, 0.9f}, {0.1f, 0.6f}});
      return uneven;
    }());
    const auto before = shape->vectorShape().contour();
    PhSpline2f bezier = shape->vectorShape().outline();
    bezier.toBezier();
    const PhSplineKnot2f was = bezier.knots()[1];
    ASSERT_GT(was.outTangent.norm(), 0.0f);
    click({0.7f, 0.3f}); // only the handles of what is selected are there
    EXPECT_EQ(shape->interpolation(), kind);

    const PhVector2f from(was.position + was.outTangent);
    press(from);
    EXPECT_EQ(shape->interpolation(), kind) << "nothing has moved";
    move(from);
    EXPECT_EQ(shape->interpolation(), Interpolation::Bezier);
    EXPECT_LT(apart(before, shape->vectorShape().contour()), 1e-3f);
    move(PhVector2f(from + PhVector2f(0.0f, 0.1f)));
    release(PhVector2f(from + PhVector2f(0.0f, 0.1f)));
    expectNear(knot(3).outTangent, bezier.knots()[3].outTangent);
    EXPECT_NEAR(knot(1).outTangent.y(), was.outTangent.y() + 0.1f, 1e-3f);
  }
}

TEST_F(PhPathEditLayerTest, OnlySelectedPointsHaveHandles) {
  doubleClick({0.2f, 0.2f});
  const PhVector2f handle(knot(0).position + knot(0).outTangent);
  click({0.8f, 0.8f});
  const PhVectorShape2d before = shape->vectorShape();
  press(handle);
  move({0.5f, 0.1f});
  release({0.5f, 0.1f});
  // Taken by the edge or the inside there instead.
  EXPECT_EQ(shape->vectorShape().knots()[0].inTangent,
            before.knots()[0].inTangent);
}

TEST_F(PhPathEditLayerTest, APointOnACurveLeavesItAsItIs) {
  doubleClick({0.2f, 0.2f});
  const PhVectorShape2d before = shape->vectorShape();
  const PhVector2f at = before.outline().evaluateSegment(0, 0.4f);
  click(at);
  const PhVectorShape2d after = shape->vectorShape();
  ASSERT_EQ(after.pointCount(), 5u);
  expectNear(after.point(1), at, 3e-3f);
  EXPECT_TRUE(after.outline().isSmooth(1));
  // Everywhere on it, at the other times it is there now.
  const float cut = 0.4f;
  for (int i = 0; i <= 20; ++i) {
    const float t = static_cast<float>(i) / 20.0f;
    const PhVector2f was = before.outline().evaluateSegment(0, t);
    const PhVector2f is =
        t < cut ? after.outline().evaluateSegment(0, t / cut)
                : after.outline().evaluateSegment(1, (t - cut) / (1.0f - cut));
    expectNear(is, was, 5e-3f);
  }
  EXPECT_TRUE(editor->hasSelection());
  commands->undo();
  EXPECT_EQ(shape->vectorShape().pointCount(), 4u);
}

TEST_F(PhPathEditLayerTest, APointIsMadeAndDraggedInOneStep) {
  drag({0.2f, 0.5f}, {0.05f, 0.5f});
  ASSERT_EQ(shape->vectorShape().pointCount(), 5u);
  EXPECT_EQ(shape->interpolation(), Interpolation::Linear);
  expectNear(shape->vectorShape().point(4), {0.05f, 0.5f});
  commands->undo();
  EXPECT_EQ(shape->vectorShape().pointCount(), 4u);
  EXPECT_FALSE(commands->canUndo());

  // Undoing took the point that is selected away.
  editor->nudgeSelection(5.0f, 0.0f);
  EXPECT_FALSE(commands->canUndo());
  EXPECT_FALSE(editor->hasSelection());
}

// Two clicks make a point on an edge and leave it as it was made.
TEST_F(PhPathEditLayerTest, ADoubleClickOnAnEdgeOnlyMakesThePoint) {
  EXPECT_TRUE(doubleClick({0.5f, 0.2f}));
  EXPECT_EQ(shape->vectorShape().pointCount(), 5u);
  EXPECT_EQ(shape->interpolation(), Interpolation::Linear);
}

// The curve is where it is drawn, not on the straight way between its points.
TEST_F(PhPathEditLayerTest, TheEdgeOfACurveIsWhereItIsSeen) {
  square(Interpolation::CatmullRom);
  const PhVector2f on = shape->vectorShape().outline().evaluateSegment(0, 0.5f);
  ASSERT_GT(PhVector2f(inView(on) - inView({0.5f, 0.2f})).norm(), 9.0f);
  click({0.5f, 0.2f}); // inside, so this selects
  EXPECT_EQ(shape->vectorShape().pointCount(), 4u);
  click(on);
  EXPECT_EQ(shape->vectorShape().pointCount(), 5u);
}

TEST_F(PhPathEditLayerTest, TheEndsOfAnOpenPathHaveOneHandle) {
  PhVectorShape2d open;
  open.setClosed(false);
  open.setPoints({{0.2f, 0.2f}, {0.5f, 0.8f}, {0.8f, 0.2f}});
  open.setInterpolation(Interpolation::Bezier);
  shape->setVectorShape(open);
  click({0.2f, 0.2f});
  const PhSplineKnot2f first = knot(0);
  ASSERT_GT(first.inTangent.norm(), 0.0f);
  EXPECT_FALSE(press(PhVector2f(first.position + first.inTangent)));
  click({0.2f, 0.2f});
  EXPECT_TRUE(press(PhVector2f(first.position + first.outTangent)));
}

// A point dragged out of the layer takes it along, and the points are still
// where they are seen.
TEST_F(PhPathEditLayerTest, TheLayerGoesAlongWithItsPath) {
  drag({0.8f, 0.8f}, {1.5f, 1.25f});
  expectNear(node->size(), {600.0f, 250.0f}, 0.05f);
  EXPECT_EQ(scene.pickLayer({290.0f, 145.0f}), node); // (1.225, 1.225) before
  const auto at = [&](int i) {
    const PhMatrix4f m = node->renderMatrix();
    const PhVector2f p = shape->vectorShape().point(i);
    return PhVector2f(m(0, 0) * p.x() + m(0, 3), m(1, 1) * p.y() + m(1, 3));
  };
  expectNear(at(0), {-120.0f, -60.0f}, 0.05f);
  expectNear(at(2), {400.0f, 150.0f}, 0.05f);

  // Taken again there, and back again.
  drag({1.5f, 1.25f}, {0.8f, 0.8f});
  expectNear(at(2), {120.0f, 60.0f}, 0.05f);
  commands->undo();
  commands->undo();
  expectNear(node->size(), {400.0f, 200.0f});
  expectNear(knot(2).position, {0.8f, 0.8f});
  EXPECT_FALSE(commands->canUndo());
}

TEST_F(PhPathEditLayerTest, ALockedLayerIsLeftAlone) {
  node->setLocked(true);
  EXPECT_FALSE(doubleClick({0.2f, 0.2f}));
  EXPECT_EQ(shape->interpolation(), Interpolation::Linear);
}
