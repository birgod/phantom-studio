#include <event/PhEvent.hpp>
#include <font/PhFontFace.hpp>
#include <font/PhTextLayout.hpp>
#include <media/PhMediaService.hpp>
#include <media/PhMediaSource.hpp>
#include <os/PhCursor.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <render/PhPanelPainter.hpp>
#include <resource/device/PhDeviceResource.hpp>
#include <resource/font/PhFileFontResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/PhObjectPreset.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerComponent.hpp>
#include <scene/composite/PhLayerRenderTarget.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/PhSceneCompositeArchive.hpp>
#include <scene/composite/components/PhCanvasControllerLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhCropEditLayerComponent.hpp>
#include <scene/composite/components/PhMediaPlayerLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTransformGizmoLayerComponent.hpp>
#include <scene/composite/components/PhWarpEditLayerComponent.hpp>
#include <scene/composite/components/PhWarpLayerComponent.hpp>
#include <serialization/PhArchiveFile.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

namespace {

std::string findFont() {
  const char *candidates[] = {
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/share/fonts/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
      "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
      "/System/Library/Fonts/Supplemental/Arial.ttf",
      "/Library/Fonts/Arial.ttf",
      "C:/Windows/Fonts/arial.ttf",
  };
  for (const char *candidate : candidates)
    if (std::filesystem::exists(candidate))
      return candidate;
  return {};
}

struct GizmoFixture {
  PhSceneComposite scene;
  PhLayer *node = nullptr;
  std::shared_ptr<PhTransformGizmoLayerComponent> gizmo;

  GizmoFixture() {
    scene.setViewportSize(1000, 1000);
    scene.setViewZoom(1.0f);
    scene.setViewOffset(0.0f, 0.0f);

    // World origin maps to the viewport center (500, 500).
    node = scene.rootLayer()->createChild("Selected");
    node->setPosition({0.0f, 0.0f});
    node->setSize({100.0f, 100.0f});

    gizmo = std::make_shared<PhTransformGizmoLayerComponent>();
    node->addComponent(gizmo);
  }

  PhCursorShape cursorAt(float x, float y) {
    gizmo->onEvent(PhMouseMoveEvent{.x = x, .y = y, .dx = 0.0f, .dy = 0.0f});
    return gizmo->desiredCursor();
  }
};

class CounterLayerComponent : public PhLayerComponent {
public:
  int loadCount = 0;
  int unloadCount = 0;
  int startCount = 0;
  int stopCount = 0;

protected:
  void onLoad() override { ++loadCount; }
  void onUnload() override { ++unloadCount; }
  void onStart() override { ++startCount; }
  void onStop() override { ++stopCount; }
};

class CountingLayer : public PhLayer {
public:
  inline static int destroyed = 0;

  using PhLayer::PhLayer;
  ~CountingLayer() override { ++destroyed; }
};

class EmptyMediaResource : public PhDeviceResource {
public:
  EmptyMediaResource() {
    setServices(
        {std::make_shared<PhMediaService>([this] { return openSource(); })});
  }
  std::shared_ptr<PhMediaSource> openSource() { return {}; }
};

} // namespace

TEST(PhCanvasControllerLayerComponentTest, TouchpadScrollPansWithoutZooming) {
  PhSceneComposite scene;
  scene.setViewZoom(2.0f);
  scene.setViewOffset(10.0f, -5.0f);
  auto controller = std::make_shared<PhCanvasControllerLayerComponent>();
  scene.rootLayer()->addComponent(controller);

  PhMouseScrollEvent scroll;
  scroll.source = PhMouseScrollEvent::Source::Touchpad;
  scroll.dx = 12.0f;
  scroll.dy = -8.0f;

  EXPECT_TRUE(controller->onEvent(scroll));
  EXPECT_FLOAT_EQ(scene.viewZoom(), 2.0f);
  EXPECT_FLOAT_EQ(scene.viewOffsetX(), 22.0f);
  EXPECT_FLOAT_EQ(scene.viewOffsetY(), -13.0f);
}

TEST(PhCanvasControllerLayerComponentTest, PinchZoomUsesIncrementalScale) {
  PhSceneComposite scene;
  scene.setViewZoom(2.0f);
  scene.setViewOffset(10.0f, -5.0f);
  auto controller = std::make_shared<PhCanvasControllerLayerComponent>();
  scene.rootLayer()->addComponent(controller);

  PhMouseScrollEvent pinch;
  pinch.source = PhMouseScrollEvent::Source::Touchpad;
  pinch.gesture = PhMouseScrollEvent::Gesture::Zoom;
  pinch.dy = std::log(1.25f);

  EXPECT_TRUE(controller->onEvent(pinch));
  EXPECT_NEAR(scene.viewZoom(), 2.5f, 1e-5f);
  EXPECT_NEAR(scene.viewOffsetX(), 12.5f, 1e-5f);
  EXPECT_NEAR(scene.viewOffsetY(), -6.25f, 1e-5f);
}

TEST(PhCanvasControllerLayerComponentTest, MouseWheelStillZooms) {
  PhSceneComposite scene;
  scene.setViewZoom(1.0f);
  auto controller = std::make_shared<PhCanvasControllerLayerComponent>();
  scene.rootLayer()->addComponent(controller);

  PhMouseScrollEvent wheel;
  wheel.dy = 120.0f;

  EXPECT_TRUE(controller->onEvent(wheel));
  EXPECT_FLOAT_EQ(scene.viewZoom(), 1.05f);
}

// The pointer leaves the view for a button drawn over it; what it does there
// still moves the canvas.
TEST(PhCanvasControllerLayerComponentTest, ScrollStillWorksAfterADragReset) {
  PhSceneComposite scene;
  scene.setViewZoom(1.0f);
  scene.setViewOffset(0.0f, 0.0f);
  auto controller = std::make_shared<PhCanvasControllerLayerComponent>();
  scene.rootLayer()->addComponent(controller);

  controller->onEvent(
      PhMouseButtonEvent{.button = PhMouseButtonEvent::Button::Middle,
                         .action = PhMouseButtonEvent::Action::Press,
                         .x = 10.0f,
                         .y = 10.0f});
  controller->resetDrag();
  EXPECT_FALSE(controller->onEvent(PhMouseMoveEvent{90.0f, 10.0f, 0.0f, 0.0f}));
  EXPECT_FLOAT_EQ(scene.viewOffsetX(), 0.0f);

  PhMouseScrollEvent wheel;
  wheel.dy = 120.0f;
  EXPECT_TRUE(controller->onEvent(wheel));
  EXPECT_FLOAT_EQ(scene.viewZoom(), 1.05f);
}

TEST(PhCanvasControllerLayerComponentTest, PanGestureFollowsTheCursor) {
  PhSceneComposite scene;
  scene.setViewZoom(2.0f);
  scene.setViewOffset(10.0f, -5.0f);
  auto controller = std::make_shared<PhCanvasControllerLayerComponent>();
  scene.rootLayer()->addComponent(controller);

  controller->beginGesture();
  controller->panBy(30.0f, 12.0f);
  EXPECT_FLOAT_EQ(scene.viewZoom(), 2.0f);
  EXPECT_FLOAT_EQ(scene.viewOffsetX(), 40.0f);
  EXPECT_FLOAT_EQ(scene.viewOffsetY(), 7.0f);

  // Measured from the gesture's start, not accumulated call over call.
  controller->panBy(-4.0f, 0.0f);
  EXPECT_FLOAT_EQ(scene.viewOffsetX(), 6.0f);
  EXPECT_FLOAT_EQ(scene.viewOffsetY(), -5.0f);
}

TEST(PhCanvasControllerLayerComponentTest, DraggingUpZoomsInAboutTheCentre) {
  PhSceneComposite scene;
  scene.setViewZoom(2.0f);
  scene.setViewOffset(10.0f, -5.0f);
  auto controller = std::make_shared<PhCanvasControllerLayerComponent>();
  scene.rootLayer()->addComponent(controller);

  controller->beginGesture();
  controller->zoomBy(-100.0f);
  const float zoomedIn = scene.viewZoom();
  EXPECT_GT(zoomedIn, 2.0f);
  // The offset is measured from the viewport centre, so it scales with the
  // zoom: the world point at the centre stays there.
  const float ratio = zoomedIn / 2.0f;
  EXPECT_NEAR(scene.viewOffsetX(), 10.0f * ratio, 1e-4f);
  EXPECT_NEAR(scene.viewOffsetY(), -5.0f * ratio, 1e-4f);

  // Equal drags are equal ratios either way, and going back to the press
  // point restores the view exactly.
  controller->zoomBy(100.0f);
  EXPECT_NEAR(scene.viewZoom() * zoomedIn, 4.0f, 1e-4f);
  controller->zoomBy(0.0f);
  EXPECT_FLOAT_EQ(scene.viewZoom(), 2.0f);
  EXPECT_FLOAT_EQ(scene.viewOffsetX(), 10.0f);
  EXPECT_FLOAT_EQ(scene.viewOffsetY(), -5.0f);

  // However far the drag goes, the zoom stays inside the wheel's range.
  controller->zoomBy(-100000.0f);
  EXPECT_FLOAT_EQ(scene.viewZoom(), 32.0f);
}

