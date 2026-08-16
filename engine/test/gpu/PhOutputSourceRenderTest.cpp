#include <PhCanvasComponent2d.hpp>
#include <PhColor.hpp>
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhImage.hpp>
#include <PhNode2d.hpp>
#include <PhOutputScene.hpp>
#include <PhOutputSourceComponent2d.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhScene2d.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhScreenComponent2d.hpp>
#include <PhTextureResource.hpp>
#include <gtest/gtest.h>
#include <memory>

// Routing points one way: the output scene names a canvas in a content scene,
// and the content scene holds nothing pointing back. These check that the
// reference actually carries pixels across -- a screen showing what another
// scene drew, with nothing copied on the way.
namespace {

constexpr const char *kContentPath = "scenes/show.scene";
constexpr const char *kVenuePath = "output/venue.scene";
constexpr int kCanvasSize = 32;
constexpr PhColor kFill{1.0f, 0.0f, 0.0f, 1.0f};

class PhOutputSourceRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhSceneServer *_scenes = nullptr;
  std::shared_ptr<PhScene2d> _content;
  std::shared_ptr<PhOutputScene> _venue;
  std::string _contentCanvasId;
  PhScreenComponent2d *_screen = nullptr;
  PhOutputSourceComponent2d *_source = nullptr;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    _scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
    ASSERT_NE(_scenes, nullptr);

    // The programme: a canvas with something on it.
    _content = std::make_shared<PhScene2d>();
    auto *canvasNode = new PhNode2d("Main");
    _content->getRootNode()->addChild(canvasNode);
    canvasNode->setSize(
        {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
    canvasNode->addComponent(std::make_shared<PhCanvasComponent2d>());
    _contentCanvasId = canvasNode->getId();

    auto *fill = new PhNode2d("Fill");
    canvasNode->addChild(fill);
    fill->setSize(
        {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
    auto renderer = std::make_shared<PhRendererComponent2d>();
    renderer->setTint(kFill);
    fill->addComponent(std::move(renderer));
    ASSERT_TRUE(_scenes->registerScene(kContentPath, _content));

    // The venue: a screen with a source on it naming that canvas.
    _venue = std::make_shared<PhOutputScene>();
    auto *screenNode = new PhNode2d("Projector L");
    _venue->getRootNode()->addChild(screenNode);
    screenNode->setSize(
        {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
    auto screen = std::make_shared<PhScreenComponent2d>();
    _screen = screen.get();
    screenNode->addComponent(std::move(screen));

    auto *sliceNode = new PhNode2d("Main");
    screenNode->addChild(sliceNode);
    sliceNode->setSize(
        {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
    auto source = std::make_shared<PhOutputSourceComponent2d>();
    _source = source.get();
    sliceNode->addComponent(std::move(source));
    sliceNode->addComponent(std::make_shared<PhRendererComponent2d>());
    ASSERT_TRUE(_scenes->registerScene(kVenuePath, _venue));

    // updateContent runs on loaded objects: a stopped scene still shows a
    // picture, but an unloaded one has nothing to show yet.
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kContentPath)));
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kVenuePath)));
  }

  void TearDown() override {
    if (!_engineReady)
      return;
    _scenes->unregisterScene(kVenuePath);
    _scenes->unregisterScene(kContentPath);
    _venue.reset();
    _content.reset();
  }

  // Step both scenes the way the frame loop does. The venue goes first so its
  // request is registered before the content scene draws, then again so it
  // picks the frame up.
  void stepBoth() {
    for (const char *path : {kVenuePath, kContentPath, kVenuePath}) {
      auto runtime = _scenes->getRuntimeForSceneId(_scenes->getSceneId(path));
      ASSERT_NE(runtime, nullptr);
      ASSERT_TRUE(runtime->runTaskSync([](PhScene &) {}));
      runtime->update();
    }
  }

  static PhColor centrePixelOf(PhGpuTexture &texture) {
    auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
    EXPECT_NE(gs, nullptr);
    auto cb = gs->getDevice()->acquireCommandBuffer();
    EXPECT_TRUE(cb && cb->isValid());
    PhImage image(kCanvasSize, kCanvasSize, PhImage::Format::RGBA8);
    EXPECT_TRUE(texture.download(*cb, image.data()));
    cb->submit(/*waitForIdle=*/true);
    return image.getPixel(kCanvasSize / 2, kCanvasSize / 2);
  }
};

bool PhOutputSourceRender::_engineReady = false;

} // namespace

