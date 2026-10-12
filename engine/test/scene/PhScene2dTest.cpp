#include <PhCanvasComponent2d.hpp>
#include <PhCanvasControllerComponent2d.hpp>
#include <PhComponent2d.hpp>
#include <PhCursor.hpp>
#include <PhEvent.hpp>
#include <PhFileFontResource.hpp>
#include <PhImageTextureResource.hpp>
#include <PhMediaPlayerComponent2d.hpp>
#include <PhMediaResource.hpp>
#include <PhMediaSource.hpp>
#include <PhNode2d.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhScene2d.hpp>
#include <PhScene2dArchive.hpp>
#include <PhSpriteComponent2d.hpp>
#include <PhTextComponent2d.hpp>
#include <PhTextLayout.hpp>
#include <PhTransformGizmoComponent2d.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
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
    node = new PhNode2d("Selected");
    node->setPosition({0.0f, 0.0f});
    node->setSize({100.0f, 100.0f});
    scene.getRootNode()->addChild(node);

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

  auto *parent = new PhNode2d("Parent");
  parent->setPosition({0.0f, 0.0f});
  parent->setRotation(90.0f);
  scene.getRootNode()->addChild(parent);

  auto *node = new PhNode2d("Selected");
  node->setPosition({0.0f, 0.0f});
  node->setSize({100.0f, 100.0f});
  parent->addChild(node);

  auto gizmo = std::make_shared<PhTransformGizmoComponent2d>();
  node->addComponent(gizmo);
  gizmo->onEvent(
      PhMouseMoveEvent{.x = 550.0f, .y = 550.0f, .dx = 0.0f, .dy = 0.0f});

  EXPECT_EQ(gizmo->desiredCursor(), PhCursorShape::ResizeNWSE);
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
  sprite->setTexture(PhSharedRef<PhTextureResource>(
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

TEST(PhTextComponent2dTest, ContentModeTracksTextLayoutSize) {
  const std::string fontPath = findFont();
  if (fontPath.empty())
    GTEST_SKIP() << "no TrueType font available on host";

  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(fontPath);

  PhNode2d node("Text");
  auto text = std::make_shared<PhTextComponent2d>();
  text->setFont(PhSharedRef<PhFontResource>(
      std::static_pointer_cast<PhFontResource>(font)));
  text->setFontSize(40);
  text->setText("Hello");
  node.addComponent(text);

  PhTextLayout layout = phLayoutText(*font, "Hello");
  EXPECT_NEAR(node.size().x(), layout.width * 40.0f, 0.01f);
  EXPECT_NEAR(node.size().y(), layout.height * 40.0f, 0.01f);

  text->setText("Hello Phantom");
  layout = phLayoutText(*font, "Hello Phantom");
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
  text->setFont(PhSharedRef<PhFontResource>(
      std::static_pointer_cast<PhFontResource>(font)));
  text->setText("One\nTwo");
  node.addComponent(text);

  const float originalHeight = node.size().y();
  text->setLineSpacing(2.0f);
  PhTextLayout layout =
      phLayoutText(*font, "One\nTwo", PhTextAlign::Left, 2.0f);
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

  auto child = std::make_unique<PhNode2d>("Child");
  auto comp = std::make_shared<CounterComponent2d>();
  child->addComponent(comp);

  root.addChild(child.get());

  EXPECT_EQ(comp->loadCount, 1);
  EXPECT_EQ(comp->startCount, 1);
  EXPECT_TRUE(child->isLoaded());
  EXPECT_TRUE(child->isStarted());
}

TEST(PhNode2dTest, RemoveChildStopsAndUnloadsDetachedSubtree) {
  PhNode2d root;
  auto child = std::make_unique<PhNode2d>("Child");
  auto comp = std::make_shared<CounterComponent2d>();
  child->addComponent(comp);
  root.addChild(child.get());
  root.load();
  root.start();

  root.removeChild(child.get());

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(child->isStarted());
  EXPECT_FALSE(child->isLoaded());
}

TEST(PhNode2dTest, ReparentToDifferentRunningSceneRestartsSubtree) {
  PhScene2d sceneA;
  PhScene2d sceneB;
  auto *node = new PhNode2d("Moved");
  auto comp = std::make_shared<CounterComponent2d>();
  node->addComponent(comp);
  sceneA.getRootNode()->addChild(node);

  sceneA.start();
  sceneB.start();
  ASSERT_EQ(comp->loadCount, 1);
  ASSERT_EQ(comp->startCount, 1);

  sceneB.getRootNode()->addChild(node);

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
  auto *node = new PhNode2d("Removed");
  auto comp = std::make_shared<CounterComponent2d>();
  node->addComponent(comp);
  scene.getRootNode()->addChild(node);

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
  auto *node = new PhNode2d("Owned");
  auto comp = std::make_shared<CounterComponent2d>();
  node->addComponent(comp);
  scene->getRootNode()->addChild(node);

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
  scene.getRootNode()->addChild(new CountingNode2d("Old"));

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
  media->setSource(std::static_pointer_cast<PhMediaResource>(source));
  media->setLoop(true);
  media->setVolume(0.35f);
  media->setMute(true);
  media->setPlaying(true);
  media->setPlayOnStart(false);
  media->setFlipHorizontal(true);
  media->setFlipVertical(true);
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
}

TEST(PhScene2dContentTest, AMediaPlayerReportsLiveBeforeItsFirstFrame) {
  PhScene2d scene;
  auto *node = scene.createNode("Media");
  auto *media = static_cast<PhMediaPlayerComponent2d *>(
      node->createComponent("MediaPlayerComponent2d"));
  ASSERT_NE(media, nullptr);
  EXPECT_FALSE(scene.hasLiveContent());

  auto source = std::make_shared<EmptyMediaResource>();
  media->setSource(std::static_pointer_cast<PhMediaResource>(source));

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

// Two overlapping layers on one canvas. Sibling index 0 is the one in front
// (PhScene2d draws siblings front-to-back), so `front` is added first.
struct PickFixture {
  PhScene2d scene;
  PhNode2d *canvas = nullptr;
  PhNode2d *front = nullptr;
  PhNode2d *back = nullptr;

  PickFixture() {
    canvas = new PhNode2d("Canvas");
    scene.getRootNode()->addChild(canvas);
    canvas->setSize({1000.0f, 1000.0f});
    canvas->addComponent(std::make_shared<PhCanvasComponent2d>());
    front = addLayer("Front");
    back = addLayer("Back");
  }

  PhNode2d *addLayer(const char *name) {
    auto *node = new PhNode2d(name);
    canvas->addChild(node);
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

// Locking a canvas puts its layers out of the way too, which is what makes a
// lock useful on a group: one switch, not one per child.
TEST(PhScene2dPickTest, ALockIsInherited) {
  PickFixture f;
  f.canvas->setLocked(true);
  EXPECT_EQ(f.scene.pickNode({0.0f, 0.0f}), nullptr);
  EXPECT_TRUE(f.scene.pickAllNodes({0.0f, 0.0f}).empty())
      << "pickAllNodes answers the same question";
}