TEST(PhTransformGizmoLayerComponentTest, ResizeCursorMatchesUnrotatedHandles) {
  GizmoFixture fixture;

  EXPECT_EQ(fixture.cursorAt(450.0f, 550.0f), PhCursorShape::ResizeNESW);
  EXPECT_EQ(fixture.cursorAt(550.0f, 500.0f), PhCursorShape::ResizeH);
}

TEST(PhTransformGizmoLayerComponentTest,
     UnrotatedCornerCursorsIgnoreNodeAspectRatio) {
  GizmoFixture fixture;

  fixture.node->setSize({400.0f, 40.0f});
  EXPECT_EQ(fixture.cursorAt(300.0f, 520.0f), PhCursorShape::ResizeNESW);
  EXPECT_EQ(fixture.cursorAt(700.0f, 520.0f), PhCursorShape::ResizeNWSE);
  EXPECT_EQ(fixture.cursorAt(300.0f, 480.0f), PhCursorShape::ResizeNWSE);
  EXPECT_EQ(fixture.cursorAt(700.0f, 480.0f), PhCursorShape::ResizeNESW);

  fixture.node->setSize({40.0f, 400.0f});
  EXPECT_EQ(fixture.cursorAt(480.0f, 700.0f), PhCursorShape::ResizeNESW);
  EXPECT_EQ(fixture.cursorAt(520.0f, 700.0f), PhCursorShape::ResizeNWSE);
  EXPECT_EQ(fixture.cursorAt(480.0f, 300.0f), PhCursorShape::ResizeNWSE);
  EXPECT_EQ(fixture.cursorAt(520.0f, 300.0f), PhCursorShape::ResizeNESW);
}

TEST(PhTransformGizmoLayerComponentTest, ResizeCursorTracksNodeRotation) {
  GizmoFixture fixture;

  fixture.node->setRotation(45.0f);
  EXPECT_EQ(fixture.cursorAt(500.0f, 570.7107f), PhCursorShape::ResizeV);
  EXPECT_EQ(fixture.cursorAt(535.3553f, 464.6447f), PhCursorShape::ResizeNESW);

  fixture.node->setRotation(90.0f);
  EXPECT_EQ(fixture.cursorAt(550.0f, 550.0f), PhCursorShape::ResizeNWSE);
  EXPECT_EQ(fixture.cursorAt(500.0f, 450.0f), PhCursorShape::ResizeV);
}

TEST(PhTransformGizmoLayerComponentTest, ResizeCursorTracksParentRotation) {
  PhSceneComposite scene;
  scene.setViewportSize(1000, 1000);

  auto parentOwned = std::make_unique<PhLayer>("Parent");
  auto *parent = parentOwned.get();
  parent->setPosition({0.0f, 0.0f});
  parent->setRotation(90.0f);
  scene.rootLayer()->addChild(std::move(parentOwned));

  auto nodeOwned = std::make_unique<PhLayer>("Selected");
  auto *node = nodeOwned.get();
  node->setPosition({0.0f, 0.0f});
  node->setSize({100.0f, 100.0f});
  parent->addChild(std::move(nodeOwned));

  auto gizmo = std::make_shared<PhTransformGizmoLayerComponent>();
  node->addComponent(gizmo);
  gizmo->onEvent(
      PhMouseMoveEvent{.x = 550.0f, .y = 550.0f, .dx = 0.0f, .dy = 0.0f});

  EXPECT_EQ(gizmo->desiredCursor(), PhCursorShape::ResizeNWSE);
}

namespace {

PhMouseButtonEvent leftButton(PhMouseButtonEvent::Action action, float x,
                              float y) {
  return {PhMouseButtonEvent::Button::Left, action, x, y, PhModNone};
}

} // namespace

// The gizmo sits on one node of a selection; pressing any of them drags all.
TEST(PhTransformGizmoLayerComponentTest, ABodyDragMovesTheWholeSelection) {
  GizmoFixture fixture;
  fixture.scene.setSnapEnabled(false);
  auto otherOwned = std::make_unique<PhLayer>("Other");
  auto *other = otherOwned.get();
  other->setPosition({200.0f, 0.0f});
  other->setSize({100.0f, 100.0f});
  fixture.scene.rootLayer()->addChild(std::move(otherOwned));
  auto outsideOwned = std::make_unique<PhLayer>("Outside");
  auto *outside = outsideOwned.get();
  outside->setPosition({-200.0f, 0.0f});
  outside->setSize({100.0f, 100.0f});
  fixture.scene.rootLayer()->addChild(std::move(outsideOwned));
  fixture.gizmo->setSelection({fixture.node->id(), other->id()});

  // A node outside the selection is the editor's to pick, not the gizmo's.
  EXPECT_FALSE(fixture.gizmo->onEvent(
      leftButton(PhMouseButtonEvent::Action::Press, 300.0f, 500.0f)));

  // `other` (world x 200) sits at viewport x 700.
  ASSERT_TRUE(fixture.gizmo->onEvent(
      leftButton(PhMouseButtonEvent::Action::Press, 700.0f, 500.0f)));
  fixture.gizmo->onEvent(
      PhMouseMoveEvent{.x = 750.0f, .y = 470.0f, .dx = 0.0f, .dy = 0.0f});
  EXPECT_NEAR(fixture.node->position().x(), 50.0f, 1e-3f);
  EXPECT_NEAR(fixture.node->position().y(), 30.0f, 1e-3f);
  EXPECT_NEAR(other->position().x(), 250.0f, 1e-3f);
  EXPECT_NEAR(other->position().y(), 30.0f, 1e-3f);
  EXPECT_FLOAT_EQ(outside->position().x(), -200.0f);
}

// A large layer at the back is selected and a small one is drawn over it. A
// drag that starts where the small one is moves the selection -- the press is
// not handed on to pick up the layer in front (a click without a drag still
// does that; the editor decides it on the release).
TEST(PhTransformGizmoLayerComponentTest,
     ADragOverALayerInFrontMovesTheSelection) {
  GizmoFixture fixture;
  fixture.scene.setSnapEnabled(false);
  fixture.node->setSize({400.0f, 400.0f});
  // Last: drawn in front.
  auto *front = fixture.scene.rootLayer()->createChild("Front");
  front->setPosition({100.0f, 0.0f});
  front->setSize({50.0f, 50.0f});
  ASSERT_EQ(fixture.scene.pickLayer({100.0f, 0.0f}), front);

  // `front` (world x 100) sits at viewport x 600.
  EXPECT_EQ(fixture.cursorAt(600.0f, 500.0f), PhCursorShape::Move)
      << "the cursor says a drag here moves the selection";
  ASSERT_TRUE(fixture.gizmo->onEvent(
      leftButton(PhMouseButtonEvent::Action::Press, 600.0f, 500.0f)));
  EXPECT_TRUE(fixture.gizmo->pressedBody());
  fixture.gizmo->onEvent(
      PhMouseMoveEvent{.x = 640.0f, .y = 500.0f, .dx = 0.0f, .dy = 0.0f});
  EXPECT_NEAR(fixture.node->position().x(), 40.0f, 1e-3f);
  EXPECT_FLOAT_EQ(front->position().x(), 100.0f) << "not the one in front";
}

TEST(PhTransformGizmoLayerComponentTest, AChildOfAMovingNodeIsCarriedOnlyOnce) {
  GizmoFixture fixture;
  fixture.scene.setSnapEnabled(false);
  auto childOwned = std::make_unique<PhLayer>("Child");
  auto *child = childOwned.get();
  child->setPosition({10.0f, 0.0f});
  child->setSize({20.0f, 20.0f});
  fixture.node->addChild(std::move(childOwned));
  fixture.gizmo->setSelection({fixture.node->id(), child->id()});

  ASSERT_TRUE(fixture.gizmo->onEvent(
      leftButton(PhMouseButtonEvent::Action::Press, 480.0f, 480.0f)));
  fixture.gizmo->onEvent(
      PhMouseMoveEvent{.x = 520.0f, .y = 480.0f, .dx = 0.0f, .dy = 0.0f});
  EXPECT_NEAR(fixture.node->position().x(), 40.0f, 1e-3f);
  EXPECT_FLOAT_EQ(child->position().x(), 10.0f);
}

