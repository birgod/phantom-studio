#include "reflection/PhTypeRegistry.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhVectorCanvas2d.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapeModifierLayerComponents.hpp"
#include "scene/composite/components/PhShapePartLayerComponents.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

// What changes the outline of a Shape, and what draws it again.
namespace {

using Kind = PhShapeLayerComponent::Kind;
using Operation = PhShapeMergeLayerComponent::Operation;

constexpr float kPi = std::numbers::pi_v<float>;

template <typename Component> std::shared_ptr<Component> add(PhLayer &layer) {
  auto made = std::make_shared<Component>();
  layer.addComponent(made);
  return made;
}

// What a mesh covers, in pixels of a layer of that size.
float covered(const PhShape2d *of, const PhVector2f &size) {
  if (!of)
    return 0.0f;
  const size_t stride = of->floatsPerVertex();
  const auto at = [&](size_t i) {
    const size_t v = of->indices[i] * stride;
    return PhVector2f(of->vertices[v] * size.x(),
                      of->vertices[v + 1] * size.y());
  };
  float sum = 0.0f;
  for (size_t i = 0; i + 2 < of->indices.size(); i += 3) {
    const PhVector2f a = at(i), u(at(i + 1) - a), v(at(i + 2) - a);
    sum += std::abs(u.x() * v.y() - u.y() * v.x()) * 0.5f;
  }
  return sum;
}

// A layer with a shape on it: a rectangle of 200 by 100 pixels.
struct Shape {
  std::unique_ptr<PhLayer> own;
  PhLayer *layer;
  std::shared_ptr<PhShapeLayerComponent> shape;

  explicit Shape(const PhVector2f &size = {200.0f, 100.0f},
                 PhLayer *under = nullptr) {
    if (!under)
      own = std::make_unique<PhLayer>("Shape");
    layer = under ? under->createChild("Shape") : own.get();
    layer->setSize(size);
    shape = add<PhShapeLayerComponent>(*layer);
  }
  float area() {
    shape->onUpdateContent();
    return covered(shape->shape(), layer->size());
  }
};

} // namespace

TEST(PhShapeModifiersTest, AreDoneInTheirOrderInPixels) {
  Shape one;
  EXPECT_NEAR(one.area(), 20000.0f, 1.0f);
  auto offset = add<PhShapeOffsetLayerComponent>(*one.layer);
  offset->setAmount(10.0f);
  EXPECT_NEAR(one.area(), 220.0f * 120.0f, 1.0f);
  auto round = add<PhShapeRoundLayerComponent>(*one.layer);
  round->setRadius(20.0f);
  EXPECT_NEAR(one.area(), 220.0f * 120.0f - (4.0f - kPi) * 400.0f, 2.0f);
  // As many pixels where the layer is larger.
  one.layer->setSize({400.0f, 100.0f});
  EXPECT_NEAR(one.area(), 420.0f * 120.0f - (4.0f - kPi) * 400.0f, 2.0f);
  // The other way round the corners are of the smaller one.
  Shape other;
  add<PhShapeRoundLayerComponent>(*other.layer)->setRadius(20.0f);
  auto after = add<PhShapeOffsetLayerComponent>(*other.layer);
  after->setAmount(10.0f);
  EXPECT_NEAR(other.area(), 220.0f * 120.0f - (4.0f - kPi) * 900.0f, 2.0f);
  // One that is off, or gone, does nothing.
  after->setEnabled(false);
  EXPECT_NEAR(other.area(), 20000.0f - (4.0f - kPi) * 400.0f, 2.0f);
  offset->setEnabled(false);
  round->setEnabled(false);
  EXPECT_NEAR(one.area(), 40000.0f, 1.0f);
}

TEST(PhShapeModifiersTest, OnlyWhatChangedIsMadeAgain) {
  Shape one;
  auto offset = add<PhShapeOffsetLayerComponent>(*one.layer);
  const uint64_t first = one.shape->bringUpToDate();
  EXPECT_EQ(one.shape->bringUpToDate(), first);
  one.shape->setFillColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  offset->setAmount(offset->amount());
  offset->setAmount(std::numeric_limits<float>::quiet_NaN());
  EXPECT_EQ(one.shape->bringUpToDate(), first);
  offset->setAmount(11.0f);
  EXPECT_NE(one.shape->bringUpToDate(), first);
}

