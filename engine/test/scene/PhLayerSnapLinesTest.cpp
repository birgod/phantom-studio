#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerSnapLines.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGuideLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhVectorShapeEditLayerComponent.hpp>
#include <scene/composite/components/PhVectorShapeLayerComponent.hpp>

#include <algorithm>
#include <memory>

#include <gtest/gtest.h>

// The lines a 2D drag can land on. This is the whole of what snapping consumes
// -- the drag itself only picks the nearest one -- so it is the layer worth
// pinning down.
namespace {

bool hasLine(const std::vector<float> &lines, float value) {
  return std::any_of(lines.begin(), lines.end(), [value](float line) {
    return std::abs(line - value) < 0.01f;
  });
}

// A 1920x1080 canvas centred on the origin.
PhLayer *makeCanvas(PhSceneComposite &scene, const char *name = "Canvas") {
  auto *node = scene.getRootLayer()->addChild(std::make_unique<PhLayer>(name));
  node->setSize({1920.0f, 1080.0f});
  node->addComponent(std::make_shared<PhCanvasLayerComponent>());
  return node;
}

// A drawable layer: a node inside `parent` with a renderer on it.
PhLayer *makeLayer(PhLayer *parent, const char *name, PhVector2f position,
                   PhVector2f size) {
  auto *node = parent->addChild(std::make_unique<PhLayer>(name));
  node->setPosition(position);
  node->setSize(size);
  node->addComponent(std::make_shared<PhRendererLayerComponent>());
  return node;
}

} // namespace

// A surface is what content sits inside, so its boundary counts; its middle is
// what content centres on, so that counts too.
TEST(PhLayerSnapLinesTest, ACanvasOffersItsEdgesAndItsCentre) {
  PhSceneComposite scene;
  makeCanvas(scene);

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectLayerSnapLines(scene, {}, xs, ys);

  EXPECT_TRUE(hasLine(xs, -960.0f));
  EXPECT_TRUE(hasLine(xs, 0.0f)) << "the canvas centre";
  EXPECT_TRUE(hasLine(xs, 960.0f));
  EXPECT_TRUE(hasLine(ys, -540.0f));
  EXPECT_TRUE(hasLine(ys, 0.0f));
  EXPECT_TRUE(hasLine(ys, 540.0f));
}

// A layer's edges are wherever its content happens to end, but its middle is a
// thing to line another layer up with.
TEST(PhLayerSnapLinesTest, ALayerOffersItsCentreOnly) {
  PhSceneComposite scene;
  auto *canvas = makeCanvas(scene);
  makeLayer(canvas, "Logo", {300.0f, 100.0f}, {200.0f, 100.0f});

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectLayerSnapLines(scene, {}, xs, ys);

  EXPECT_TRUE(hasLine(xs, 300.0f)) << "the layer centre";
  EXPECT_TRUE(hasLine(ys, 100.0f));
  EXPECT_FALSE(hasLine(xs, 200.0f)) << "a layer does not offer its edges";
  EXPECT_FALSE(hasLine(xs, 400.0f));
}

// A node's own lines sit exactly where the node already is: left in, they would
// win every contest by a zero-length move and nothing would ever snap.
TEST(PhLayerSnapLinesTest, TheDraggedNodeOffersNothing) {
  PhSceneComposite scene;
  auto *canvas = makeCanvas(scene);
  auto *dragged =
      makeLayer(canvas, "Dragged", {300.0f, 0.0f}, {200.0f, 100.0f});
  makeLayer(canvas, "Other", {-300.0f, 0.0f}, {200.0f, 100.0f});

  std::vector<float> xs;
  std::vector<float> ys;
  const PhLayer *moving[] = {dragged};
  phCollectLayerSnapLines(scene, moving, xs, ys);

  EXPECT_FALSE(hasLine(xs, 300.0f)) << "its own centre";
  EXPECT_TRUE(hasLine(xs, -300.0f)) << "the other layer still pulls";
  EXPECT_TRUE(hasLine(xs, -960.0f)) << "and so does the canvas it is in";
}