namespace {

// The fixture's node (world -50..50 square) and another to its right
// (150..250), selected together: their box is x -50..250, y -50..50.
struct PairFixture : GizmoFixture {
  PhLayer *other = nullptr;

  PairFixture() {
    scene.setSnapEnabled(false);
    other = scene.rootLayer()->addChild(std::make_unique<PhLayer>("Other"));
    other->setPosition({200.0f, 0.0f});
    other->setSize({100.0f, 100.0f});
    gizmo->setSelection({node->id(), other->id()});
  }

  // Viewport = world + (500, 500), y flipped. Not released: with no command
  // server the release puts everything back for the commands to redo.
  void drag(PhVector2f from, PhVector2f to, uint32_t modifiers = PhModNone) {
    ASSERT_TRUE(gizmo->onEvent(PhMouseButtonEvent{
        PhMouseButtonEvent::Button::Left, PhMouseButtonEvent::Action::Press,
        500.0f + from.x(), 500.0f - from.y(), modifiers}));
    gizmo->onEvent(PhMouseMoveEvent{.x = 500.0f + to.x(),
                                    .y = 500.0f - to.y(),
                                    .dx = 0.0f,
                                    .dy = 0.0f,
                                    .modifiers = modifiers});
  }
};

} // namespace

// A selection's handles stand on the box around all of it, and an edge scales
// everyone about the opposite side.
TEST(PhTransformGizmoLayerComponentTest, AnEdgeOfASelectionScalesItAll) {
  PairFixture f;
  f.drag({250.0f, 0.0f}, {550.0f, 0.0f}); // the right edge, twice as far
  EXPECT_NEAR(f.node->position().x(), 50.0f, 1e-3f);
  EXPECT_NEAR(f.other->position().x(), 450.0f, 1e-3f);
  EXPECT_NEAR(f.node->size().x(), 200.0f, 1e-3f);
  EXPECT_NEAR(f.other->size().x(), 200.0f, 1e-3f);
  EXPECT_NEAR(f.node->size().y(), 100.0f, 1e-3f) << "an edge scales one way";
}

TEST(PhTransformGizmoLayerComponentTest, ACornerKeepsTheSelectionsProportions) {
  PairFixture f;
  f.drag({250.0f, 50.0f}, {550.0f, 70.0f});
  EXPECT_NEAR(f.node->size().x(), 200.0f, 1e-3f);
  EXPECT_NEAR(f.node->size().y(), 200.0f, 1e-3f);
  EXPECT_NEAR(f.node->position().y(), 50.0f, 1e-3f);

  PairFixture free;
  free.drag({250.0f, 50.0f}, {550.0f, 70.0f}, PhModShift);
  EXPECT_NEAR(free.node->size().y(), 120.0f, 1e-3f) << "Shift: free";
}

// A turned node takes the scale along its own axes, so it does not shear.
TEST(PhTransformGizmoLayerComponentTest, ATurnedMemberScalesAlongItsOwnAxes) {
  PairFixture f;
  f.other->setRotation(90.0f);
  f.drag({250.0f, 0.0f}, {550.0f, 0.0f});
  EXPECT_NEAR(f.other->size().x(), 100.0f, 1e-2f) << "its x lies along y";
  EXPECT_NEAR(f.other->size().y(), 200.0f, 1e-2f);
  EXPECT_FLOAT_EQ(f.other->rotation(), 90.0f);
}

// The knob turns the whole selection about the middle of its box.
TEST(PhTransformGizmoLayerComponentTest, ASelectionTurnsAboutItsMiddle) {
  PairFixture f;
  // The knob is 30px beyond the box's top edge, over its middle (x 100).
  f.drag({100.0f, 80.0f}, {180.0f, 0.0f}); // a quarter turn clockwise
  EXPECT_NEAR(f.node->rotation(), -90.0f, 1e-3f);
  EXPECT_NEAR(f.other->rotation(), -90.0f, 1e-3f);
  EXPECT_NEAR(f.node->position().x(), 100.0f, 1e-2f);
  EXPECT_NEAR(f.node->position().y(), 100.0f, 1e-2f);
  EXPECT_NEAR(f.other->position().x(), 100.0f, 1e-2f);
  EXPECT_NEAR(f.other->position().y(), -100.0f, 1e-2f);
}

namespace {

// The fixture's node is seen in the world's 100..200, 0..100, beside itself.
struct BesideFixture : GizmoFixture {
  class Beside : public PhLayerComponent {
  public:
    std::string carrierId;
    std::optional<PhLayerFrame> shownFrame() const override {
      return PhLayerFrame{{1.5f, 0.5f, 1.0f, 1.0f}, carrierId};
    }
  };
  std::shared_ptr<Beside> beside = std::make_shared<Beside>();

  BesideFixture() {
    scene.setSnapEnabled(false);
    node->addComponent(beside);
  }
  bool press(float x, float y) {
    return gizmo->onEvent(leftButton(PhMouseButtonEvent::Action::Press, x, y));
  }
  void move(float x, float y) {
    gizmo->onEvent(PhMouseMoveEvent{.x = x, .y = y, .dx = 0.0f, .dy = 0.0f});
  }
  static void expectAt(const PhLayer &layer, float x, float y) {
    EXPECT_NEAR(layer.position().x(), x, 1e-2f) << layer.name();
    EXPECT_NEAR(layer.position().y(), y, 1e-2f) << layer.name();
  }
};

} // namespace

// What is seen beside the layer has the handles around it.
TEST(PhTransformGizmoLayerComponentTest, TheFrameIsWhereALayerIsSeen) {
  BesideFixture f;
  EXPECT_NE(f.cursorAt(550.0f, 500.0f), PhCursorShape::ResizeH)
      << "no handle of its rectangle";
  EXPECT_EQ(f.cursorAt(650.0f, 370.0f), PhCursorShape::Rotate);

  // As much larger as the corner is pulled, and it stays where it is.
  EXPECT_EQ(f.cursorAt(700.0f, 400.0f), PhCursorShape::ResizeNESW);
  ASSERT_TRUE(f.press(700.0f, 400.0f));
  f.move(800.0f, 300.0f);
  EXPECT_NEAR(f.node->size().x(), 200.0f, 1e-3f);
  EXPECT_NEAR(f.node->size().y(), 200.0f, 1e-3f);
  f.expectAt(*f.node, 0.0f, 0.0f);
  f.gizmo->onEvent(
      leftButton(PhMouseButtonEvent::Action::Release, 800.0f, 300.0f));
  f.node->setSize({100.0f, 100.0f});

  ASSERT_TRUE(f.press(650.0f, 450.0f));
  f.move(680.0f, 440.0f);
  f.expectAt(*f.node, 30.0f, 10.0f);
}

// Letters on a path go where the layer of that goes: it is taken along.
TEST(PhTransformGizmoLayerComponentTest, WhatALayerIsSeenByComesAlong) {
  {
    BesideFixture f;
    PhLayer *carrier = f.scene.rootLayer()->createChild("Carrier");
    carrier->setPosition({300.0f, 0.0f});
    f.beside->carrierId = carrier->id();
    EXPECT_EQ(f.cursorAt(650.0f, 450.0f), PhCursorShape::Move);
    ASSERT_TRUE(f.press(650.0f, 450.0f));
    EXPECT_TRUE(f.gizmo->pressedBody());
    f.move(680.0f, 440.0f);
    f.expectAt(*f.node, 30.0f, 10.0f);
    f.expectAt(*carrier, 330.0f, 10.0f);
  }
  {
    // A quarter turn about the middle of the frame, at (150, 50).
    BesideFixture f;
    PhLayer *carrier = f.scene.rootLayer()->createChild("Carrier");
    carrier->setPosition({150.0f, 0.0f});
    f.beside->carrierId = carrier->id();
    ASSERT_TRUE(f.press(650.0f, 370.0f));
    f.move(730.0f, 450.0f);
    EXPECT_NEAR(f.node->rotation(), -90.0f, 1e-3f);
    EXPECT_NEAR(carrier->rotation(), -90.0f, 1e-3f);
    f.expectAt(*carrier, 100.0f, 50.0f);
    f.expectAt(*f.node, 100.0f, 200.0f);
  }
  {
    // One that is selected with it goes as far as it, not twice.
    BesideFixture f;
    PhLayer *carrier = f.scene.rootLayer()->createChild("Carrier");
    f.beside->carrierId = carrier->id();
    f.gizmo->setSelection({f.node->id(), carrier->id()});
    ASSERT_TRUE(f.press(650.0f, 450.0f));
    f.move(680.0f, 440.0f);
    f.expectAt(*f.node, 30.0f, 10.0f);
    f.expectAt(*carrier, 30.0f, 10.0f);
  }
  {
    // Where the layer is in it, that is all there is to move.
    BesideFixture f;
    PhLayer *carrier = f.scene.rootLayer()->createChild("Carrier");
    f.scene.rootLayer()->takeChild(f.node).release();
    carrier->addChild(std::unique_ptr<PhLayer>(f.node));
    f.beside->carrierId = carrier->id();
    ASSERT_TRUE(f.press(650.0f, 450.0f));
    f.move(680.0f, 440.0f);
    f.expectAt(*carrier, 30.0f, 10.0f);
    f.expectAt(*f.node, 0.0f, 0.0f);
  }
  {
    // One that is locked holds it.
    BesideFixture f;
    PhLayer *carrier = f.scene.rootLayer()->createChild("Carrier");
    f.beside->carrierId = carrier->id();
    carrier->setLocked(true);
    EXPECT_EQ(f.cursorAt(650.0f, 450.0f), PhCursorShape::Default);
    EXPECT_EQ(f.cursorAt(650.0f, 370.0f), PhCursorShape::Default);
    EXPECT_FALSE(f.press(650.0f, 450.0f));
    EXPECT_TRUE(f.press(700.0f, 400.0f)) << "its size is its own";
  }
}