TEST(PhShapeModifiersTest, IsDrawnAsAMeshOnceItIsStill) {
  Shape one;
  auto trim = add<PhShapeTrimLayerComponent>(*one.layer);
  for (int i = 0; i < 100; ++i)
    one.shape->onUpdateContent();
  EXPECT_FALSE(one.shape->isPaths());
  trim->setEnd(0.5f);
  one.shape->onUpdateContent();
  EXPECT_TRUE(one.shape->isPaths());
  // Copies that move do not change what is drawn.
  auto repeater = add<PhShapeRepeaterLayerComponent>(*one.layer);
  for (int i = 0; i < 100; ++i) {
    repeater->setOffset(static_cast<float>(i));
    one.shape->onUpdateContent();
  }
  EXPECT_FALSE(one.shape->isPaths());
}

TEST(PhShapeModifiersTest, ATrimLeavesAPartForItsLines) {
  Shape one;
  one.shape->setLineWidth(2.0f);
  auto trim = add<PhShapeTrimLayerComponent>(*one.layer);
  const auto line = [&] {
    one.shape->onUpdateContent();
    const auto overlays = one.shape->overlays();
    return overlays.empty() ? 0.0f
                            : covered(overlays[0].shape, one.layer->size());
  };
  const float whole = line();
  EXPECT_NEAR(whole, 1200.0f, 5.0f);
  trim->setEnd(0.5f);
  EXPECT_NEAR(line(), whole * 0.5f, 5.0f);
  // Either of them first.
  trim->setStart(0.75f);
  EXPECT_NEAR(line(), whole * 0.25f, 5.0f);
  trim->setOffset(0.3f);
  EXPECT_NEAR(line(), whole * 0.25f, 5.0f);
  trim->setEnd(0.75f);
  EXPECT_EQ(line(), 0.0f);
}

TEST(PhShapeModifiersTest, AWiggleGoesOnWithTheScene) {
  PhSceneComposite scene;
  PhLayer *layer = scene.rootLayer()->createChild("Shape");
  layer->setSize({200.0f, 100.0f});
  auto shape = add<PhShapeLayerComponent>(*layer);
  auto wiggle = add<PhShapeWiggleLayerComponent>(*layer);
  scene.load();
  double now = 0.0;
  const auto step = [&] {
    scene.advanceContent(now += 0.1);
    return shape->bringUpToDate();
  };
  step();
  EXPECT_TRUE(wiggle->hasLiveContent());
  const uint64_t before = step();
  EXPECT_EQ(shape->bringUpToDate(), before) << "one moment is one shape";
  const uint64_t after = step();
  EXPECT_NE(after, before);
  // Stopped, it stays where it is, and goes on from there.
  wiggle->setSpeed(0.0f);
  EXPECT_FALSE(wiggle->hasLiveContent());
  EXPECT_EQ(step(), after);
  EXPECT_EQ(step(), after);
  wiggle->setPhase(0.5f);
  EXPECT_NE(step(), after);
}

TEST(PhShapeModifiersTest, AWiggleStartsOverTheSame) {
  PhSceneComposite scene;
  PhLayer *layer = scene.rootLayer()->createChild("Shape");
  layer->setSize({200.0f, 100.0f});
  auto shape = add<PhShapeLayerComponent>(*layer);
  auto wiggle = add<PhShapeWiggleLayerComponent>(*layer);
  scene.load();
  scene.advanceContent(0.1);
  wiggle->onRewind();
  shape->bringUpToDate();
  const auto first = shape->insides().points;
  for (int i = 2; i < 7; ++i)
    scene.advanceContent(i * 0.1);
  EXPECT_NE(shape->insides().points, first);
  wiggle->onRewind();
  shape->bringUpToDate();
  EXPECT_EQ(shape->insides().points, first);
}

