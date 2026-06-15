#include <PhCursor.hpp>
#include <PhEvent.hpp>
#include <PhGizmoComponent2d.hpp>
#include <PhNode2d.hpp>
#include <PhScene2d.hpp>
#include <gtest/gtest.h>
#include <memory>

namespace {

struct GizmoFixture {
  PhScene2d scene;
  PhNode2d *node = nullptr;
  std::shared_ptr<PhGizmoComponent2d> gizmo;

  GizmoFixture() {
    scene.setCanvasSize(1000, 1000);
    scene.setViewportSize(1000, 1000);
    scene.setViewZoom(1.0f);
    scene.setViewOffset(0.0f, 0.0f);

    node = new PhNode2d("Selected");
    node->setPosition({500.0f, 500.0f});
    node->setSize({100.0f, 100.0f});
    scene.getRootNode()->addChild(node);

    gizmo = std::make_shared<PhGizmoComponent2d>();
    node->addComponent(gizmo);
  }

  PhCursorShape cursorAt(float x, float y) {
    gizmo->onEvent(PhMouseMoveEvent{.x = x, .y = y, .dx = 0.0f, .dy = 0.0f});
    return gizmo->desiredCursor();
  }
};

} // namespace

TEST(PhGizmoComponent2dTest, ResizeCursorMatchesUnrotatedHandles) {
  GizmoFixture fixture;

  EXPECT_EQ(fixture.cursorAt(450.0f, 550.0f), PhCursorShape::ResizeNESW);
  EXPECT_EQ(fixture.cursorAt(550.0f, 500.0f), PhCursorShape::ResizeH);
}

TEST(PhGizmoComponent2dTest, ResizeCursorTracksNodeRotation) {
  GizmoFixture fixture;

  fixture.node->setRotation(45.0f);
  EXPECT_EQ(fixture.cursorAt(500.0f, 570.7107f), PhCursorShape::ResizeV);
  EXPECT_EQ(fixture.cursorAt(535.3553f, 464.6447f), PhCursorShape::ResizeNESW);

  fixture.node->setRotation(90.0f);
  EXPECT_EQ(fixture.cursorAt(550.0f, 550.0f), PhCursorShape::ResizeNWSE);
  EXPECT_EQ(fixture.cursorAt(500.0f, 450.0f), PhCursorShape::ResizeV);
}

TEST(PhGizmoComponent2dTest, ResizeCursorTracksParentRotation) {
  PhScene2d scene;
  scene.setCanvasSize(1000, 1000);
  scene.setViewportSize(1000, 1000);

  auto *parent = new PhNode2d("Parent");
  parent->setPosition({500.0f, 500.0f});
  parent->setRotation(90.0f);
  scene.getRootNode()->addChild(parent);

  auto *node = new PhNode2d("Selected");
  node->setPosition({0.0f, 0.0f});
  node->setSize({100.0f, 100.0f});
  parent->addChild(node);

  auto gizmo = std::make_shared<PhGizmoComponent2d>();
  node->addComponent(gizmo);
  gizmo->onEvent(
      PhMouseMoveEvent{.x = 550.0f, .y = 550.0f, .dx = 0.0f, .dy = 0.0f});

  EXPECT_EQ(gizmo->desiredCursor(), PhCursorShape::ResizeNWSE);
}