// Ctrl on a body is the editor's (it toggles the node in the selection), and
// the editor can tell a press on the body from one on a handle after the fact.
TEST(PhTransformGizmoLayerComponentTest, TheBodyIsTheEditorsUnderCtrl) {
  GizmoFixture fixture;
  auto press = [&](float x, float y, uint32_t modifiers) {
    return fixture.gizmo->onEvent(
        PhMouseButtonEvent{PhMouseButtonEvent::Button::Left,
                           PhMouseButtonEvent::Action::Press, x, y, modifiers});
  };
  auto release = [&](float x, float y) {
    fixture.gizmo->onEvent(
        leftButton(PhMouseButtonEvent::Action::Release, x, y));
  };
  EXPECT_FALSE(press(500.0f, 500.0f, PhModCtrl));

  ASSERT_TRUE(press(500.0f, 500.0f, PhModNone));
  release(500.0f, 500.0f);
  EXPECT_TRUE(fixture.gizmo->pressedBody()) << "still known after the release";

  ASSERT_TRUE(press(550.0f, 500.0f, PhModNone)); // the right edge handle
  release(550.0f, 500.0f);
  EXPECT_FALSE(fixture.gizmo->pressedBody());
}

// Edit mode: a marquee picks the shape's points.
TEST(PhShapeEditLayerComponentTest, AMarqueeSelectsThePointsInside) {
  GizmoFixture fixture;
  auto warp = std::make_shared<PhWarpLayerComponent>();
  fixture.node->addComponent(warp);
  auto editor = std::make_shared<PhWarpEditLayerComponent>();
  fixture.node->addComponent(editor);
  const auto before = warp->warp().controlPoints();
  ASSERT_EQ(before.size(), 4u);
  // Nudge the selection and count what moved, then put the points back.
  auto movedPoints = [&] {
    editor->nudgeSelection(0.0f, 10.0f);
    const auto after = warp->warp().controlPoints();
    int moved = 0;
    for (size_t i = 0; i < after.size(); ++i) {
      moved += after[i].isApprox(before[i]) ? 0 : 1;
      warp->setControlPoint(static_cast<int>(i % 2), static_cast<int>(i / 2),
                            before[i]);
    }
    return moved;
  };

  // The node spans viewport 450..550 both ways; this takes its upper corners.
  editor->selectPointsInRect({430.0f, 430.0f}, {570.0f, 470.0f}, false);
  EXPECT_EQ(movedPoints(), 2);
  // Ctrl adds the lower ones; without it the next marquee replaces.
  editor->selectPointsInRect({570.0f, 570.0f}, {430.0f, 530.0f}, true);
  EXPECT_EQ(movedPoints(), 4);
  editor->selectPointsInRect({0.0f, 0.0f}, {10.0f, 10.0f}, false);
  EXPECT_FALSE(editor->hasSelection());
}

TEST(PhSpriteLayerComponentTest, SourceAndRendererEditsNotifyNode) {
  PhLayer node("SpriteNode");
  auto sprite = std::make_shared<PhSpriteLayerComponent>();
  auto renderer = std::make_shared<PhRendererLayerComponent>();
  node.addComponent(sprite);
  node.addComponent(renderer);

  std::vector<std::string> changed;
  node.propertyChanged().connect([&](const PhPropertyChangeEvent &event) {
    changed.push_back(event.propertyPath);
  });

  auto texture = std::make_shared<PhImageTextureResource>();
  sprite->setTexture(PhRef<PhTextureResource>(
      std::static_pointer_cast<PhTextureResource>(texture)));
  sprite->setFlipHorizontal(true);
  sprite->setFlipVertical(true);
  renderer->setTint(PhColor::Red);

  EXPECT_NE(std::find(changed.begin(), changed.end(), "component.texture"),
            changed.end());
  EXPECT_NE(
      std::find(changed.begin(), changed.end(), "component.flipHorizontal"),
      changed.end());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "component.flipVertical"),
            changed.end());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "component.tint"),
            changed.end());
}

TEST(PhSpriteLayerComponentTest, CropEditsNotifyNode) {
  PhLayer node("SpriteNode");
  auto sprite = std::make_shared<PhSpriteLayerComponent>();
  node.addComponent(sprite);

  std::vector<std::string> changed;
  node.propertyChanged().connect([&](const PhPropertyChangeEvent &event) {
    changed.push_back(event.propertyPath);
  });

  sprite->setCropLeft(0.1f);
  sprite->setCropTop(0.2f);
  sprite->setCropRight(0.3f);
  sprite->setCropBottom(0.4f);
  for (const char *name : {"component.cropLeft", "component.cropTop",
                           "component.cropRight", "component.cropBottom"})
    EXPECT_NE(std::find(changed.begin(), changed.end(), name), changed.end())
        << name;

  const PhRectf source = sprite->sourceRect();
  EXPECT_FLOAT_EQ(source.x(), 0.1f);
  EXPECT_FLOAT_EQ(source.y(), 0.2f);
  EXPECT_FLOAT_EQ(source.width(), 0.6f);
  EXPECT_FLOAT_EQ(source.height(), 0.4f);

  // The same value again is not a change.
  changed.clear();
  sprite->setCropLeft(0.1f);
  EXPECT_TRUE(changed.empty());
}

// A crop stays inside the picture and never meets the opposite edge: a crop
// with nothing left would be a layer with no picture and no handles to find.
TEST(PhSpriteLayerComponentTest, CropEdgesStayInsideThePicture) {
  PhSpriteLayerComponent sprite;
  sprite.setCropLeft(-0.5f);
  EXPECT_FLOAT_EQ(sprite.cropLeft(), 0.0f);
  sprite.setCropLeft(2.0f);
  EXPECT_LT(sprite.cropLeft(), 1.0f);
  EXPECT_GT(sprite.sourceRect().width(), 0.0f);

  sprite.setCropLeft(0.6f);
  sprite.setCropRight(0.6f);
  EXPECT_FLOAT_EQ(sprite.cropLeft(), 0.6f) << "the edge set first stays";
  EXPECT_LT(sprite.cropRight(), 0.4f);
  EXPECT_GT(sprite.sourceRect().width(), 0.0f);

  sprite.setCropTop(0.3f);
  sprite.setCropBottom(0.3f);
  EXPECT_FLOAT_EQ(sprite.sourceRect().height(), 0.4f)
      << "edges that leave room are taken as they are";
}

// Of a sheet of pictures a crop is of the one that is shown.
TEST(PhSpriteLayerComponentTest, ACropTrimsEachPictureOfASheet) {
  PhSpriteLayerComponent sprite;
  sprite.setColumns(4);
  sprite.setRows(2);
  sprite.setFrame(6);
  EXPECT_EQ(sprite.sourceRect(), PhRectf(0.5f, 0.5f, 0.25f, 0.5f));
  sprite.setCrop({.left = 0.5f, .top = 0.0f, .right = 0.0f, .bottom = 0.5f});
  EXPECT_EQ(sprite.sourceRect(), PhRectf(0.625f, 0.5f, 0.125f, 0.25f));
  EXPECT_EQ(sprite.uncropped(), PhRectf(0.5f, 0.5f, 0.25f, 0.5f));
}

