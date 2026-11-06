#include <PhArchiveFile.hpp>
#include <PhCanvasComponent2d.hpp>
#include <PhCanvasControllerComponent2d.hpp>
#include <PhComponent2d.hpp>
#include <PhCropEditComponent2d.hpp>
#include <PhCursor.hpp>
#include <PhEvent.hpp>
#include <PhFileFontResource.hpp>
#include <PhImageTextureResource.hpp>
#include <PhMediaPlayerComponent2d.hpp>
#include <PhMediaResource.hpp>
#include <PhMediaSource.hpp>
#include <PhNode2d.hpp>
#include <PhRenderTarget2d.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhScene2d.hpp>
#include <PhScene2dArchive.hpp>
#include <PhSpriteComponent2d.hpp>
#include <PhTextComponent2d.hpp>
#include <PhTextLayout.hpp>
#include <PhTransformGizmoComponent2d.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhWarpComponent2d.hpp>
#include <PhWarpEditComponent2d.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <limits>
#include <memory>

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
  PhScene2d scene;
  PhNode2d *node = nullptr;
  std::shared_ptr<PhTransformGizmoComponent2d> gizmo;

  GizmoFixture() {
    scene.setViewportSize(1000, 1000);
    scene.setViewZoom(1.0f);
    scene.setViewOffset(0.0f, 0.0f);

    // World origin maps to the viewport center (500, 500).
    node = scene.getRootNode()->createChild("Selected");
    node->setPosition({0.0f, 0.0f});
    node->setSize({100.0f, 100.0f});

    gizmo = std::make_shared<PhTransformGizmoComponent2d>();
    node->addComponent(gizmo);
  }

  PhCursorShape cursorAt(float x, float y) {
    gizmo->onEvent(PhMouseMoveEvent{.x = x, .y = y, .dx = 0.0f, .dy = 0.0f});
    return gizmo->desiredCursor();
  }
};

class CounterComponent2d : public PhComponent2d {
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

class CountingNode2d : public PhNode2d {
public:
  inline static int destroyed = 0;

  using PhNode2d::PhNode2d;
  ~CountingNode2d() override { ++destroyed; }
};

class EmptyMediaResource : public PhMediaResource {
public:
  std::shared_ptr<PhMediaSource> openSource() override { return {}; }
  bool isPositioned() const override { return false; }
};

} // namespace

TEST(PhCanvasControllerComponent2dTest, TouchpadScrollPansWithoutZooming) {
  PhScene2d scene;
  scene.setViewZoom(2.0f);
  scene.setViewOffset(10.0f, -5.0f);
  auto controller = std::make_shared<PhCanvasControllerComponent2d>();
  scene.getRootNode()->addComponent(controller);

  PhMouseScrollEvent scroll;
  scroll.source = PhMouseScrollEvent::Source::Touchpad;
  scroll.dx = 12.0f;
  scroll.dy = -8.0f;

  EXPECT_TRUE(controller->onEvent(scroll));
  EXPECT_FLOAT_EQ(scene.getViewZoom(), 2.0f);
  EXPECT_FLOAT_EQ(scene.getViewOffsetX(), 22.0f);
  EXPECT_FLOAT_EQ(scene.getViewOffsetY(), -13.0f);
}

TEST(PhCanvasControllerComponent2dTest, PinchZoomUsesIncrementalScale) {
  PhScene2d scene;
  scene.setViewZoom(2.0f);
  scene.setViewOffset(10.0f, -5.0f);
  auto controller = std::make_shared<PhCanvasControllerComponent2d>();
  scene.getRootNode()->addComponent(controller);

  PhMouseScrollEvent pinch;
  pinch.source = PhMouseScrollEvent::Source::Touchpad;
  pinch.gesture = PhMouseScrollEvent::Gesture::Zoom;
  pinch.dy = std::log(1.25f);

  EXPECT_TRUE(controller->onEvent(pinch));
  EXPECT_NEAR(scene.getViewZoom(), 2.5f, 1e-5f);
  EXPECT_NEAR(scene.getViewOffsetX(), 12.5f, 1e-5f);
  EXPECT_NEAR(scene.getViewOffsetY(), -6.25f, 1e-5f);
}

TEST(PhCanvasControllerComponent2dTest, MouseWheelStillZooms) {
  PhScene2d scene;
  scene.setViewZoom(1.0f);
  auto controller = std::make_shared<PhCanvasControllerComponent2d>();
  scene.getRootNode()->addComponent(controller);

  PhMouseScrollEvent wheel;
  wheel.dy = 120.0f;

  EXPECT_TRUE(controller->onEvent(wheel));
  EXPECT_FLOAT_EQ(scene.getViewZoom(), 1.05f);
}

TEST(PhCanvasControllerComponent2dTest, PanGestureFollowsTheCursor) {
  PhScene2d scene;
  scene.setViewZoom(2.0f);
  scene.setViewOffset(10.0f, -5.0f);
  auto controller = std::make_shared<PhCanvasControllerComponent2d>();
  scene.getRootNode()->addComponent(controller);

  controller->beginGesture();
  controller->panBy(30.0f, 12.0f);
  EXPECT_FLOAT_EQ(scene.getViewZoom(), 2.0f);
  EXPECT_FLOAT_EQ(scene.getViewOffsetX(), 40.0f);
  EXPECT_FLOAT_EQ(scene.getViewOffsetY(), 7.0f);

  // Measured from the gesture's start, not accumulated call over call.
  controller->panBy(-4.0f, 0.0f);
  EXPECT_FLOAT_EQ(scene.getViewOffsetX(), 6.0f);
  EXPECT_FLOAT_EQ(scene.getViewOffsetY(), -5.0f);
}

