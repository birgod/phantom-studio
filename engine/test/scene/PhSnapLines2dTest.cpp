#include <PhCanvasComponent2d.hpp>
#include <PhGuideComponent2d.hpp>
#include <PhNode2d.hpp>
#include <PhOutputComponent2d.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhScene2d.hpp>
#include <PhSnapLines2d.hpp>
#include <PhVectorShapeComponent2d.hpp>
#include <PhVectorShapeEditComponent2d.hpp>
#include <algorithm>
#include <gtest/gtest.h>
#include <memory>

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
PhNode2d *makeCanvas(PhScene2d &scene, const char *name = "Canvas") {
  auto *node = new PhNode2d(name);
  scene.getRootNode()->addChild(node);
  node->setSize({1920.0f, 1080.0f});
  node->addComponent(std::make_shared<PhCanvasComponent2d>());
  return node;
}

// A drawable layer: a node inside `parent` with a renderer on it.
PhNode2d *makeLayer(PhNode2d *parent, const char *name, PhVector2f position,
                    PhVector2f size) {
  auto *node = new PhNode2d(name);
  parent->addChild(node);
  node->setPosition(position);
  node->setSize(size);
  node->addComponent(std::make_shared<PhRendererComponent2d>());
  return node;
}

} // namespace

// A surface is what content sits inside, so its boundary counts; its middle is
// what content centres on, so that counts too.
TEST(PhSnapLines2dTest, ACanvasOffersItsEdgesAndItsCentre) {
  PhScene2d scene;
  makeCanvas(scene);

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectSnapLines2d(scene, nullptr, xs, ys);

  EXPECT_TRUE(hasLine(xs, -960.0f));
  EXPECT_TRUE(hasLine(xs, 0.0f)) << "the canvas centre";
  EXPECT_TRUE(hasLine(xs, 960.0f));
  EXPECT_TRUE(hasLine(ys, -540.0f));
  EXPECT_TRUE(hasLine(ys, 0.0f));
  EXPECT_TRUE(hasLine(ys, 540.0f));
}

// An output is a canvas, so it needs no case of its own -- and it is the one
// people line things up against most, since it is the machine's frame.
TEST(PhSnapLines2dTest, AnOutputOffersTheSameLinesACanvasDoes) {
  PhScene2d scene;
  auto *node = new PhNode2d("Projector L");
  scene.getRootNode()->addChild(node);
  node->setPosition({2000.0f, 0.0f});
  node->setSize({1280.0f, 800.0f});
  node->addComponent(std::make_shared<PhOutputComponent2d>());

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectSnapLines2d(scene, nullptr, xs, ys);

  EXPECT_TRUE(hasLine(xs, 2000.0f)) << "the output centre";
  EXPECT_TRUE(hasLine(xs, 1360.0f));
  EXPECT_TRUE(hasLine(xs, 2640.0f));
  EXPECT_TRUE(hasLine(ys, 0.0f));
}

// A layer's edges are wherever its content happens to end, but its middle is a
// thing to line another layer up with.
TEST(PhSnapLines2dTest, ALayerOffersItsCentreOnly) {
  PhScene2d scene;
  auto *canvas = makeCanvas(scene);
  makeLayer(canvas, "Logo", {300.0f, 100.0f}, {200.0f, 100.0f});

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectSnapLines2d(scene, nullptr, xs, ys);

  EXPECT_TRUE(hasLine(xs, 300.0f)) << "the layer centre";
  EXPECT_TRUE(hasLine(ys, 100.0f));
  EXPECT_FALSE(hasLine(xs, 200.0f)) << "a layer does not offer its edges";
  EXPECT_FALSE(hasLine(xs, 400.0f));
}

// A node's own lines sit exactly where the node already is: left in, they would
// win every contest by a zero-length move and nothing would ever snap.
TEST(PhSnapLines2dTest, TheDraggedNodeOffersNothing) {
  PhScene2d scene;
  auto *canvas = makeCanvas(scene);
  auto *dragged =
      makeLayer(canvas, "Dragged", {300.0f, 0.0f}, {200.0f, 100.0f});
  makeLayer(canvas, "Other", {-300.0f, 0.0f}, {200.0f, 100.0f});

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectSnapLines2d(scene, dragged, xs, ys);

  EXPECT_FALSE(hasLine(xs, 300.0f)) << "its own centre";
  EXPECT_TRUE(hasLine(xs, -300.0f)) << "the other layer still pulls";
  EXPECT_TRUE(hasLine(xs, -960.0f)) << "and so does the canvas it is in";
}

// Dragging a canvas moves its layers with it, so their lines travel too and
// there is nothing to catch on.
TEST(PhSnapLines2dTest, WhatMovesWithTheDraggedNodeOffersNothingEither) {
  PhScene2d scene;
  auto *canvas = makeCanvas(scene);
  makeLayer(canvas, "Child", {300.0f, 0.0f}, {200.0f, 100.0f});
  auto *other = makeCanvas(scene, "Other");
  other->setPosition({4000.0f, 0.0f});

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectSnapLines2d(scene, canvas, xs, ys);

  EXPECT_FALSE(hasLine(xs, 300.0f)) << "a child of the dragged node";
  EXPECT_TRUE(hasLine(xs, 4000.0f)) << "the other canvas is not moving";
}