// The whole crop is one value, so putting one back is one step: four edge
// rows put back one at a time would pass through crops the clamp rejects.
TEST(PhSpriteLayerComponentTest, ACropValueMovesAllEdgesAtOnce) {
  PhSpriteLayerComponent sprite;
  sprite.setCrop({.left = 0.0f, .top = 0.0f, .right = 0.6f, .bottom = 0.0f});
  // A narrow crop moved from one side of the picture to the other.
  sprite.setCrop({.left = 0.6f, .top = 0.0f, .right = 0.0f, .bottom = 0.0f});
  EXPECT_FLOAT_EQ(sprite.cropLeft(), 0.6f);
  EXPECT_FLOAT_EQ(sprite.cropRight(), 0.0f);

  sprite.setCrop({.left = 0.7f, .top = -1.0f, .right = 0.7f, .bottom = 2.0f});
  EXPECT_FLOAT_EQ(sprite.cropLeft(), 0.7f);
  EXPECT_FLOAT_EQ(sprite.cropTop(), 0.0f);
  EXPECT_GT(sprite.sourceRect().width(), 0.0f) << "something is always left";
  EXPECT_GT(sprite.sourceRect().height(), 0.0f);
}

namespace {

// A 100x100 sprite layer at the origin of a 1000x1000 view, under the crop
// tool. Viewport = world + (500, 500), y flipped: the layer spans 450..550.
// No command server, so a drag's result stands once it is let go.
struct CropFixture {
  PhSceneComposite scene;
  PhLayer *node = nullptr;
  std::shared_ptr<PhSpriteLayerComponent> sprite =
      std::make_shared<PhSpriteLayerComponent>();
  std::shared_ptr<PhCropEditLayerComponent> tool =
      std::make_shared<PhCropEditLayerComponent>();

  CropFixture() {
    scene.setViewportSize(1000, 1000);
    scene.setViewZoom(1.0f);
    scene.setViewOffset(0.0f, 0.0f);
    node = scene.rootLayer()->addChild(std::make_unique<PhLayer>("Picture"));
    node->setPosition({0.0f, 0.0f});
    node->setSize({100.0f, 100.0f});
    node->addComponent(sprite);
    node->addComponent(tool);
  }

  bool press(float x, float y) {
    return tool->onEvent(PhMouseButtonEvent{PhMouseButtonEvent::Button::Left,
                                            PhMouseButtonEvent::Action::Press,
                                            x, y, PhModNone});
  }
  void dragTo(float x, float y) {
    tool->onEvent(PhMouseMoveEvent{.x = x, .y = y, .dx = 0.0f, .dy = 0.0f});
  }
  void release(float x, float y) {
    tool->onEvent(PhMouseButtonEvent{PhMouseButtonEvent::Button::Left,
                                     PhMouseButtonEvent::Action::Release, x, y,
                                     PhModNone});
  }
  void drag(PhVector2f from, PhVector2f to) {
    ASSERT_TRUE(press(from.x(), from.y()));
    dragTo(to.x(), to.y());
    release(to.x(), to.y());
  }
};

} // namespace

// Moving an edge trims the picture and leaves the rest of it where it was on
// screen, at the scale it was: the node shrinks to what is left.
TEST(PhCropEditLayerComponentTest, AnEdgeTrimsWithoutMovingThePicture) {
  CropFixture f;
  f.drag({450.0f, 500.0f}, {475.0f, 500.0f}); // the left edge, a quarter in

  EXPECT_NEAR(f.sprite->cropLeft(), 0.25f, 1e-4f);
  EXPECT_NEAR(f.sprite->cropRight(), 0.0f, 1e-4f);
  EXPECT_NEAR(f.node->size().x(), 75.0f, 1e-3f);
  EXPECT_NEAR(f.node->size().y(), 100.0f, 1e-3f);
  // Its right edge stays at world x 50, so its middle is at 12.5.
  EXPECT_NEAR(f.node->position().x(), 12.5f, 1e-3f);
  EXPECT_NEAR(f.node->position().y(), 0.0f, 1e-3f);
}

// The picture is the one of a sheet that is shown: the tool crops that, as if
// there were no others.
TEST(PhCropEditLayerComponentTest, OfASheetTheShownPictureIsCropped) {
  CropFixture f;
  f.sprite->setColumns(4);
  f.sprite->setFrame(2);
  f.drag({450.0f, 500.0f}, {475.0f, 500.0f});

  EXPECT_NEAR(f.sprite->cropLeft(), 0.25f, 1e-4f);
  EXPECT_NEAR(f.sprite->cropRight(), 0.0f, 1e-4f);
  EXPECT_NEAR(f.node->size().x(), 75.0f, 1e-3f);
  EXPECT_NEAR(f.node->position().x(), 12.5f, 1e-3f);
}

// The top edge, in a frame where y is up: a corner moves two edges at once.
TEST(PhCropEditLayerComponentTest, ACornerMovesBothOfItsEdges) {
  CropFixture f;
  f.drag({450.0f, 450.0f}, {470.0f, 480.0f}); // top-left, in and down

  EXPECT_NEAR(f.sprite->cropLeft(), 0.2f, 1e-4f);
  EXPECT_NEAR(f.sprite->cropTop(), 0.3f, 1e-4f);
  EXPECT_NEAR(f.sprite->cropBottom(), 0.0f, 1e-4f);
  EXPECT_NEAR(f.node->size().x(), 80.0f, 1e-3f);
  EXPECT_NEAR(f.node->size().y(), 70.0f, 1e-3f);
  EXPECT_NEAR(f.node->position().x(), 10.0f, 1e-3f);
  EXPECT_NEAR(f.node->position().y(), -15.0f, 1e-3f);
}

// A cropped edge can be pulled back out as far as the picture goes, and no
// further.
TEST(PhCropEditLayerComponentTest, AnEdgePullsBackOutToThePicturesEdge) {
  CropFixture f;
  f.sprite->setCropLeft(0.5f); // the layer shows the right half
  f.drag({450.0f, 500.0f}, {0.0f, 500.0f});

  EXPECT_NEAR(f.sprite->cropLeft(), 0.0f, 1e-4f);
  EXPECT_NEAR(f.node->size().x(), 200.0f, 1e-3f);
  EXPECT_NEAR(f.node->position().x(), -50.0f, 1e-3f);
}

// Inside the picture the drag slides it under the window, which stays put.
TEST(PhCropEditLayerComponentTest, DraggingInsideSlidesThePicture) {
  CropFixture f;
  f.sprite->setCropLeft(0.25f);
  f.sprite->setCropRight(0.25f);
  f.drag({500.0f, 500.0f}, {520.0f, 500.0f}); // the picture moves right

  EXPECT_NEAR(f.sprite->cropLeft(), 0.15f, 1e-4f);
  EXPECT_NEAR(f.sprite->cropRight(), 0.35f, 1e-4f);
  EXPECT_FLOAT_EQ(f.node->size().x(), 100.0f);
  EXPECT_FLOAT_EQ(f.node->position().x(), 0.0f);

  // Only as far as the picture still fills the window.
  f.drag({500.0f, 500.0f}, {900.0f, 500.0f});
  EXPECT_NEAR(f.sprite->cropLeft(), 0.0f, 1e-4f);
  EXPECT_NEAR(f.sprite->cropRight(), 0.5f, 1e-4f);
}

// Mirrored, the left of the layer is the right of the picture: the handle
// trims what is under it, whichever edge of the picture that is.
TEST(PhCropEditLayerComponentTest, AFlippedLayerTrimsWhatIsUnderTheHandle) {
  CropFixture f;
  f.sprite->setFlipHorizontal(true);
  f.drag({450.0f, 500.0f}, {475.0f, 500.0f});

  EXPECT_NEAR(f.sprite->cropRight(), 0.25f, 1e-4f);
  EXPECT_NEAR(f.sprite->cropLeft(), 0.0f, 1e-4f);
  EXPECT_NEAR(f.node->position().x(), 12.5f, 1e-3f);
}

// Off the picture the press is not the tool's: the editor takes it as the end
// of cropping. A click without a drag changes nothing.
TEST(PhCropEditLayerComponentTest, APressOffThePictureIsLeftToTheEditor) {
  CropFixture f;
  EXPECT_FALSE(f.press(300.0f, 300.0f));

  ASSERT_TRUE(f.press(450.0f, 500.0f));
  f.dragTo(451.0f, 500.0f);
  f.release(451.0f, 500.0f);
  EXPECT_FLOAT_EQ(f.sprite->cropLeft(), 0.0f);
  EXPECT_FLOAT_EQ(f.node->size().x(), 100.0f);

  // A source that cannot be cropped gives the tool nothing to do.
  PhLayer plain("Plain");
  auto tool = std::make_shared<PhCropEditLayerComponent>();
  plain.addComponent(tool);
  EXPECT_FALSE(tool->hasTarget());
}