// Naming the canvas is the whole of the routing: nobody in the content scene
// was told, and nothing there was changed.
TEST_F(PhOutputSourceRender, NamingACanvasBringsItsPixelsAcross) {
  _source->setSourceScene(kContentPath);
  _source->setSourceCanvas(_contentCanvasId);

  stepBoth();

  PhTextureResource *texture = _source->texture();
  ASSERT_NE(texture, nullptr) << "the source resolved to nothing";
  PhGpuTexture *gpu = texture->getGpuTexture();
  ASSERT_NE(gpu, nullptr) << "the canvas drew but the source shows nothing";
  EXPECT_EQ(gpu->width(), static_cast<uint32_t>(kCanvasSize));

  const PhColor pixel = centrePixelOf(*gpu);
  EXPECT_NEAR(pixel.r, kFill.r, 0.02f);
  EXPECT_NEAR(pixel.g, kFill.g, 0.02f);
  EXPECT_NEAR(pixel.b, kFill.b, 0.02f);
}

// The request is what makes the content scene draw that canvas. So a screen
// showing it is enough -- nobody has to have the content scene open in a
// viewport for the projector to have a picture.
TEST_F(PhOutputSourceRender, TheContentSceneDrawsBecauseItWasAsked) {
  _source->setSourceScene(kContentPath);
  _source->setSourceCanvas(_contentCanvasId);
  stepBoth();

  auto contentRuntime =
      _scenes->getRuntimeForSceneId(_scenes->getSceneId(kContentPath));
  ASSERT_NE(contentRuntime, nullptr);
  bool drewSomething = false;
  ASSERT_TRUE(contentRuntime->runTaskSync([&](PhScene &scene) {
    auto *scene2d = dynamic_cast<PhScene2d *>(&scene);
    ASSERT_NE(scene2d, nullptr);
    for (auto *node : scene2d->getCanvases())
      if (auto *canvas = node->getComponent<PhCanvasComponent2d>())
        drewSomething = drewSomething || canvas->getGpuTexture() != nullptr;
  }));
  EXPECT_TRUE(drewSomething);
}

// Naming a scene that is not open is not an error -- a venue is authored
// against programmes that come and go.
TEST_F(PhOutputSourceRender, AClosedSourceSceneIsEmptyRatherThanBroken) {
  _source->setSourceScene("scenes/not-open.scene");
  _source->setSourceCanvas("no-such-node");
  stepBoth();

  PhTextureResource *texture = _source->texture();
  EXPECT_TRUE(texture == nullptr || texture->getGpuTexture() == nullptr);
}

// Closing the venue must leave the programme exactly as it was: the reference
// went one way, so there is nothing in the content scene to clean up.
TEST_F(PhOutputSourceRender, ClosingTheVenueLeavesTheContentIntact) {
  _source->setSourceScene(kContentPath);
  _source->setSourceCanvas(_contentCanvasId);
  stepBoth();
  ASSERT_NE(_source->texture(), nullptr);

  _scenes->unregisterScene(kVenuePath);
  _venue.reset();
  _source = nullptr;
  _screen = nullptr;

  auto contentRuntime =
      _scenes->getRuntimeForSceneId(_scenes->getSceneId(kContentPath));
  ASSERT_NE(contentRuntime, nullptr);
  contentRuntime->update();
  ASSERT_TRUE(contentRuntime->runTaskSync([&](PhScene &scene) {
    auto *scene2d = dynamic_cast<PhScene2d *>(&scene);
    ASSERT_NE(scene2d, nullptr);
    for (auto *node : scene2d->getCanvases()) {
      auto *canvas = node->getComponent<PhCanvasComponent2d>();
      ASSERT_NE(canvas, nullptr);
      int w = 0, h = 0;
      auto master = canvas->renderToTexture(w, h);
      ASSERT_NE(master, nullptr);
      EXPECT_EQ(w, kCanvasSize);
      EXPECT_NEAR(centrePixelOf(*master).r, kFill.r, 0.02f);
    }
  }));
}