TEST(PhShapeModifiersTest, CopiesAreAStepFurtherEach) {
  Shape one;
  one.shape->onUpdateContent();
  EXPECT_TRUE(one.shape->copies().empty());
  auto repeater = add<PhShapeRepeaterLayerComponent>(*one.layer);
  repeater->setMove({50.0f, 10.0f});
  repeater->setEndOpacity(0.0f);
  one.shape->onUpdateContent();
  auto copies = one.shape->copies();
  ASSERT_EQ(copies.size(), 3u);
  EXPECT_EQ(copies[0].places, PhVectorTransforms::kIdentity);
  // In the layer's (0, 0)-(1, 1).
  EXPECT_NEAR(copies[2].places[4], 0.5f, 1e-5f);
  EXPECT_NEAR(copies[2].places[5], 0.2f, 1e-5f);
  EXPECT_FLOAT_EQ(copies[1].opacity, 0.5f);
  EXPECT_FLOAT_EQ(copies[2].opacity, 0.0f);
  repeater->setUnder(true);
  repeater->setOffset(1.0f);
  one.shape->onUpdateContent();
  copies = one.shape->copies();
  EXPECT_NEAR(copies[0].places[4], 0.75f, 1e-5f);
  EXPECT_FLOAT_EQ(copies[0].opacity, 0.0f);
  EXPECT_FLOAT_EQ(copies[2].opacity, 1.0f);
}

TEST(PhShapeModifiersTest, ACopyIsFoundWhereItIs) {
  PhSceneComposite scene;
  Shape one({200.0f, 100.0f}, scene.rootLayer());
  auto repeater = add<PhShapeRepeaterLayerComponent>(*one.layer);
  repeater->setMove({300.0f, 0.0f});
  one.shape->onUpdateContent();
  EXPECT_EQ(scene.pickLayer({0.0f, 0.0f}), one.layer);
  EXPECT_EQ(scene.pickLayer({650.0f, 40.0f}), one.layer);
  EXPECT_EQ(scene.pickLayer({150.0f, 0.0f}), nullptr); // between them
  EXPECT_EQ(scene.pickLayersInRect({590.0f, 10.0f}, {610.0f, 20.0f}).size(),
            1u);
  EXPECT_TRUE(scene.pickLayersInRect({140.0f, 10.0f}, {160.0f, 20.0f}).empty());
  // What nobody sees is not there.
  repeater->setEndOpacity(0.0f);
  one.shape->onUpdateContent();
  EXPECT_EQ(scene.pickLayer({650.0f, 40.0f}), nullptr);
  EXPECT_EQ(scene.pickLayer({350.0f, 40.0f}), one.layer);
}

TEST(PhShapeModifiersTest, CopiesTurnInPixelsAboutTheAnchor) {
  Shape one;
  auto repeater = add<PhShapeRepeaterLayerComponent>(*one.layer);
  repeater->setCopies(2);
  repeater->setMove({0.0f, 0.0f});
  repeater->setRotation(90.0f);
  repeater->setScale({0.5f, 0.5f});
  one.shape->onUpdateContent();
  const auto copies = one.shape->copies();
  ASSERT_EQ(copies.size(), 2u);
  // The right end of a wide layer goes to above its middle: half as far.
  const PhVector2f to =
      PhVectorTransforms::moved(copies[1].places, {1.0f, 0.5f});
  EXPECT_NEAR(to.x(), 0.5f, 1e-5f);
  EXPECT_NEAR(to.y(), 1.0f, 1e-5f);
}

TEST(PhShapeModifiersTest, ASecondRepeaterMakesAGrid) {
  Shape one;
  one.shape->setLineWidth(2.0f);
  add<PhShapeRepeaterLayerComponent>(*one.layer)->setCopies(4);
  auto rows = add<PhShapeRepeaterLayerComponent>(*one.layer);
  rows->setMove({0.0f, 100.0f});
  one.shape->onUpdateContent();
  EXPECT_EQ(one.shape->copies().size(), 12u);
  PhVectorCanvas2d canvas(400, 400);
  one.shape->drawPaths(canvas, {200.0f, 0.0f, 0.0f, 100.0f, 0.0f, 0.0f}, {});
  EXPECT_EQ(canvas.pass(0).ops.size(), 24u) << "a fill and a line each";
  // Not more than anybody could draw.
  rows->setCopies(100000);
  EXPECT_EQ(rows->copies(), PhShapeRepeaterLayerComponent::kMostCopies);
  add<PhShapeRepeaterLayerComponent>(*one.layer)->setCopies(1000);
  one.shape->onUpdateContent();
  EXPECT_LE(one.shape->copies().size(), 10000u);
}

