#include <PhComponent2d.hpp>
#include <PhCursor.hpp>
#include <PhEvent.hpp>
#include <PhFileFontResource.hpp>
#include <PhGizmoComponent2d.hpp>
#include <PhImageTextureResource.hpp>
#include <PhNode2d.hpp>
#include <PhScene2d.hpp>
#include <PhScene2dArchive.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhSpriteComponent2d.hpp>
#include <PhTextLayout.hpp>
#include <PhTextRendererComponent2d.hpp>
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

int fittedFontSize(const PhTextLayout &layout, const PhVector2f &size) {
  float result = std::numeric_limits<float>::max();
  if (layout.width > 1e-6f)
    result = std::min(result, size.x() / layout.width);
  if (layout.height > 1e-6f)
    result = std::min(result, size.y() / layout.height);
  return std::max(1, static_cast<int>(std::floor(result + 1e-4f)));
}

struct GizmoFixture {
  PhScene2d scene;
  PhNode2d *node = nullptr;
  std::shared_ptr<PhGizmoComponent2d> gizmo;

  GizmoFixture() {
    scene.setViewportSize(1000, 1000);
    scene.setViewZoom(1.0f);
    scene.setViewOffset(0.0f, 0.0f);

    // World origin maps to the viewport center (500, 500).
    node = new PhNode2d("Selected");
    node->setPosition({0.0f, 0.0f});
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

} // namespace

TEST(PhGizmoComponent2dTest, ResizeCursorMatchesUnrotatedHandles) {
  GizmoFixture fixture;

  EXPECT_EQ(fixture.cursorAt(450.0f, 550.0f), PhCursorShape::ResizeNESW);
  EXPECT_EQ(fixture.cursorAt(550.0f, 500.0f), PhCursorShape::ResizeH);
}

TEST(PhGizmoComponent2dTest, UnrotatedCornerCursorsIgnoreNodeAspectRatio) {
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
  scene.setViewportSize(1000, 1000);

  auto *parent = new PhNode2d("Parent");
  parent->setPosition({0.0f, 0.0f});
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

TEST(PhTextRendererComponent2dTest, ContentModeTracksTextLayoutSize) {
  const std::string fontPath = findFont();
  if (fontPath.empty())
    GTEST_SKIP() << "no TrueType font available on host";

  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(fontPath);

  PhNode2d node("Text");
  auto text = std::make_shared<PhTextRendererComponent2d>();
  text->setFont(PhSharedRef<PhFontResource>(
      std::static_pointer_cast<PhFontResource>(font)));
  text->setFontSize(40);
  text->setText("Hello");
  node.addComponent(text);

  PhTextLayout layout = phLayoutText(*font, "Hello");
  EXPECT_NEAR(node.size().x(), layout.width * 40.0f, 0.01f);
  EXPECT_NEAR(node.size().y(), layout.height * 40.0f, 0.01f);
  EXPECT_EQ(text->getSizeMode(), PhTextSizeMode::Content);

  text->setText("Hello Phantom");
  layout = phLayoutText(*font, "Hello Phantom");
  EXPECT_NEAR(node.size().x(), layout.width * 40.0f, 0.01f);
  EXPECT_NEAR(node.size().y(), layout.height * 40.0f, 0.01f);

  text->setFontSize(20);
  EXPECT_NEAR(node.size().x(), layout.width * 20.0f, 0.01f);
  EXPECT_NEAR(node.size().y(), layout.height * 20.0f, 0.01f);
}

TEST(PhTextRendererComponent2dTest, MultilineContentTracksLineSpacing) {
  const std::string fontPath = findFont();
  if (fontPath.empty())
    GTEST_SKIP() << "no TrueType font available on host";

  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(fontPath);

  PhNode2d node("Text");
  auto text = std::make_shared<PhTextRendererComponent2d>();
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

TEST(PhTextRendererComponent2dTest, ExternalResizeSwitchesToFixedMode) {
  const std::string fontPath = findFont();
  if (fontPath.empty())
    GTEST_SKIP() << "no TrueType font available on host";

  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(fontPath);

  PhNode2d node("Text");
  auto text = std::make_shared<PhTextRendererComponent2d>();
  text->setFont(PhSharedRef<PhFontResource>(
      std::static_pointer_cast<PhFontResource>(font)));
  text->setText("Auto");
  node.addComponent(text);

  const PhTextLayout initialLayout = phLayoutText(*font, "Auto");
  node.setSize({500.0f, 200.0f});
  EXPECT_EQ(text->getSizeMode(), PhTextSizeMode::Fixed);
  EXPECT_EQ(text->getFontSize(),
            fittedFontSize(initialLayout, {500.0f, 200.0f}));

  text->setText("This no longer changes the node size");
  EXPECT_FLOAT_EQ(node.size().x(), 500.0f);
  EXPECT_FLOAT_EQ(node.size().y(), 200.0f);
  const PhTextLayout changedLayout =
      phLayoutText(*font, "This no longer changes the node size");
  EXPECT_EQ(text->getFontSize(),
            fittedFontSize(changedLayout, {500.0f, 200.0f}));

  text->setSizeMode(PhTextSizeMode::Content);
  EXPECT_NE(node.size().x(), 500.0f);
  EXPECT_NE(node.size().y(), 200.0f);
}

TEST(PhTextRendererComponent2dTest, FixedModeRoundTripsWithNodeSize) {
  PhNode2d node("Text");
  node.setSize({321.0f, 123.0f});
  auto text = std::make_shared<PhTextRendererComponent2d>();
  text->setSizeMode(PhTextSizeMode::Fixed);
  text->setText("Fixed");
  node.addComponent(text);

  const PhArchive archive = PhScene2dArchive::saveNode(node);
  std::unique_ptr<PhNode2d> restored(PhScene2dArchive::createNode(archive));

  ASSERT_NE(restored, nullptr);
  auto *restoredText = restored->getComponent<PhTextRendererComponent2d>();
  ASSERT_NE(restoredText, nullptr);
  EXPECT_EQ(restoredText->getSizeMode(), PhTextSizeMode::Fixed);
  EXPECT_FLOAT_EQ(restored->size().x(), 321.0f);
  EXPECT_FLOAT_EQ(restored->size().y(), 123.0f);
}

TEST(PhTextRendererComponent2dTest, ComponentChangesNotifyOwningNode) {
  PhNode2d node("Text");
  auto text = std::make_shared<PhTextRendererComponent2d>();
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

TEST(PhTextRendererComponent2dTest,
     FixedModeFontSizeAccountsForNewlinesAndSpacing) {
  const std::string fontPath = findFont();
  if (fontPath.empty())
    GTEST_SKIP() << "no TrueType font available on host";

  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(fontPath);

  PhNode2d node("Text");
  auto text = std::make_shared<PhTextRendererComponent2d>();
  text->setFont(PhSharedRef<PhFontResource>(
      std::static_pointer_cast<PhFontResource>(font)));
  text->setText("Short\nA much longer line");
  node.addComponent(text);

  const PhVector2f fixedSize{240.0f, 90.0f};
  node.setSize(fixedSize);
  PhTextLayout layout = phLayoutText(*font, text->getText());
  EXPECT_EQ(text->getFontSize(), fittedFontSize(layout, fixedSize));

  const int originalFontSize = text->getFontSize();
  text->setLineSpacing(2.0f);
  layout = phLayoutText(*font, text->getText(), PhTextAlign::Left, 2.0f);
  EXPECT_EQ(text->getFontSize(), fittedFontSize(layout, fixedSize));
  EXPECT_LE(text->getFontSize(), originalFontSize);
  EXPECT_FLOAT_EQ(node.size().x(), fixedSize.x());
  EXPECT_FLOAT_EQ(node.size().y(), fixedSize.y());
}