TEST(PhCropEditLayerComponentTest, TheCursorSaysWhichWayAHandleMoves) {
  CropFixture f;
  auto cursorAt = [&](float x, float y) {
    f.dragTo(x, y);
    return f.tool->desiredCursor();
  };
  EXPECT_EQ(cursorAt(450.0f, 500.0f), PhCursorShape::ResizeH);
  EXPECT_EQ(cursorAt(500.0f, 450.0f), PhCursorShape::ResizeV);
  EXPECT_EQ(cursorAt(550.0f, 550.0f), PhCursorShape::ResizeNWSE);
  EXPECT_EQ(cursorAt(550.0f, 450.0f), PhCursorShape::ResizeNESW);
  EXPECT_EQ(cursorAt(500.0f, 500.0f), PhCursorShape::Move);
  EXPECT_EQ(cursorAt(300.0f, 300.0f), PhCursorShape::Default);
}

TEST(PhSceneCompositeArchiveTest, ASpriteStoresItsCropAsOneValue) {
  PhLayer node("Sprite");
  auto sprite = std::make_shared<PhSpriteLayerComponent>();
  sprite->setCrop({.left = 0.1f, .top = 0.2f, .right = 0.3f, .bottom = 0.4f});
  node.addComponent(sprite);

  const PhArchive archive = PhSceneCompositeArchive::saveLayer(node);
  const PhArchive &saved = archive.find("components")->elements().front();
  EXPECT_NE(saved.find("crop"), nullptr);
  EXPECT_EQ(saved.find("cropLeft"), nullptr) << "the rows are views of it";

  std::unique_ptr<PhLayer> restored(
      PhSceneCompositeArchive::createLayer(archive));
  ASSERT_NE(restored, nullptr);
  auto *loaded = dynamic_cast<PhSpriteLayerComponent *>(
      restored->findComponent("SpriteLayerComponent"));
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->crop(), sprite->crop());
}

// A new one is to be seen where it was put, before a font is chosen for it.
TEST(PhTextLayerComponentTest, ANewTextIsSeenWithoutAFont) {
  if (!PhPanelPainter::systemFace())
    GTEST_SKIP() << "no fonts on this computer";
  const auto layer = phMakePresetNode<PhLayer>("TextLayerComponent");
  ASSERT_NE(layer, nullptr);
  auto *text = layer->getComponent<PhTextLayerComponent>();
  ASSERT_NE(text, nullptr);
  EXPECT_FALSE(text->font());
  EXPECT_FALSE(text->text().empty());
  text->onUpdateContent();
  EXPECT_FALSE(text->shape()->empty());
  EXPECT_FLOAT_EQ(layer->size().x(), text->contentSize().x());
  EXPECT_LT(layer->size().x(), 1000.0f) << "as large as what is written";

  // What code or a file makes says itself what it starts with.
  EXPECT_TRUE(PhTextLayerComponent().text().empty());
}

// Choosing another face replaces it: one a layout holds stays open, glyphs
// and// all, and the text is laid out again in the new one.
TEST(PhTextLayerComponentTest, AnotherFaceLeavesTheOldOneOpenAndLaysOutAgain) {
  std::vector<std::string> fonts;
  for (const char *candidate : {
           "/usr/share/fonts/TTF/DejaVuSans.ttf",
           "/usr/share/fonts/dejavu/DejaVuSans.ttf",
           "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
           "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
           "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
           "/System/Library/Fonts/Supplemental/Arial.ttf",
           "C:/Windows/Fonts/arial.ttf",
           "C:/Windows/Fonts/times.ttf",
       })
    if (std::filesystem::exists(candidate))
      fonts.push_back(candidate);
  if (fonts.size() < 2)
    GTEST_SKIP() << "two TrueType fonts are needed on the host";

  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(fonts[0]);
  PhLayer node("Text");
  auto text = std::make_shared<PhTextLayerComponent>();
  text->setFont(
      PhRef<PhFontResource>(std::static_pointer_cast<PhFontResource>(font)));
  text->setFontSize(40);
  text->setText("Hello");
  node.addComponent(text);

  const std::shared_ptr<const PhFontFace> before = font->face();
  font->setSourcePath(fonts[1]);
  ASSERT_NE(font->face(), before);
  EXPECT_TRUE(before->isReady());
  EXPECT_FALSE(before->glyphContours(U'H').empty());

  text->onUpdateContent();
  EXPECT_NEAR(node.size().x(),
              phLayoutText(*font->face(), "Hello").width * 40.0f, 0.01f);
}

TEST(PhTextLayerComponentTest, ContentModeTracksTextLayoutSize) {
  const std::string fontPath = findFont();
  if (fontPath.empty())
    GTEST_SKIP() << "no TrueType font available on host";

  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(fontPath);

  PhLayer node("Text");
  auto text = std::make_shared<PhTextLayerComponent>();
  text->setFont(
      PhRef<PhFontResource>(std::static_pointer_cast<PhFontResource>(font)));
  text->setFontSize(40);
  text->setText("Hello");
  node.addComponent(text);

  PhTextLayout layout = phLayoutText(*font->face(), "Hello");
  EXPECT_NEAR(node.size().x(), layout.width * 40.0f, 0.01f);
  EXPECT_NEAR(node.size().y(), layout.height * 40.0f, 0.01f);

  text->setText("Hello Phantom");
  layout = phLayoutText(*font->face(), "Hello Phantom");
  EXPECT_NEAR(node.size().x(), layout.width * 40.0f, 0.01f);
  EXPECT_NEAR(node.size().y(), layout.height * 40.0f, 0.01f);

  text->setFontSize(20);
  EXPECT_NEAR(node.size().x(), layout.width * 20.0f, 0.01f);
  EXPECT_NEAR(node.size().y(), layout.height * 20.0f, 0.01f);
}

TEST(PhTextLayerComponentTest, MultilineContentTracksLineSpacing) {
  const std::string fontPath = findFont();
  if (fontPath.empty())
    GTEST_SKIP() << "no TrueType font available on host";

  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(fontPath);

  PhLayer node("Text");
  auto text = std::make_shared<PhTextLayerComponent>();
  text->setFont(
      PhRef<PhFontResource>(std::static_pointer_cast<PhFontResource>(font)));
  text->setText("One\nTwo");
  node.addComponent(text);

  const float originalHeight = node.size().y();
  text->setLineSpacing(2.0f);
  PhTextLayout layout =
      phLayoutText(*font->face(), "One\nTwo", PhTextAlign::Left, 2.0f);
  EXPECT_GT(node.size().y(), originalHeight);
  EXPECT_NEAR(node.size().y(),
              layout.height * static_cast<float>(text->fontSize()), 0.01f);
}

TEST(PhTextLayerComponentTest, ComponentChangesNotifyOwningNode) {
  PhLayer node("Text");
  auto text = std::make_shared<PhTextLayerComponent>();
  node.addComponent(text);

  const uint64_t attachedRevision = node.propertyRevision();
  text->setColor({0.5f, 0.5f, 0.5f, 1.0f});
  EXPECT_GT(node.propertyRevision(), attachedRevision);

  node.removeComponent(text.get());
  const uint64_t detachedRevision = node.propertyRevision();
  text->setColor({1.0f, 0.5f, 0.5f, 1.0f});
  EXPECT_EQ(node.propertyRevision(), detachedRevision);
}

TEST(PhLayerTest, AddChildLoadsAndStartsWhenParentIsStarted) {
  PhLayer root;
  root.loadNode();
  root.startNode();

  auto childOwned = std::make_unique<PhLayer>("Child");
  auto *child = childOwned.get();
  auto comp = std::make_shared<CounterLayerComponent>();
  child->addComponent(comp);

  root.addChild(std::move(childOwned));

  EXPECT_EQ(comp->loadCount, 1);
  EXPECT_EQ(comp->startCount, 1);
  EXPECT_TRUE(child->isLoaded());
  EXPECT_TRUE(child->isStarted());
}

TEST(PhLayerTest, RemoveChildStopsAndUnloadsDetachedSubtree) {
  PhLayer root;
  auto *child = root.createChild("Child");
  auto comp = std::make_shared<CounterLayerComponent>();
  child->addComponent(comp);
  root.loadNode();
  root.startNode();

  auto taken = root.takeChild(child);

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(child->isStarted());
  EXPECT_FALSE(child->isLoaded());
}