// ── Merged ───────────────────────────────────────────────────────────────────

TEST(PhShapeModifiersTest, CutsOutTheShapesUnderIt) {
  Shape one;
  Shape hole({50.0f, 50.0f}, one.layer);
  EXPECT_NEAR(one.area(), 20000.0f, 1.0f);
  EXPECT_NEAR(hole.area(), 2500.0f, 1.0f);
  auto merge = add<PhShapeMergeLayerComponent>(*one.layer);
  EXPECT_NEAR(one.area(), 17500.0f, 1.0f);
  EXPECT_EQ(hole.area(), 0.0f) << "it is not drawn as well";
  EXPECT_TRUE(hole.shape->overlays().empty());
  // Half of it is out at the right end.
  hole.layer->setPosition({100.0f, 0.0f});
  EXPECT_NEAR(one.area(), 18750.0f, 1.0f);
  merge->setOperation(Operation::Union);
  EXPECT_NEAR(one.area(), 21250.0f, 1.0f);
  merge->setOperation(Operation::Intersect);
  EXPECT_NEAR(one.area(), 1250.0f, 1.0f);
  merge->setOperation(Operation::Exclude);
  EXPECT_NEAR(one.area(), 20000.0f, 1.0f);
  merge->setShowsParts(true);
  EXPECT_NEAR(hole.area(), 2500.0f, 1.0f);
  merge->setShowsParts(false);
  merge->setEnabled(false);
  EXPECT_NEAR(hole.area(), 2500.0f, 1.0f);
  EXPECT_NEAR(one.area(), 20000.0f, 1.0f);
}

TEST(PhShapeModifiersTest, TakesThemAsTheirLayersPlaceThem) {
  Shape one;
  PhLayer *group = one.layer->createChild("Group");
  Shape hole({50.0f, 50.0f}, group);
  one.layer->setPivot({0.0f, 0.0f});
  hole.layer->setPivot({0.0f, 0.0f});
  hole.layer->setScale({2.0f, 1.0f});
  // Up from the corner and to the left of it, but for what a layer moves it by.
  hole.layer->setRotation(90.0f);
  group->setPosition({50.0f, 0.0f});
  add<PhShapeMergeLayerComponent>(*one.layer);
  EXPECT_NEAR(one.area(), 20000.0f - 50.0f * 100.0f, 1.0f);
  one.shape->onUpdateContent();
  const PhVectorPath left = one.shape->insides();
  const auto bounds = left.bounds(PhVectorTransforms::kIdentity);
  ASSERT_TRUE(bounds);
  EXPECT_NEAR(bounds->least.x(), 50.0f, 1e-2f);
  // One that is not shown is not there.
  hole.layer->setActive(false);
  EXPECT_NEAR(one.area(), 20000.0f, 1.0f);
}

TEST(PhShapeModifiersTest, TakesThemAsTheirModifiersMakeThem) {
  Shape one;
  Shape hole({10.0f, 10.0f}, one.layer);
  add<PhShapeMergeLayerComponent>(*one.layer);
  auto repeater = add<PhShapeRepeaterLayerComponent>(*hole.layer);
  repeater->setMove({20.0f, 0.0f});
  EXPECT_NEAR(one.area(), 20000.0f - 300.0f, 1.0f);
  // In the step it changes in, before it is updated itself.
  repeater->setCopies(4);
  EXPECT_NEAR(one.area(), 20000.0f - 400.0f, 1.0f);
  add<PhShapeOffsetLayerComponent>(*hole.layer)->setAmount(1.0f);
  EXPECT_NEAR(one.area(), 20000.0f - 4.0f * 144.0f, 1.0f);
  // One of its own.
  Shape core({4.0f, 4.0f}, hole.layer);
  auto inner = add<PhShapeMergeLayerComponent>(*hole.layer);
  EXPECT_NEAR(one.area(), 20000.0f - 4.0f * (144.0f - 16.0f), 1.0f);
  EXPECT_EQ(core.area(), 0.0f);
  inner->setEnabled(false);
  EXPECT_NEAR(core.area(), 16.0f, 0.1f) << "one above that does not reach it";
}