TEST(PhCanvasControllerComponent2dTest, DraggingUpZoomsInAboutTheCentre) {
  PhScene2d scene;
  scene.setViewZoom(2.0f);
  scene.setViewOffset(10.0f, -5.0f);
  auto controller = std::make_shared<PhCanvasControllerComponent2d>();
  scene.getRootNode()->addComponent(controller);

  controller->beginGesture();
  controller->zoomBy(-100.0f);
  const float zoomedIn = scene.getViewZoom();
  EXPECT_GT(zoomedIn, 2.0f);
  // The offset is measured from the viewport centre, so it scales with the
  // zoom: the world point at the centre stays there.
  const float ratio = zoomedIn / 2.0f;
  EXPECT_NEAR(scene.getViewOffsetX(), 10.0f * ratio, 1e-4f);
  EXPECT_NEAR(scene.getViewOffsetY(), -5.0f * ratio, 1e-4f);

  // Equal drags are equal ratios either way, and going back to the press
  // point restores the view exactly.
  controller->zoomBy(100.0f);
  EXPECT_NEAR(scene.getViewZoom() * zoomedIn, 4.0f, 1e-4f);
  controller->zoomBy(0.0f);
  EXPECT_FLOAT_EQ(scene.getViewZoom(), 2.0f);
  EXPECT_FLOAT_EQ(scene.getViewOffsetX(), 10.0f);
  EXPECT_FLOAT_EQ(scene.getViewOffsetY(), -5.0f);

  // However far the drag goes, the zoom stays inside the wheel's range.
  controller->zoomBy(-100000.0f);
  EXPECT_FLOAT_EQ(scene.getViewZoom(), 32.0f);
}

TEST(PhTransformGizmoComponent2dTest, ResizeCursorMatchesUnrotatedHandles) {
  GizmoFixture fixture;

  EXPECT_EQ(fixture.cursorAt(450.0f, 550.0f), PhCursorShape::ResizeNESW);
  EXPECT_EQ(fixture.cursorAt(550.0f, 500.0f), PhCursorShape::ResizeH);
}