// A selection moves as one: none of it is anything to line the rest up with.
TEST(PhLayerSnapLinesTest, EveryMovingNodeOffersNothing) {
  PhSceneComposite scene;
  auto *canvas = makeCanvas(scene);
  auto *a = makeLayer(canvas, "A", {300.0f, 0.0f}, {200.0f, 100.0f});
  auto *b = makeLayer(canvas, "B", {-300.0f, 0.0f}, {200.0f, 100.0f});
  makeLayer(canvas, "Still", {0.0f, 0.0f}, {200.0f, 100.0f});

  std::vector<float> xs;
  std::vector<float> ys;
  const PhLayer *moving[] = {a, b};
  phCollectLayerSnapLines(scene, moving, xs, ys);

  EXPECT_FALSE(hasLine(xs, 300.0f));
  EXPECT_FALSE(hasLine(xs, -300.0f));
  EXPECT_TRUE(hasLine(xs, 0.0f)) << "what stays still still pulls";
}

// Dragging a canvas moves its layers with it, so their lines travel too and
// there is nothing to catch on.
TEST(PhLayerSnapLinesTest, WhatMovesWithTheDraggedNodeOffersNothingEither) {
  PhSceneComposite scene;
  auto *canvas = makeCanvas(scene);
  makeLayer(canvas, "Child", {300.0f, 0.0f}, {200.0f, 100.0f});
  auto *other = makeCanvas(scene, "Other");
  other->setPosition({4000.0f, 0.0f});

  std::vector<float> xs;
  std::vector<float> ys;
  const PhLayer *moving[] = {canvas};
  phCollectLayerSnapLines(scene, moving, xs, ys);

  EXPECT_FALSE(hasLine(xs, 300.0f)) << "a child of the dragged node";
  EXPECT_TRUE(hasLine(xs, 4000.0f)) << "the other canvas is not moving";
}

// Guides are the third source, and they contribute their whole lattice.
TEST(PhLayerSnapLinesTest, GuidesContributeTheirLattice) {
  PhSceneComposite scene;
  auto *node =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Guide"));
  node->setSize({1200.0f, 600.0f});
  auto guide = std::make_shared<PhGuideLayerComponent>();
  guide->setColumns(2);
  guide->setRows(1);
  node->addComponent(std::move(guide));

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectLayerSnapLines(scene, {}, xs, ys);
  EXPECT_TRUE(hasLine(xs, 0.0f)) << "the seam between the two columns";
  EXPECT_TRUE(hasLine(xs, 600.0f));
}

// Something switched off is not there to line up with, so pulling towards it
// would be pulling towards nothing anyone can see.
TEST(PhLayerSnapLinesTest, HiddenThingsDoNotPull) {
  PhSceneComposite scene;
  auto *canvas = makeCanvas(scene);
  auto *layer = makeLayer(canvas, "Hidden", {300.0f, 0.0f}, {200.0f, 100.0f});
  layer->setActive(false);

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectLayerSnapLines(scene, {}, xs, ys);
  EXPECT_FALSE(hasLine(xs, 300.0f));
}

// One switch for the whole 2D editor. Read here rather than at each drag, so a
// drag cannot forget it.
TEST(PhLayerSnapLinesTest, SwitchingSnappingOffLeavesNothingToLandOn) {
  PhSceneComposite scene;
  auto *canvas = makeCanvas(scene);
  makeLayer(canvas, "Logo", {300.0f, 100.0f}, {200.0f, 100.0f});
  scene.setSnapEnabled(false);

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectLayerSnapLines(scene, {}, xs, ys);
  EXPECT_TRUE(xs.empty());
  EXPECT_TRUE(ys.empty());

  // And back on again: the switch is state, not a one-way door.
  scene.setSnapEnabled(true);
  phCollectLayerSnapLines(scene, {}, xs, ys);
  EXPECT_FALSE(xs.empty());
}

// The lines are only half the feature: something has to actually land on them.
// This drives a real drag of a shape's key point through the editor overlay,
// which is the path the person uses.
namespace {

// Viewport pixels for a world point, with the view untransformed (zoom 1, no
// pan): the inverse of PhSceneComposite::viewportToWorld.
PhVector2f worldToViewport(const PhSceneComposite &scene, PhVector2f world) {
  return {world.x() + static_cast<float>(scene.getViewportWidth()) * 0.5f,
          static_cast<float>(scene.getViewportHeight()) * 0.5f - world.y()};
}

} // namespace