TEST(PhLayerTest, ReparentToDifferentRunningSceneRestartsSubtree) {
  PhSceneComposite sceneA;
  PhSceneComposite sceneB;
  auto nodeOwned = std::make_unique<PhLayer>("Moved");
  auto *node = nodeOwned.get();
  auto comp = std::make_shared<CounterLayerComponent>();
  node->addComponent(comp);
  sceneA.rootLayer()->addChild(std::move(nodeOwned));

  sceneA.start();
  sceneB.start();
  ASSERT_EQ(comp->loadCount, 1);
  ASSERT_EQ(comp->startCount, 1);

  node->moveTo(*sceneB.rootLayer());

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_EQ(comp->loadCount, 2);
  EXPECT_EQ(comp->startCount, 2);
  EXPECT_EQ(node->scene(), &sceneB);
  EXPECT_TRUE(node->isLoaded());
  EXPECT_TRUE(node->isStarted());
}

TEST(PhSceneCompositeTest, AFittedViewStaysSoInAnotherSize) {
  PhSceneComposite scene;
  auto *canvas = scene.rootLayer()->createChild("Canvas");
  canvas->setSize({1920.0f, 1080.0f});
  canvas->setPosition({100.0f, 50.0f});
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  const auto isAllSeen = [&](float width, float height) {
    const auto bounds = scene.canvasesBounds();
    const auto low = scene.worldToViewport(bounds->min());
    const auto high = scene.worldToViewport(bounds->max());
    EXPECT_NEAR((low.x() + high.x()) / 2.0f, width / 2.0f, 0.1f);
    EXPECT_NEAR((low.y() + high.y()) / 2.0f, height / 2.0f, 0.1f);
    return low.x() > 0.0f && high.x() < width && high.y() > 0.0f &&
           low.y() < height;
  };
  scene.dispatchEvent(PhViewportResizeEvent{.width = 1100, .height = 680});
  EXPECT_FALSE(scene.isViewFitted());
  scene.fitView();
  EXPECT_TRUE(isAllSeen(1100.0f, 680.0f));
  scene.dispatchEvent(PhViewportResizeEvent{.width = 730, .height = 430});
  EXPECT_TRUE(isAllSeen(730.0f, 430.0f));
  EXPECT_TRUE(scene.isViewFitted());

  // One that was moved is left as it is.
  const float zoom = scene.viewZoom();
  scene.setViewOffset(20.0f, 10.0f);
  EXPECT_FALSE(scene.isViewFitted());
  scene.dispatchEvent(PhViewportResizeEvent{.width = 1100, .height = 680});
  EXPECT_FLOAT_EQ(scene.viewZoom(), zoom);
  EXPECT_FLOAT_EQ(scene.viewOffsetX(), 20.0f);
}
TEST(PhSceneCompositeTest, RemoveNodeSafeStopsAndUnloadsRemovedSubtree) {
  PhSceneComposite scene;
  auto nodeOwned = std::make_unique<PhLayer>("Removed");
  auto *node = nodeOwned.get();
  auto comp = std::make_shared<CounterLayerComponent>();
  node->addComponent(comp);
  scene.rootLayer()->addChild(std::move(nodeOwned));

  scene.start();
  ASSERT_EQ(comp->loadCount, 1);
  ASSERT_EQ(comp->startCount, 1);

  scene.removeLayerSafe(node);

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(comp->isStarted());
  EXPECT_FALSE(comp->isLoaded());
}

TEST(PhSceneCompositeTest, DestructorStopsAndUnloadsRunningScene) {
  auto scene = std::make_unique<PhSceneComposite>();
  auto nodeOwned = std::make_unique<PhLayer>("Owned");
  auto *node = nodeOwned.get();
  auto comp = std::make_shared<CounterLayerComponent>();
  node->addComponent(comp);
  scene->rootLayer()->addChild(std::move(nodeOwned));

  scene->start();
  ASSERT_EQ(comp->loadCount, 1);
  ASSERT_EQ(comp->startCount, 1);

  scene.reset();

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(comp->isStarted());
  EXPECT_FALSE(comp->isLoaded());
}

TEST(PhSceneCompositeArchiveTest, LoadSceneDeletesExistingRootChildren) {
  CountingLayer::destroyed = 0;
  PhSceneComposite scene;
  scene.rootLayer()->addChild(std::make_unique<CountingLayer>("Old"));

  PhSceneComposite emptyScene;
  const PhArchive archive = PhSceneCompositeArchive::saveScene(emptyScene);
  ASSERT_TRUE(PhSceneCompositeArchive::loadScene(scene, archive));

  EXPECT_EQ(CountingLayer::destroyed, 1);
  EXPECT_EQ(scene.rootLayer()->childCount(), 0u);
}

TEST(PhSceneCompositeArchiveTest, MediaPlayerPropertiesPersistTogether) {
  PhLayer node("Media");
  auto media = std::make_shared<PhMediaPlayerLayerComponent>();
  auto source = std::make_shared<EmptyMediaResource>();
  media->setSource(std::static_pointer_cast<PhResource>(source));
  media->setLoop(true);
  media->setVolume(0.35f);
  media->setMute(true);
  media->setPlaying(true);
  media->setPlayOnStart(false);
  media->setFlipHorizontal(true);
  media->setFlipVertical(true);
  media->setCropLeft(0.1f);
  media->setCropTop(0.2f);
  media->setCropRight(0.3f);
  media->setCropBottom(0.4f);
  node.addComponent(media);

  const PhArchive archive = PhSceneCompositeArchive::saveLayer(node);
  const PhArchive *components = archive.find("components");
  ASSERT_NE(components, nullptr);
  ASSERT_TRUE(components->isArray());
  ASSERT_EQ(components->size(), 1u);
  const PhArchive &saved = components->elements().front();

  ASSERT_NE(saved.find("source"), nullptr);
  EXPECT_EQ(saved.find("source")->asString(), source->id());
  ASSERT_NE(saved.find("playing"), nullptr);
  EXPECT_TRUE(saved.find("playing")->asBool());
  EXPECT_NE(saved.find("crop"), nullptr);
  EXPECT_EQ(saved.find("duration"), nullptr);

  std::unique_ptr<PhLayer> restored(
      PhSceneCompositeArchive::createLayer(archive));
  ASSERT_NE(restored, nullptr);
  auto *loaded = dynamic_cast<PhMediaPlayerLayerComponent *>(
      restored->findComponent("MediaPlayerLayerComponent"));
  ASSERT_NE(loaded, nullptr);
  EXPECT_TRUE(loaded->loop());
  EXPECT_FLOAT_EQ(loaded->volume(), 0.35f);
  EXPECT_TRUE(loaded->mute());
  EXPECT_TRUE(loaded->isPlaying());
  EXPECT_FALSE(loaded->playOnStart());
  EXPECT_TRUE(loaded->flipHorizontal());
  EXPECT_TRUE(loaded->flipVertical());
  EXPECT_FLOAT_EQ(loaded->cropLeft(), 0.1f);
  EXPECT_FLOAT_EQ(loaded->cropTop(), 0.2f);
  EXPECT_FLOAT_EQ(loaded->cropRight(), 0.3f);
  EXPECT_FLOAT_EQ(loaded->cropBottom(), 0.4f);
}

TEST(PhSceneCompositeContentTest, AMediaPlayerReportsLiveBeforeItsFirstFrame) {
  PhSceneComposite scene;
  auto *node = scene.createLayer("Media");
  auto *media = static_cast<PhMediaPlayerLayerComponent *>(
      node->createComponent("MediaPlayerLayerComponent"));
  ASSERT_NE(media, nullptr);
  scene.load();
  EXPECT_FALSE(scene.hasLiveContent());

  auto source = std::make_shared<EmptyMediaResource>();
  media->setSource(std::static_pointer_cast<PhResource>(source));

  // This must be true before a frame is pushed to the texture. Otherwise a
  // stopped scene never calls onUpdateContent(), so that first frame can never
  // make the texture live.
  EXPECT_TRUE(scene.hasLiveContent());
}

// ============================================================================
// Node / component factories and the component-type catalog. These are the
// reflection surface the editor and the AI tools build "add a node with this
// component" on, so they are asserted through a plain component rather than any
// one feature's type.
// ============================================================================