// Guides are the third source, and they contribute their whole lattice.
TEST(PhSnapLines2dTest, GuidesContributeTheirLattice) {
  PhScene2d scene;
  auto *node = new PhNode2d("Guide");
  scene.getRootNode()->addChild(node);
  node->setSize({1200.0f, 600.0f});
  auto guide = std::make_shared<PhGuideComponent2d>();
  guide->setColumns(2);
  guide->setRows(1);
  node->addComponent(std::move(guide));

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectSnapLines2d(scene, nullptr, xs, ys);
  EXPECT_TRUE(hasLine(xs, 0.0f)) << "the seam between the two columns";
  EXPECT_TRUE(hasLine(xs, 600.0f));
}

// Something switched off is not there to line up with, so pulling towards it
// would be pulling towards nothing anyone can see.
TEST(PhSnapLines2dTest, HiddenThingsDoNotPull) {
  PhScene2d scene;
  auto *canvas = makeCanvas(scene);
  auto *layer = makeLayer(canvas, "Hidden", {300.0f, 0.0f}, {200.0f, 100.0f});
  layer->setActive(false);

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectSnapLines2d(scene, nullptr, xs, ys);
  EXPECT_FALSE(hasLine(xs, 300.0f));
}

// One switch for the whole 2D editor. Read here rather than at each drag, so a
// drag cannot forget it.
TEST(PhSnapLines2dTest, SwitchingSnappingOffLeavesNothingToLandOn) {
  PhScene2d scene;
  auto *canvas = makeCanvas(scene);
  makeLayer(canvas, "Logo", {300.0f, 100.0f}, {200.0f, 100.0f});
  scene.setSnapEnabled(false);

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectSnapLines2d(scene, nullptr, xs, ys);
  EXPECT_TRUE(xs.empty());
  EXPECT_TRUE(ys.empty());

  // And back on again: the switch is state, not a one-way door.
  scene.setSnapEnabled(true);
  phCollectSnapLines2d(scene, nullptr, xs, ys);
  EXPECT_FALSE(xs.empty());
}

// The lines are only half the feature: something has to actually land on them.
// This drives a real drag of a shape's key point through the editor overlay,
// which is the path the person uses.
namespace {

// Viewport pixels for a world point, with the view untransformed (zoom 1, no
// pan): the inverse of PhScene2d::viewportToWorld.
PhVector2f worldToViewport(const PhScene2d &scene, PhVector2f world) {
  return {world.x() + static_cast<float>(scene.getViewportWidth()) * 0.5f,
          static_cast<float>(scene.getViewportHeight()) * 0.5f - world.y()};
}

} // namespace

TEST(PhSnapLines2dTest, AShapeKeyPointLandsOnTheCanvasEdge) {
  PhScene2d scene;
  scene.setViewportSize(1000, 1000);
  scene.setViewZoom(1.0f);
  scene.setViewOffset(0.0f, 0.0f);

  auto *canvas = new PhNode2d("Canvas"); // world edges at +-250
  scene.getRootNode()->addChild(canvas);
  canvas->setSize({500.0f, 500.0f});
  canvas->addComponent(std::make_shared<PhCanvasComponent2d>());

  auto *node = new PhNode2d("Shape"); // world corners at +-200
  canvas->addChild(node);
  node->setSize({400.0f, 400.0f});
  auto shape = std::make_shared<PhVectorShapeComponent2d>();
  auto *shapeRaw = shape.get();
  node->addComponent(std::move(shape));
  {
    PhVectorShape2d outline = shapeRaw->getVectorShape();
    outline.setPoint(0, {0.0f, 0.0f}); // the node's bottom-left corner
    shapeRaw->setVectorShape(outline);
  }

  auto editor = std::make_shared<PhVectorShapeEditComponent2d>();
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
TEST(PhSnapLines2dTest, AltLeavesTheShapeKeyPointWhereItWasDropped) {
  PhScene2d scene;
  scene.setViewportSize(1000, 1000);
  scene.setViewZoom(1.0f);
  scene.setViewOffset(0.0f, 0.0f);

  auto *canvas = new PhNode2d("Canvas");
  scene.getRootNode()->addChild(canvas);
  canvas->setSize({500.0f, 500.0f});
  canvas->addComponent(std::make_shared<PhCanvasComponent2d>());

  auto *node = new PhNode2d("Shape");
  canvas->addChild(node);
  node->setSize({400.0f, 400.0f});
  auto shape = std::make_shared<PhVectorShapeComponent2d>();
  auto *shapeRaw = shape.get();
  node->addComponent(std::move(shape));
  {
    PhVectorShape2d outline = shapeRaw->getVectorShape();
    outline.setPoint(0, {0.0f, 0.0f});
    shapeRaw->setVectorShape(outline);
  }
  auto editor = std::make_shared<PhVectorShapeEditComponent2d>();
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