TEST(PhLayerSnapLinesTest, AShapeKeyPointLandsOnTheCanvasEdge) {
  PhSceneComposite scene;
  scene.setViewportSize(1000, 1000);
  scene.setViewZoom(1.0f);
  scene.setViewOffset(0.0f, 0.0f);

  // World edges at +-250.
  auto *canvas = scene.getRootLayer()->createChild("Canvas");
  canvas->setSize({500.0f, 500.0f});
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());

  // World corners at +-200.
  auto *node = canvas->createChild("Shape");
  node->setSize({400.0f, 400.0f});
  auto shape = std::make_shared<PhVectorShapeLayerComponent>();
  auto *shapeRaw = shape.get();
  node->addComponent(std::move(shape));
  {
    PhVectorShape2d outline = shapeRaw->getVectorShape();
    outline.setPoint(0, {0.0f, 0.0f}); // the node's bottom-left corner
    shapeRaw->setVectorShape(outline);
  }

  auto editor = std::make_shared<PhVectorShapeEditLayerComponent>();
  auto *editorRaw = editor.get();
  node->addComponent(std::move(editor));

  // Grab that corner and drop it 5 world units short of the canvas corner.
  const PhVector2f grab = worldToViewport(scene, {-200.0f, -200.0f});
  const PhVector2f drop = worldToViewport(scene, {-245.0f, -245.0f});
  editorRaw->onEvent(
      PhMouseButtonEvent{.button = PhMouseButtonEvent::Button::Left,
                         .action = PhMouseButtonEvent::Action::Press,
                         .x = grab.x(),
                         .y = grab.y(),
                         .modifiers = 0});
  editorRaw->onEvent(PhMouseMoveEvent{
      .x = drop.x(), .y = drop.y(), .dx = 0.0f, .dy = 0.0f, .modifiers = 0});

  // Local [0,1] on a 400-wide node centred in a 500-wide canvas: the canvas
  // edge sits at -0.125.
  const PhVector2f landed = shapeRaw->vectorShape().point(0);
  EXPECT_NEAR(landed.x(), -0.125f, 1e-4f) << "pulled onto the canvas edge";
  EXPECT_NEAR(landed.y(), -0.125f, 1e-4f);
}

// Alt is the per-drag escape hatch, the same as it is for warp points.
TEST(PhLayerSnapLinesTest, AltLeavesTheShapeKeyPointWhereItWasDropped) {
  PhSceneComposite scene;
  scene.setViewportSize(1000, 1000);
  scene.setViewZoom(1.0f);
  scene.setViewOffset(0.0f, 0.0f);

  auto *canvas =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  canvas->setSize({500.0f, 500.0f});
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());

  auto *node = canvas->addChild(std::make_unique<PhLayer>("Shape"));
  node->setSize({400.0f, 400.0f});
  auto shape = std::make_shared<PhVectorShapeLayerComponent>();
  auto *shapeRaw = shape.get();
  node->addComponent(std::move(shape));
  {
    PhVectorShape2d outline = shapeRaw->getVectorShape();
    outline.setPoint(0, {0.0f, 0.0f});
    shapeRaw->setVectorShape(outline);
  }
  auto editor = std::make_shared<PhVectorShapeEditLayerComponent>();
  auto *editorRaw = editor.get();
  node->addComponent(std::move(editor));

  const PhVector2f grab = worldToViewport(scene, {-200.0f, -200.0f});
  const PhVector2f drop = worldToViewport(scene, {-245.0f, -245.0f});
  editorRaw->onEvent(
      PhMouseButtonEvent{.button = PhMouseButtonEvent::Button::Left,
                         .action = PhMouseButtonEvent::Action::Press,
                         .x = grab.x(),
                         .y = grab.y(),
                         .modifiers = 0});
  editorRaw->onEvent(PhMouseMoveEvent{.x = drop.x(),
                                      .y = drop.y(),
                                      .dx = 0.0f,
                                      .dy = 0.0f,
                                      .modifiers = PhModAlt});

  const PhVector2f landed = shapeRaw->vectorShape().point(0);
  EXPECT_NEAR(landed.x(), -0.1125f, 1e-4f) << "exactly where it was dropped";
  EXPECT_NEAR(landed.y(), -0.1125f, 1e-4f);
}