TEST(PhShapeModifiersTest, WithoutAnyItKeepsItsCurves) {
  Shape one;
  one.shape->setKind(Kind::Ellipse);
  auto merge = add<PhShapeMergeLayerComponent>(*one.layer);
  EXPECT_NEAR(one.area(), kPi * 5000.0f, 5.0f);
  EXPECT_EQ(merge->status().severity, PhSeverity::Info);
  const PhVectorPath inside = one.shape->insides();
  EXPECT_GT(std::ranges::count(inside.steps, PhVectorPath::Step::Cubic), 0);
}

TEST(PhShapeModifiersTest, AreKeptInAFileInTheirOrder) {
  Shape one;
  add<PhShapeRepeaterLayerComponent>(*one.layer)->setMove({3.0f, 4.0f});
  add<PhShapeTrimLayerComponent>(*one.layer)->setOffset(0.25f);
  auto merge = add<PhShapeMergeLayerComponent>(*one.layer);
  merge->setOperation(Operation::Exclude);
  auto wiggle = add<PhShapeWiggleLayerComponent>(*one.layer);
  wiggle->setSmooth(false);
  wiggle->setSeed(7);
  add<PhShapeRoundLayerComponent>(*one.layer)->setRadius(3.0f);
  add<PhShapeOffsetLayerComponent>(*one.layer)
      ->setJoin(PhShapeOffsetLayerComponent::Join::Round);
  const PhArchive saved =
      PhSceneNodeArchive::saveNode(*one.layer, PhSceneNodeArchive::resolver());
  const auto node = PhSceneNodeArchive::instantiateNode(
      saved, [] { return std::make_unique<PhLayer>(); });
  ASSERT_NE(node, nullptr);
  const auto &layer = static_cast<const PhLayer &>(*node);
  const auto all = layer.getComponents<PhShapeModifierLayerComponent>();
  ASSERT_EQ(all.size(), 6u);
  const auto *repeater =
      dynamic_cast<const PhShapeRepeaterLayerComponent *>(all[0]);
  ASSERT_NE(repeater, nullptr);
  EXPECT_EQ(repeater->move(), PhVector2f(3.0f, 4.0f));
  const auto *trim = dynamic_cast<const PhShapeTrimLayerComponent *>(all[1]);
  ASSERT_NE(trim, nullptr);
  EXPECT_FLOAT_EQ(trim->offset(), 0.25f);
  const auto *merged = dynamic_cast<const PhShapeMergeLayerComponent *>(all[2]);
  ASSERT_NE(merged, nullptr);
  EXPECT_EQ(merged->operation(), Operation::Exclude);
  const auto *restless =
      dynamic_cast<const PhShapeWiggleLayerComponent *>(all[3]);
  ASSERT_NE(restless, nullptr);
  EXPECT_FALSE(restless->smooth());
  EXPECT_EQ(restless->seed(), 7);
  const auto *offset =
      dynamic_cast<const PhShapeOffsetLayerComponent *>(all[5]);
  ASSERT_NE(offset, nullptr);
  EXPECT_EQ(offset->join(), PhShapeOffsetLayerComponent::Join::Round);
}

TEST(PhShapeModifiersTest, AreForALayerWithAShape) {
  for (const char *name :
       {"ShapeTrimLayerComponent", "ShapeRoundLayerComponent",
        "ShapeOffsetLayerComponent", "ShapeWiggleLayerComponent",
        "ShapeRepeaterLayerComponent", "ShapeMergeLayerComponent"}) {
    auto *type = PhTypeRegistry::findType(name);
    ASSERT_NE(type, nullptr) << name;
    PhLayer empty("Empty");
    EXPECT_EQ(
        phComponentMissingRequirement(type, phPresentComponentTypes(empty)),
        "ShapeLayerComponent");
    Shape one;
    EXPECT_NE(one.layer->createComponent<>(name), nullptr) << name;
  }
}