TEST(PhTransformGizmoComponent2dTest,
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

TEST(PhTransformGizmoComponent2dTest, ResizeCursorTracksNodeRotation) {
  GizmoFixture fixture;

  fixture.node->setRotation(45.0f);
  EXPECT_EQ(fixture.cursorAt(500.0f, 570.7107f), PhCursorShape::ResizeV);
  EXPECT_EQ(fixture.cursorAt(535.3553f, 464.6447f), PhCursorShape::ResizeNESW);

  fixture.node->setRotation(90.0f);
  EXPECT_EQ(fixture.cursorAt(550.0f, 550.0f), PhCursorShape::ResizeNWSE);
  EXPECT_EQ(fixture.cursorAt(500.0f, 450.0f), PhCursorShape::ResizeV);
}

TEST(PhTransformGizmoComponent2dTest, ResizeCursorTracksParentRotation) {
  PhScene2d scene;
  scene.setViewportSize(1000, 1000);

  auto parentOwned = std::make_unique<PhNode2d>("Parent");
  auto *parent = parentOwned.get();
  parent->setPosition({0.0f, 0.0f});
  parent->setRotation(90.0f);
  scene.getRootNode()->addChild(std::move(parentOwned));

  auto nodeOwned = std::make_unique<PhNode2d>("Selected");
  auto *node = nodeOwned.get();
  node->setPosition({0.0f, 0.0f});
  node->setSize({100.0f, 100.0f});
  parent->addChild(std::move(nodeOwned));

  auto gizmo = std::make_shared<PhTransformGizmoComponent2d>();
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
TEST(PhTransformGizmoComponent2dTest, ABodyDragMovesTheWholeSelection) {
  GizmoFixture fixture;
  fixture.scene.setSnapEnabled(false);
  auto otherOwned = std::make_unique<PhNode2d>("Other");
  auto *other = otherOwned.get();
  other->setPosition({200.0f, 0.0f});
  other->setSize({100.0f, 100.0f});
  fixture.scene.getRootNode()->addChild(std::move(otherOwned));
  auto outsideOwned = std::make_unique<PhNode2d>("Outside");
  auto *outside = outsideOwned.get();
  outside->setPosition({-200.0f, 0.0f});
  outside->setSize({100.0f, 100.0f});
  fixture.scene.getRootNode()->addChild(std::move(outsideOwned));
  fixture.gizmo->setSelection({fixture.node->getId(), other->getId()});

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
TEST(PhTransformGizmoComponent2dTest, ADragOverALayerInFrontMovesTheSelection) {
  GizmoFixture fixture;
  fixture.scene.setSnapEnabled(false);
  fixture.node->setSize({400.0f, 400.0f});
  // Last: drawn in front.
  auto *front = fixture.scene.getRootNode()->createChild("Front");
  front->setPosition({100.0f, 0.0f});
  front->setSize({50.0f, 50.0f});
  ASSERT_EQ(fixture.scene.pickNode({100.0f, 0.0f}), front);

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

TEST(PhTransformGizmoComponent2dTest, AChildOfAMovingNodeIsCarriedOnlyOnce) {
  GizmoFixture fixture;
  fixture.scene.setSnapEnabled(false);
  auto childOwned = std::make_unique<PhNode2d>("Child");
  auto *child = childOwned.get();
  child->setPosition({10.0f, 0.0f});
  child->setSize({20.0f, 20.0f});
  fixture.node->addChild(std::move(childOwned));
  fixture.gizmo->setSelection({fixture.node->getId(), child->getId()});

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
  PhNode2d *other = nullptr;

  PairFixture() {
    scene.setSnapEnabled(false);
    other = scene.getRootNode()->addChild(std::make_unique<PhNode2d>("Other"));
    other->setPosition({200.0f, 0.0f});
    other->setSize({100.0f, 100.0f});
    gizmo->setSelection({node->getId(), other->getId()});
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
TEST(PhTransformGizmoComponent2dTest, AnEdgeOfASelectionScalesItAll) {
  PairFixture f;
  f.drag({250.0f, 0.0f}, {550.0f, 0.0f}); // the right edge, twice as far
  EXPECT_NEAR(f.node->position().x(), 50.0f, 1e-3f);
  EXPECT_NEAR(f.other->position().x(), 450.0f, 1e-3f);
  EXPECT_NEAR(f.node->size().x(), 200.0f, 1e-3f);
  EXPECT_NEAR(f.other->size().x(), 200.0f, 1e-3f);
  EXPECT_NEAR(f.node->size().y(), 100.0f, 1e-3f) << "an edge scales one way";
}

TEST(PhTransformGizmoComponent2dTest, ACornerKeepsTheSelectionsProportions) {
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
TEST(PhTransformGizmoComponent2dTest, ATurnedMemberScalesAlongItsOwnAxes) {
  PairFixture f;
  f.other->setRotation(90.0f);
  f.drag({250.0f, 0.0f}, {550.0f, 0.0f});
  EXPECT_NEAR(f.other->size().x(), 100.0f, 1e-2f) << "its x lies along y";
  EXPECT_NEAR(f.other->size().y(), 200.0f, 1e-2f);
  EXPECT_FLOAT_EQ(f.other->rotation(), 90.0f);
}

// The knob turns the whole selection about the middle of its box.
TEST(PhTransformGizmoComponent2dTest, ASelectionTurnsAboutItsMiddle) {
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

// Ctrl on a body is the editor's (it toggles the node in the selection), and
// the editor can tell a press on the body from one on a handle after the fact.
TEST(PhTransformGizmoComponent2dTest, TheBodyIsTheEditorsUnderCtrl) {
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
TEST(PhShapeEditComponent2dTest, AMarqueeSelectsThePointsInside) {
  GizmoFixture fixture;
  auto warp = std::make_shared<PhWarpComponent2d>();
  fixture.node->addComponent(warp);
  auto editor = std::make_shared<PhWarpEditComponent2d>();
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

TEST(PhSpriteComponent2dTest, SourceAndRendererEditsNotifyNode) {
  PhNode2d node("SpriteNode");
  auto sprite = std::make_shared<PhSpriteComponent2d>();
  auto renderer = std::make_shared<PhRendererComponent2d>();
  node.addComponent(sprite);
  node.addComponent(renderer);

  std::vector<std::string> changed;
  node.onPropertyChanged([&](const PhPropertyChangeEvent &event) {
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

TEST(PhSpriteComponent2dTest, CropEditsNotifyNode) {
  PhNode2d node("SpriteNode");
  auto sprite = std::make_shared<PhSpriteComponent2d>();
  node.addComponent(sprite);

  std::vector<std::string> changed;
  node.onPropertyChanged([&](const PhPropertyChangeEvent &event) {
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
TEST(PhSpriteComponent2dTest, CropEdgesStayInsideThePicture) {
  PhSpriteComponent2d sprite;
  sprite.setCropLeft(-0.5f);
  EXPECT_FLOAT_EQ(sprite.getCropLeft(), 0.0f);
  sprite.setCropLeft(2.0f);
  EXPECT_LT(sprite.getCropLeft(), 1.0f);
  EXPECT_GT(sprite.sourceRect().width(), 0.0f);

  sprite.setCropLeft(0.6f);
  sprite.setCropRight(0.6f);
  EXPECT_FLOAT_EQ(sprite.getCropLeft(), 0.6f) << "the edge set first stays";
  EXPECT_LT(sprite.getCropRight(), 0.4f);
  EXPECT_GT(sprite.sourceRect().width(), 0.0f);

  sprite.setCropTop(0.3f);
  sprite.setCropBottom(0.3f);
  EXPECT_FLOAT_EQ(sprite.sourceRect().height(), 0.4f)
      << "edges that leave room are taken as they are";
}

// The whole crop is one value, so putting one back is one step: four edge
// rows put back one at a time would pass through crops the clamp rejects.
TEST(PhSpriteComponent2dTest, ACropValueMovesAllEdgesAtOnce) {
  PhSpriteComponent2d sprite;
  sprite.setCrop({.left = 0.0f, .top = 0.0f, .right = 0.6f, .bottom = 0.0f});
  // A narrow crop moved from one side of the picture to the other.
  sprite.setCrop({.left = 0.6f, .top = 0.0f, .right = 0.0f, .bottom = 0.0f});
  EXPECT_FLOAT_EQ(sprite.getCropLeft(), 0.6f);
  EXPECT_FLOAT_EQ(sprite.getCropRight(), 0.0f);

  sprite.setCrop({.left = 0.7f, .top = -1.0f, .right = 0.7f, .bottom = 2.0f});
  EXPECT_FLOAT_EQ(sprite.getCropLeft(), 0.7f);
  EXPECT_FLOAT_EQ(sprite.getCropTop(), 0.0f);
  EXPECT_GT(sprite.sourceRect().width(), 0.0f) << "something is always left";
  EXPECT_GT(sprite.sourceRect().height(), 0.0f);
}

namespace {

// A 100x100 sprite layer at the origin of a 1000x1000 view, under the crop
// tool. Viewport = world + (500, 500), y flipped: the layer spans 450..550.
// No command server, so a drag's result stands once it is let go.
struct CropFixture {
  PhScene2d scene;
  PhNode2d *node = nullptr;
  std::shared_ptr<PhSpriteComponent2d> sprite =
      std::make_shared<PhSpriteComponent2d>();
  std::shared_ptr<PhCropEditComponent2d> tool =
      std::make_shared<PhCropEditComponent2d>();

  CropFixture() {
    scene.setViewportSize(1000, 1000);
    scene.setViewZoom(1.0f);
    scene.setViewOffset(0.0f, 0.0f);
    node = scene.getRootNode()->addChild(std::make_unique<PhNode2d>("Picture"));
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
TEST(PhCropEditComponent2dTest, AnEdgeTrimsWithoutMovingThePicture) {
  CropFixture f;
  f.drag({450.0f, 500.0f}, {475.0f, 500.0f}); // the left edge, a quarter in

  EXPECT_NEAR(f.sprite->getCropLeft(), 0.25f, 1e-4f);
  EXPECT_NEAR(f.sprite->getCropRight(), 0.0f, 1e-4f);
  EXPECT_NEAR(f.node->size().x(), 75.0f, 1e-3f);
  EXPECT_NEAR(f.node->size().y(), 100.0f, 1e-3f);
  // Its right edge stays at world x 50, so its middle is at 12.5.
  EXPECT_NEAR(f.node->position().x(), 12.5f, 1e-3f);
  EXPECT_NEAR(f.node->position().y(), 0.0f, 1e-3f);
}

// The top edge, in a frame where y is up: a corner moves two edges at once.
TEST(PhCropEditComponent2dTest, ACornerMovesBothOfItsEdges) {
  CropFixture f;
  f.drag({450.0f, 450.0f}, {470.0f, 480.0f}); // top-left, in and down

  EXPECT_NEAR(f.sprite->getCropLeft(), 0.2f, 1e-4f);
  EXPECT_NEAR(f.sprite->getCropTop(), 0.3f, 1e-4f);
  EXPECT_NEAR(f.sprite->getCropBottom(), 0.0f, 1e-4f);
  EXPECT_NEAR(f.node->size().x(), 80.0f, 1e-3f);
  EXPECT_NEAR(f.node->size().y(), 70.0f, 1e-3f);
  EXPECT_NEAR(f.node->position().x(), 10.0f, 1e-3f);
  EXPECT_NEAR(f.node->position().y(), -15.0f, 1e-3f);
}

// A cropped edge can be pulled back out as far as the picture goes, and no
// further.
TEST(PhCropEditComponent2dTest, AnEdgePullsBackOutToThePicturesEdge) {
  CropFixture f;
  f.sprite->setCropLeft(0.5f); // the layer shows the right half
  f.drag({450.0f, 500.0f}, {0.0f, 500.0f});

  EXPECT_NEAR(f.sprite->getCropLeft(), 0.0f, 1e-4f);
  EXPECT_NEAR(f.node->size().x(), 200.0f, 1e-3f);
  EXPECT_NEAR(f.node->position().x(), -50.0f, 1e-3f);
}

// Inside the picture the drag slides it under the window, which stays put.
TEST(PhCropEditComponent2dTest, DraggingInsideSlidesThePicture) {
  CropFixture f;
  f.sprite->setCropLeft(0.25f);
  f.sprite->setCropRight(0.25f);
  f.drag({500.0f, 500.0f}, {520.0f, 500.0f}); // the picture moves right

  EXPECT_NEAR(f.sprite->getCropLeft(), 0.15f, 1e-4f);
  EXPECT_NEAR(f.sprite->getCropRight(), 0.35f, 1e-4f);
  EXPECT_FLOAT_EQ(f.node->size().x(), 100.0f);
  EXPECT_FLOAT_EQ(f.node->position().x(), 0.0f);

  // Only as far as the picture still fills the window.
  f.drag({500.0f, 500.0f}, {900.0f, 500.0f});
  EXPECT_NEAR(f.sprite->getCropLeft(), 0.0f, 1e-4f);
  EXPECT_NEAR(f.sprite->getCropRight(), 0.5f, 1e-4f);
}

// Mirrored, the left of the layer is the right of the picture: the handle
// trims what is under it, whichever edge of the picture that is.
TEST(PhCropEditComponent2dTest, AFlippedLayerTrimsWhatIsUnderTheHandle) {
  CropFixture f;
  f.sprite->setFlipHorizontal(true);
  f.drag({450.0f, 500.0f}, {475.0f, 500.0f});

  EXPECT_NEAR(f.sprite->getCropRight(), 0.25f, 1e-4f);
  EXPECT_NEAR(f.sprite->getCropLeft(), 0.0f, 1e-4f);
  EXPECT_NEAR(f.node->position().x(), 12.5f, 1e-3f);
}

// Off the picture the press is not the tool's: the editor takes it as the end
// of cropping. A click without a drag changes nothing.
TEST(PhCropEditComponent2dTest, APressOffThePictureIsLeftToTheEditor) {
  CropFixture f;
  EXPECT_FALSE(f.press(300.0f, 300.0f));

  ASSERT_TRUE(f.press(450.0f, 500.0f));
  f.dragTo(451.0f, 500.0f);
  f.release(451.0f, 500.0f);
  EXPECT_FLOAT_EQ(f.sprite->getCropLeft(), 0.0f);
  EXPECT_FLOAT_EQ(f.node->size().x(), 100.0f);

  // A source that cannot be cropped gives the tool nothing to do.
  PhNode2d plain("Plain");
  auto tool = std::make_shared<PhCropEditComponent2d>();
  plain.addComponent(tool);
  EXPECT_FALSE(tool->hasTarget());
}

TEST(PhCropEditComponent2dTest, TheCursorSaysWhichWayAHandleMoves) {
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

TEST(PhScene2dArchiveTest, ASpriteStoresItsCropAsOneValue) {
  PhNode2d node("Sprite");
  auto sprite = std::make_shared<PhSpriteComponent2d>();
  sprite->setCrop({.left = 0.1f, .top = 0.2f, .right = 0.3f, .bottom = 0.4f});
  node.addComponent(sprite);

  const PhArchive archive = PhScene2dArchive::saveNode(node);
  const PhArchive &saved = archive.find("components")->elements().front();
  EXPECT_NE(saved.find("crop"), nullptr);
  EXPECT_EQ(saved.find("cropLeft"), nullptr) << "the rows are views of it";

  std::unique_ptr<PhNode2d> restored(PhScene2dArchive::createNode(archive));
  ASSERT_NE(restored, nullptr);
  auto *loaded = dynamic_cast<PhSpriteComponent2d *>(
      restored->findComponent("SpriteComponent2d"));
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->getCrop(), sprite->getCrop());
}

TEST(PhTextComponent2dTest, ContentModeTracksTextLayoutSize) {
  const std::string fontPath = findFont();
  if (fontPath.empty())
    GTEST_SKIP() << "no TrueType font available on host";

  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(fontPath);

  PhNode2d node("Text");
  auto text = std::make_shared<PhTextComponent2d>();
  text->setFont(
      PhRef<PhFontResource>(std::static_pointer_cast<PhFontResource>(font)));
  text->setFontSize(40);
  text->setText("Hello");
  node.addComponent(text);

  PhTextLayout layout = phLayoutText(font->face(), "Hello");
  EXPECT_NEAR(node.size().x(), layout.width * 40.0f, 0.01f);
  EXPECT_NEAR(node.size().y(), layout.height * 40.0f, 0.01f);

  text->setText("Hello Phantom");
  layout = phLayoutText(font->face(), "Hello Phantom");
  EXPECT_NEAR(node.size().x(), layout.width * 40.0f, 0.01f);
  EXPECT_NEAR(node.size().y(), layout.height * 40.0f, 0.01f);

  text->setFontSize(20);
  EXPECT_NEAR(node.size().x(), layout.width * 20.0f, 0.01f);
  EXPECT_NEAR(node.size().y(), layout.height * 20.0f, 0.01f);
}

TEST(PhTextComponent2dTest, MultilineContentTracksLineSpacing) {
  const std::string fontPath = findFont();
  if (fontPath.empty())
    GTEST_SKIP() << "no TrueType font available on host";

  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(fontPath);

  PhNode2d node("Text");
  auto text = std::make_shared<PhTextComponent2d>();
  text->setFont(
      PhRef<PhFontResource>(std::static_pointer_cast<PhFontResource>(font)));
  text->setText("One\nTwo");
  node.addComponent(text);

  const float originalHeight = node.size().y();
  text->setLineSpacing(2.0f);
  PhTextLayout layout =
      phLayoutText(font->face(), "One\nTwo", PhTextAlign::Left, 2.0f);
  EXPECT_GT(node.size().y(), originalHeight);
  EXPECT_NEAR(node.size().y(),
              layout.height * static_cast<float>(text->getFontSize()), 0.01f);
}

TEST(PhTextComponent2dTest, ComponentChangesNotifyOwningNode) {
  PhNode2d node("Text");
  auto text = std::make_shared<PhTextComponent2d>();
  node.addComponent(text);

  const uint64_t attachedRevision = node.getPropertyRevision();
  text->setColor({0.5f, 0.5f, 0.5f, 1.0f});
  EXPECT_GT(node.getPropertyRevision(), attachedRevision);

  node.removeComponent(text.get());
  const uint64_t detachedRevision = node.getPropertyRevision();
  text->setColor({1.0f, 0.5f, 0.5f, 1.0f});
  EXPECT_EQ(node.getPropertyRevision(), detachedRevision);
}

TEST(PhNode2dTest, AddChildLoadsAndStartsWhenParentIsStarted) {
  PhNode2d root;
  root.load();
  root.start();

  auto childOwned = std::make_unique<PhNode2d>("Child");
  auto *child = childOwned.get();
  auto comp = std::make_shared<CounterComponent2d>();
  child->addComponent(comp);

  root.addChild(std::move(childOwned));

  EXPECT_EQ(comp->loadCount, 1);
  EXPECT_EQ(comp->startCount, 1);
  EXPECT_TRUE(child->isLoaded());
  EXPECT_TRUE(child->isStarted());
}

TEST(PhNode2dTest, RemoveChildStopsAndUnloadsDetachedSubtree) {
  PhNode2d root;
  auto *child = root.createChild("Child");
  auto comp = std::make_shared<CounterComponent2d>();
  child->addComponent(comp);
  root.load();
  root.start();

  auto taken = root.takeChild(child);

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(child->isStarted());
  EXPECT_FALSE(child->isLoaded());
}

TEST(PhNode2dTest, ReparentToDifferentRunningSceneRestartsSubtree) {
  PhScene2d sceneA;
  PhScene2d sceneB;
  auto nodeOwned = std::make_unique<PhNode2d>("Moved");
  auto *node = nodeOwned.get();
  auto comp = std::make_shared<CounterComponent2d>();
  node->addComponent(comp);
  sceneA.getRootNode()->addChild(std::move(nodeOwned));

  sceneA.start();
  sceneB.start();
  ASSERT_EQ(comp->loadCount, 1);
  ASSERT_EQ(comp->startCount, 1);

  node->moveTo(*sceneB.getRootNode());

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_EQ(comp->loadCount, 2);
  EXPECT_EQ(comp->startCount, 2);
  EXPECT_EQ(node->getScene(), &sceneB);
  EXPECT_TRUE(node->isLoaded());
  EXPECT_TRUE(node->isStarted());
}

TEST(PhScene2dTest, RemoveNodeSafeStopsAndUnloadsRemovedSubtree) {
  PhScene2d scene;
  auto nodeOwned = std::make_unique<PhNode2d>("Removed");
  auto *node = nodeOwned.get();
  auto comp = std::make_shared<CounterComponent2d>();
  node->addComponent(comp);
  scene.getRootNode()->addChild(std::move(nodeOwned));

  scene.start();
  ASSERT_EQ(comp->loadCount, 1);
  ASSERT_EQ(comp->startCount, 1);

  scene.removeNodeSafe(node);

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(comp->isStarted());
  EXPECT_FALSE(comp->isLoaded());
}

TEST(PhScene2dTest, DestructorStopsAndUnloadsRunningScene) {
  auto scene = std::make_unique<PhScene2d>();
  auto nodeOwned = std::make_unique<PhNode2d>("Owned");
  auto *node = nodeOwned.get();
  auto comp = std::make_shared<CounterComponent2d>();
  node->addComponent(comp);
  scene->getRootNode()->addChild(std::move(nodeOwned));

  scene->start();
  ASSERT_EQ(comp->loadCount, 1);
  ASSERT_EQ(comp->startCount, 1);

  scene.reset();

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(comp->isStarted());
  EXPECT_FALSE(comp->isLoaded());
}

TEST(PhScene2dArchiveTest, LoadSceneDeletesExistingRootChildren) {
  CountingNode2d::destroyed = 0;
  PhScene2d scene;
  scene.getRootNode()->addChild(std::make_unique<CountingNode2d>("Old"));

  PhScene2d emptyScene;
  const PhArchive archive = PhScene2dArchive::saveScene(emptyScene);
  ASSERT_TRUE(PhScene2dArchive::loadScene(scene, archive));

  EXPECT_EQ(CountingNode2d::destroyed, 1);
  EXPECT_EQ(scene.getRootNode()->getChildCount(), 0u);
}

TEST(PhScene2dArchiveTest, MediaPlayerPropertiesPersistTogether) {
  PhNode2d node("Media");
  auto media = std::make_shared<PhMediaPlayerComponent2d>();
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

  const PhArchive archive = PhScene2dArchive::saveNode(node);
  const PhArchive *components = archive.find("components");
  ASSERT_NE(components, nullptr);
  ASSERT_TRUE(components->isArray());
  ASSERT_EQ(components->size(), 1u);
  const PhArchive &saved = components->elements().front();

  ASSERT_NE(saved.find("source"), nullptr);
  EXPECT_EQ(saved.find("source")->asString(), source->getId());
  ASSERT_NE(saved.find("playing"), nullptr);
  EXPECT_TRUE(saved.find("playing")->asBool());
  EXPECT_NE(saved.find("crop"), nullptr);
  EXPECT_EQ(saved.find("duration"), nullptr);

  std::unique_ptr<PhNode2d> restored(PhScene2dArchive::createNode(archive));
  ASSERT_NE(restored, nullptr);
  auto *loaded = dynamic_cast<PhMediaPlayerComponent2d *>(
      restored->findComponent("MediaPlayerComponent2d"));
  ASSERT_NE(loaded, nullptr);
  EXPECT_TRUE(loaded->getLoop());
  EXPECT_FLOAT_EQ(loaded->getVolume(), 0.35f);
  EXPECT_TRUE(loaded->getMute());
  EXPECT_TRUE(loaded->isPlaying());
  EXPECT_FALSE(loaded->getPlayOnStart());
  EXPECT_TRUE(loaded->flipHorizontal());
  EXPECT_TRUE(loaded->flipVertical());
  EXPECT_FLOAT_EQ(loaded->getCropLeft(), 0.1f);
  EXPECT_FLOAT_EQ(loaded->getCropTop(), 0.2f);
  EXPECT_FLOAT_EQ(loaded->getCropRight(), 0.3f);
  EXPECT_FLOAT_EQ(loaded->getCropBottom(), 0.4f);
}

TEST(PhScene2dContentTest, AMediaPlayerReportsLiveBeforeItsFirstFrame) {
  PhScene2d scene;
  auto *node = scene.createNode("Media");
  auto *media = static_cast<PhMediaPlayerComponent2d *>(
      node->createComponent("MediaPlayerComponent2d"));
  ASSERT_NE(media, nullptr);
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

TEST(PhScene2dFactoryTest, CreatesNodesAndComponentsByTypeName) {
  PhScene2d scene;
  auto *node = scene.createNode("Sprite Node");
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->getParent(), scene.getRootNode());

  auto *component = dynamic_cast<PhSpriteComponent2d *>(
      node->createComponent("SpriteComponent2d"));
  ASSERT_NE(component, nullptr);
  EXPECT_EQ(node->findComponent("SpriteComponent2d"), component);
  EXPECT_EQ(scene.findObjectById(node->getId()), node);
  EXPECT_EQ(scene.findObjectById(component->getId()), component);

  auto *preset = scene.createNodeWithComponent("SpriteComponent2d");
  ASSERT_NE(preset, nullptr);
  EXPECT_EQ(preset->getName(), "Sprite");
  EXPECT_NE(preset->findComponent("SpriteComponent2d"), nullptr);

  auto *configured = scene.createNodeWithComponentProperties(
      "SpriteComponent2d", {{"flipHorizontal", true}}, "Configured");
  ASSERT_NE(configured, nullptr);
  EXPECT_EQ(configured->getName(), "Configured");
  auto *configuredComponent = dynamic_cast<PhSpriteComponent2d *>(
      configured->findComponent("SpriteComponent2d"));
  ASSERT_NE(configuredComponent, nullptr);
  EXPECT_TRUE(configuredComponent->flipHorizontal());

  // An unknown property fails the whole creation rather than leaving a
  // half-configured node behind.
  EXPECT_EQ(scene.createNodeWithComponentProperties(
                "SpriteComponent2d", {{"__missing_property__", true}}, "Bad"),
            nullptr);

  auto *sceneType = PhTypeRegistry::getTypeByName("Scene2d");
  ASSERT_NE(sceneType, nullptr);
  EXPECT_NE(sceneType->getMethod("createNode"), nullptr);
  EXPECT_NE(sceneType->getMethod("createNodeWithComponent"), nullptr);
  EXPECT_NE(sceneType->getMethod("createNodeWithComponentProperties"), nullptr);

  auto *nodeType = PhTypeRegistry::getTypeByName("Node2d");
  ASSERT_NE(nodeType, nullptr);
  EXPECT_NE(nodeType->getMethod("createChild"), nullptr);
  EXPECT_NE(nodeType->getMethod("createComponent"), nullptr);
  EXPECT_NE(nodeType->getMethod("createComponentWithProperties"), nullptr);
}

TEST(PhScene2dFactoryTest, ComponentCatalogDescribesConstructibleTypes) {
  PhScene2d scene;
  const auto names = scene.getComponentTypeNames();
  EXPECT_NE(std::find(names.begin(), names.end(), "SpriteComponent2d"),
            names.end());
  EXPECT_TRUE(std::is_sorted(names.begin(), names.end()));

  const auto described = scene.describeComponentType("SpriteComponent2d");
  EXPECT_EQ(described.at("typeName").toString(), "SpriteComponent2d");
  EXPECT_EQ(described.at("displayName").toString(), "Sprite");
  EXPECT_EQ(described.at("category").toString(), "2D");
  EXPECT_TRUE(described.at("constructible").toBool());
  auto properties = described.at("properties").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(properties);
  EXPECT_FALSE(properties->empty());

  EXPECT_TRUE(scene.describeComponentType("__missing_component__").empty());
  EXPECT_FALSE(scene.getComponentTypeCatalog().empty());

  auto *sceneType = PhTypeRegistry::getTypeByName("Scene2d");
  ASSERT_NE(sceneType, nullptr);
  EXPECT_NE(sceneType->getProperty("componentTypeNames"), nullptr);
  EXPECT_NE(sceneType->getProperty("componentTypeCatalog"), nullptr);
  EXPECT_NE(sceneType->getMethod("describeComponentType"), nullptr);
}

// A lock is a person putting a finished thing out of the way so they can work
// on what is behind it. In the viewport that has to mean the click goes through
// -- a selection you cannot move reads as the lock being broken.
namespace {

// Two overlapping layers on one canvas. The last sibling is the one in front
// (PhScene2d draws siblings back to front), so `front` is added last.
struct PickFixture {
  PhScene2d scene;
  PhNode2d *canvas = nullptr;
  PhNode2d *front = nullptr;
  PhNode2d *back = nullptr;

  PickFixture() {
    canvas = scene.getRootNode()->addChild(std::make_unique<PhNode2d>("Canvas"));
    canvas->setSize({1000.0f, 1000.0f});
    canvas->addComponent(std::make_shared<PhCanvasComponent2d>());
    back = addLayer("Back");
    front = addLayer("Front");
  }

  PhNode2d *addLayer(const char *name) {
    auto *node = canvas->addChild(std::make_unique<PhNode2d>(name));
    node->setSize({200.0f, 200.0f});
    node->addComponent(std::make_shared<PhRendererComponent2d>());
    return node;
  }
};

} // namespace

TEST(PhScene2dPickTest, ALockedNodeLetsTheClickThroughToWhatIsBehindIt) {
  PickFixture f;
  EXPECT_EQ(f.scene.pickNode({0.0f, 0.0f}), f.front) << "topmost wins";

  f.front->setLocked(true);
  EXPECT_EQ(f.scene.pickNode({0.0f, 0.0f}), f.back)
      << "the pick carries on past the lock";

  f.back->setLocked(true);
  EXPECT_EQ(f.scene.pickNode({0.0f, 0.0f}), f.canvas)
      << "both layers out of the way: the surface under them answers";

  // The lock is a switch, not a door: unlocking makes it pickable again.
  f.front->setLocked(false);
  EXPECT_EQ(f.scene.pickNode({0.0f, 0.0f}), f.front);
}

// A marquee dragged across a canvas is after what is in it: the layers it
// touches, and the canvas only when it is wholly inside.
TEST(PhScene2dPickTest, AMarqueeTakesTheLayersItTouchesButNotTheCanvas) {
  PickFixture f;
  EXPECT_EQ(f.scene.pickNodesInRect({-50.0f, -50.0f}, {50.0f, 50.0f}),
            (std::vector<PhNode2d *>{f.front, f.back}))
      << "topmost first";
  // Just touching the layers' edge (they span -100..100).
  EXPECT_EQ(f.scene.pickNodesInRect({99.0f, 99.0f}, {300.0f, 300.0f}).size(),
            2u);
  EXPECT_TRUE(
      f.scene.pickNodesInRect({150.0f, 150.0f}, {300.0f, 300.0f}).empty());
  EXPECT_EQ(f.scene.pickNodesInRect({-600.0f, -600.0f}, {600.0f, 600.0f}),
            (std::vector<PhNode2d *>{f.front, f.back, f.canvas}));
}

TEST(PhScene2dPickTest, AMarqueeMeetsARotatedLayerWhereItIs) {
  PickFixture f;
  // A thin bar turned 45 degrees: its bounding box would reach the corner, the
  // bar itself does not.
  f.front->setSize({400.0f, 10.0f});
  f.front->setRotation(45.0f);
  f.back->setLocked(true);
  EXPECT_TRUE(
      f.scene.pickNodesInRect({120.0f, -200.0f}, {200.0f, -120.0f}).empty());
  EXPECT_EQ(f.scene.pickNodesInRect({100.0f, 100.0f}, {200.0f, 200.0f}),
            (std::vector<PhNode2d *>{f.front}));
}

// Locking a canvas puts its layers out of the way too, which is what makes a
// lock useful on a group: one switch, not one per child.
TEST(PhScene2dPickTest, ALockIsInherited) {
  PickFixture f;
  f.canvas->setLocked(true);
  EXPECT_EQ(f.scene.pickNode({0.0f, 0.0f}), nullptr);
  EXPECT_TRUE(f.scene.pickAllNodes({0.0f, 0.0f}).empty())
      << "pickAllNodes answers the same question";
}

// Siblings are stored back to front: the last one is in front. Files written
// before format 2 stored the front one first, so they are reversed as read --
// an old show must not come back with its layers stacked the other way.
TEST(PhScene2dArchiveTest, AnOlderFileKeepsItsLayersInFront) {
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() /
      ("PhScene2dArchiveTest_" +
       std::to_string(::testing::UnitTest::GetInstance()->random_seed()));
  std::filesystem::create_directories(dir);
  const std::string path = (dir / "Old.scene").string();

  PickFixture f;
  ASSERT_TRUE(PhScene2dArchive::saveToFile(f.scene, path));

  const auto names = [](const PhNode2d &parent) {
    std::vector<std::string> out;
    for (auto *child : parent.getChildren())
      out.push_back(child->getName());
    return out;
  };
  const auto canvasOf = [](const PhScene2d &scene) -> const PhNode2d & {
    return *scene.getRootNode()->getChild(0);
  };

  PhScene2d current;
  ASSERT_TRUE(PhScene2dArchive::loadFromFile(current, path));
  EXPECT_EQ(names(canvasOf(current)),
            (std::vector<std::string>{"Back", "Front"}))
      << "a file of this version reads as written";

  // The same scene as an older engine wrote it: front first.
  std::optional<PhArchive> document =
      PhArchiveFile::read(path, PhArchive::Format::YAML);
  ASSERT_TRUE(document);
  (*document)[PhArchiveFile::VersionKey] = PhArchive(int64_t{1});
  auto &children = (*document)["nodes"].elements().front()["children"];
  std::reverse(children.elements().begin(), children.elements().end());
  {
    std::ofstream out(path, std::ios::trunc);
    out << document->dump(PhArchive::Format::YAML);
  }

  PhScene2d old;
  ASSERT_TRUE(PhScene2dArchive::loadFromFile(old, path));
  EXPECT_EQ(names(canvasOf(old)), (std::vector<std::string>{"Back", "Front"}))
      << "the layer that was in front is still in front";

  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

// An editor-only node (a drop preview) is never drawn into a canvas, and so
// never reaches an output; the editor's view finds it to draw it itself.
TEST(PhScene2dTest, AnEditorOnlyNodeIsDrawnByTheEditorAlone) {
  PhNode2d canvas("Canvas");
  auto layerOwned = std::make_unique<PhNode2d>("Layer");
  auto *layer = layerOwned.get();
  auto previewOwned = std::make_unique<PhNode2d>("Preview");
  auto *preview = previewOwned.get();
  preview->setFlag(PhNode2dFlag::EditorOnly);
  auto *item = preview->addChild(std::make_unique<PhNode2d>("Item"));
  canvas.addChild(std::move(layerOwned));
  canvas.addChild(std::move(previewOwned));

  std::vector<PhNode2d *> drawn;
  phCollectDrawNodes2d(&canvas, drawn);
  EXPECT_EQ(drawn, (std::vector<PhNode2d *>{layer}));

  std::vector<PhNode2d *> editorOnly;
  phCollectEditorOnlyDrawNodes2d(&canvas, editorOnly);
  EXPECT_EQ(editorOnly, (std::vector<PhNode2d *>{preview, item}));
}