TEST(PhSceneCompositeFactoryTest, CreatesNodesAndComponentsByTypeName) {
  PhSceneComposite scene;
  auto *node = scene.createLayer("Sprite Node");
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->parent(), scene.rootLayer());

  auto *component = dynamic_cast<PhSpriteLayerComponent *>(
      node->createComponent("SpriteLayerComponent"));
  ASSERT_NE(component, nullptr);
  EXPECT_EQ(node->findComponent("SpriteLayerComponent"), component);
  EXPECT_EQ(scene.findObjectById(node->id()), node);
  EXPECT_EQ(scene.findObjectById(component->id()), component);

  auto *preset = scene.createLayerWithComponent("SpriteLayerComponent");
  ASSERT_NE(preset, nullptr);
  EXPECT_EQ(preset->name(), "Sprite");
  EXPECT_NE(preset->findComponent("SpriteLayerComponent"), nullptr);

  auto *configured = scene.createLayerWithComponentProperties(
      "SpriteLayerComponent", {{"flipHorizontal", true}}, "Configured");
  ASSERT_NE(configured, nullptr);
  EXPECT_EQ(configured->name(), "Configured");
  auto *configuredComponent = dynamic_cast<PhSpriteLayerComponent *>(
      configured->findComponent("SpriteLayerComponent"));
  ASSERT_NE(configuredComponent, nullptr);
  EXPECT_TRUE(configuredComponent->flipHorizontal());

  // An unknown property fails the whole creation rather than leaving a
  // half-configured node behind.
  EXPECT_EQ(
      scene.createLayerWithComponentProperties(
          "SpriteLayerComponent", {{"__missing_property__", true}}, "Bad"),
      nullptr);

  auto *sceneType = PhTypeRegistry::findType("SceneComposite");
  ASSERT_NE(sceneType, nullptr);
  EXPECT_NE(sceneType->findMethod("createLayer"), nullptr);
  EXPECT_NE(sceneType->findMethod("createLayerWithComponent"), nullptr);
  EXPECT_NE(sceneType->findMethod("createLayerWithComponentProperties"),
            nullptr);

  auto *nodeType = PhTypeRegistry::findType("Layer");
  ASSERT_NE(nodeType, nullptr);
  EXPECT_NE(nodeType->findMethod("createChild"), nullptr);
  EXPECT_NE(nodeType->findMethod("createComponent"), nullptr);
  EXPECT_NE(nodeType->findMethod("createComponentWithProperties"), nullptr);
}

TEST(PhSceneCompositeFactoryTest, ComponentCatalogDescribesConstructibleTypes) {
  PhSceneComposite scene;
  const auto names = scene.componentTypeNames();
  EXPECT_NE(std::find(names.begin(), names.end(), "SpriteLayerComponent"),
            names.end());
  EXPECT_TRUE(std::is_sorted(names.begin(), names.end()));

  const auto described = scene.describeComponentType("SpriteLayerComponent");
  EXPECT_EQ(described.at("typeName").toString(), "SpriteLayerComponent");
  EXPECT_EQ(described.at("displayName").toString(), "Sprite");
  EXPECT_EQ(described.at("category").toString(), "Composite");
  EXPECT_TRUE(described.at("constructible").toBool());
  auto properties = described.at("properties").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(properties);
  EXPECT_FALSE(properties->empty());

  EXPECT_TRUE(scene.describeComponentType("__missing_component__").empty());
  EXPECT_FALSE(scene.componentTypeCatalog().empty());

  auto *sceneType = PhTypeRegistry::findType("SceneComposite");
  ASSERT_NE(sceneType, nullptr);
  EXPECT_NE(sceneType->findProperty("componentTypeNames"), nullptr);
  EXPECT_NE(sceneType->findProperty("componentTypeCatalog"), nullptr);
  EXPECT_NE(sceneType->findMethod("describeComponentType"), nullptr);
}

// A lock is a person putting a finished thing out of the way so they can work
// on what is behind it. In the viewport that has to mean the click goes through
// -- a selection you cannot move reads as the lock being broken.
namespace {

// Two overlapping layers on one canvas. The last sibling is the one in front
// (PhSceneComposite draws siblings back to front), so `front` is added last.
struct PickFixture {
  PhSceneComposite scene;
  PhLayer *canvas = nullptr;
  PhLayer *front = nullptr;
  PhLayer *back = nullptr;

  PickFixture() {
    canvas = scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvas->setSize({1000.0f, 1000.0f});
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
    back = addLayer("Back");
    front = addLayer("Front");
  }

  PhLayer *addLayer(const char *name) {
    auto *node = canvas->addChild(std::make_unique<PhLayer>(name));
    node->setSize({200.0f, 200.0f});
    node->addComponent(std::make_shared<PhRendererLayerComponent>());
    return node;
  }
};

} // namespace

TEST(PhSceneCompositePickTest, ALockedNodeLetsTheClickThroughToWhatIsBehindIt) {
  PickFixture f;
  EXPECT_EQ(f.scene.pickLayer({0.0f, 0.0f}), f.front) << "topmost wins";

  f.front->setLocked(true);
  EXPECT_EQ(f.scene.pickLayer({0.0f, 0.0f}), f.back)
      << "the pick carries on past the lock";

  f.back->setLocked(true);
  EXPECT_EQ(f.scene.pickLayer({0.0f, 0.0f}), f.canvas)
      << "both layers out of the way: the surface under them answers";

  // The lock is a switch, not a door: unlocking makes it pickable again.
  f.front->setLocked(false);
  EXPECT_EQ(f.scene.pickLayer({0.0f, 0.0f}), f.front);
}

// A marquee dragged across a canvas is after what is in it: the layers it
// touches, and the canvas only when it is wholly inside.
TEST(PhSceneCompositePickTest, AMarqueeTakesTheLayersItTouchesButNotTheCanvas) {
  PickFixture f;
  EXPECT_EQ(f.scene.pickLayersInRect({-50.0f, -50.0f}, {50.0f, 50.0f}),
            (std::vector<PhLayer *>{f.front, f.back}))
      << "topmost first";
  // Just touching the layers' edge (they span -100..100).
  EXPECT_EQ(f.scene.pickLayersInRect({99.0f, 99.0f}, {300.0f, 300.0f}).size(),
            2u);
  EXPECT_TRUE(
      f.scene.pickLayersInRect({150.0f, 150.0f}, {300.0f, 300.0f}).empty());
  EXPECT_EQ(f.scene.pickLayersInRect({-600.0f, -600.0f}, {600.0f, 600.0f}),
            (std::vector<PhLayer *>{f.front, f.back, f.canvas}));
}

TEST(PhSceneCompositePickTest, AMarqueeMeetsARotatedLayerWhereItIs) {
  PickFixture f;
  // A thin bar turned 45 degrees: its bounding box would reach the corner, the
  // bar itself does not.
  f.front->setSize({400.0f, 10.0f});
  f.front->setRotation(45.0f);
  f.back->setLocked(true);
  EXPECT_TRUE(
      f.scene.pickLayersInRect({120.0f, -200.0f}, {200.0f, -120.0f}).empty());
  EXPECT_EQ(f.scene.pickLayersInRect({100.0f, 100.0f}, {200.0f, 200.0f}),
            (std::vector<PhLayer *>{f.front}));
}

// Locking a canvas puts its layers out of the way too, which is what makes a
// lock useful on a group: one switch, not one per child.
TEST(PhSceneCompositePickTest, ALockIsInherited) {
  PickFixture f;
  f.canvas->setLocked(true);
  EXPECT_EQ(f.scene.pickLayer({0.0f, 0.0f}), nullptr);
  EXPECT_TRUE(f.scene.pickAllLayers({0.0f, 0.0f}).empty())
      << "pickAllLayers answers the same question";
}

// An editor-only node (a drop preview) is never drawn into a canvas, and so
// never reaches an output; the editor's view finds it to draw it itself.
TEST(PhSceneCompositeTest, AnEditorOnlyNodeIsDrawnByTheEditorAlone) {
  PhLayer canvas("Canvas");
  auto layerOwned = std::make_unique<PhLayer>("Layer");
  auto *layer = layerOwned.get();
  auto previewOwned = std::make_unique<PhLayer>("Preview");
  auto *preview = previewOwned.get();
  preview->setFlag(PhNodeFlag::EditorOnly);
  auto *item = preview->addChild(std::make_unique<PhLayer>("Item"));
  canvas.addChild(std::move(layerOwned));
  canvas.addChild(std::move(previewOwned));

  std::vector<PhLayer *> drawn;
  phCollectDrawLayers(&canvas, drawn);
  EXPECT_EQ(drawn, (std::vector<PhLayer *>{layer}));

  std::vector<PhLayer *> editorOnly;
  phCollectEditorOnlyDrawLayers(&canvas, editorOnly);
  EXPECT_EQ(editorOnly, (std::vector<PhLayer *>{preview, item}));
}
