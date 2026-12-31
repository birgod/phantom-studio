#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <memory>

#include <gtest/gtest.h>

// A canvas copies its frame into a render texture, so whatever samples a
// texture -- a 3D material most of all -- can show a 2D canvas. These check
// that the pixels arrive the way the canvas's own output shows them, at the
// texture's size and format, and that they keep arriving with no viewport open
// on the canvas: the 3D scene showing it is not looking at this one.
namespace {

constexpr const char *kScenePath = "scenes/canvas-target.scene";
constexpr int kSize = 32;
constexpr PhColor kFill{1.0f, 0.0f, 0.0f, 1.0f};

class PhCanvasTargetRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhSceneServer *_scenes = nullptr;
  std::shared_ptr<PhSceneComposite> _scene;
  PhLayer *_canvasNode = nullptr;
  PhCanvasLayerComponent *_canvas = nullptr;
  std::shared_ptr<PhRenderTextureResource> _target;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    _scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    ASSERT_NE(_scenes, nullptr);
    _scene = std::make_shared<PhSceneComposite>();

    _canvasNode =
        _scene->rootLayer()->addChild(std::make_unique<PhLayer>("Main"));
    _canvasNode->setSize(
        {static_cast<float>(kSize), static_cast<float>(kSize)});
    auto canvas = std::make_shared<PhCanvasLayerComponent>();
    _canvas = canvas.get();
    _canvasNode->addComponent(std::move(canvas));

    // Half the canvas, off-centre, so the picture is not the same upside
    // down: an orientation the copy got wrong has to show.
    auto *fill = _canvasNode->addChild(std::make_unique<PhLayer>("Fill"));
    fill->setSize({static_cast<float>(kSize), static_cast<float>(kSize) / 2});
    fill->setPosition({0.0f, static_cast<float>(kSize) / 4});
    auto renderer = std::make_shared<PhRendererLayerComponent>();
    renderer->setTint(kFill);
    fill->addComponent(std::move(renderer));

    _target = std::make_shared<PhRenderTextureResource>();
    _target->setSize(kSize, kSize);

    ASSERT_TRUE(_scenes->registerScene(kScenePath, _scene));
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kScenePath)));
  }

  void TearDown() override {
    if (!_engineReady)
      return;
    _scenes->unregisterScene(kScenePath);
    _scene.reset();
    _target.reset();
  }

  PhSceneRuntime *runtime() {
    return _scenes->findRuntimeForSceneId(_scenes->getSceneId(kScenePath))
        .get();
  }

  // An edit, the way the editor makes one: a task on the scene's runtime,
  // followed by the step that runs it.
  void edit(std::function<void()> change) {
    auto *rt = runtime();
    ASSERT_NE(rt, nullptr);
    ASSERT_TRUE(rt->runTaskSync([&](PhScene &) { change(); }));
    rt->update();
  }

  // A step with nothing asked of the scene: no task, no render request.
  void idleStep() {
    auto *rt = runtime();
    ASSERT_NE(rt, nullptr);
    rt->update();
  }

  PhImage masterImage() {
    PhImage image(kSize, kSize, PhImage::Format::RGBA8);
    auto master = _canvas->sharedGpuTexture();
    EXPECT_NE(master, nullptr) << "the canvas never rendered";
    if (!master)
      return image;
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    std::lock_guard lock(PhGpuServer::renderMutex());
    auto cb = gs->device()->acquireCommandBuffer();
    EXPECT_TRUE(phDownload8Bits(*cb, *master, image.data()));
    return image;
  }
};

bool PhCanvasTargetRender::_engineReady = false;

} // namespace

// The runtime keeps the texture current by itself: nothing renders this scene,
// no viewport, no output, and the canvas's frame still lands in the texture.
TEST_F(PhCanvasTargetRender, TheFrameReachesTheTextureWithNoViewOpen) {
  edit([&] { _canvas->setTargetTexture(_target); });

  auto image = _target->acquireImage();
  if (!image)
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_EQ(image->width(), kSize);

  int red = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      if (image->getPixel(x, y).r > 0.9f)
        ++red;
  EXPECT_GT(red, kSize * kSize / 4) << "the canvas's frame did not arrive";
  EXPECT_LT(red, kSize * kSize * 3 / 4) << "more arrived than was drawn";
}

// ⚠️ The way up is the canvas's own: the texture holds what an output of the
// canvas shows, not that picture mirrored. A copy that flipped it would put
// every canvas on a 3D surface upside down.
TEST_F(PhCanvasTargetRender, TheTextureIsTheCanvasTheRightWayUp) {
  edit([&] { _canvas->setTargetTexture(_target); });

  auto image = _target->acquireImage();
  if (!image)
    GTEST_SKIP() << "offscreen render unavailable";
  const PhImage master = masterImage();

  const int top = kSize / 8;
  const int bottom = kSize - 1 - kSize / 8;
  ASSERT_NE(master.getPixel(kSize / 2, top).r > 0.5f,
            master.getPixel(kSize / 2, bottom).r > 0.5f)
      << "the test picture is the same upside down, so it proves nothing";
  for (int y : {top, kSize / 2 - 2, kSize / 2 + 2, bottom})
    EXPECT_NEAR(image->getPixel(kSize / 2, y).r,
                master.getPixel(kSize / 2, y).r, 0.05f)
        << "row " << y << " differs from the canvas";
}

// The texture keeps its own size and format: the canvas is stretched over it
// and converted, so a material reading it 0..1 sees the whole canvas.
TEST_F(PhCanvasTargetRender, TheCopyFillsATextureOfAnotherSizeAndFormat) {
  _target->setSize(kSize * 4, kSize);
  _target->setFormat(PhRenderTextureFormat::RGBA16F);
  edit([&] { _canvas->setTargetTexture(_target); });

  auto image = _target->acquireImage();
  if (!image)
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_EQ(image->width(), kSize * 4);
  ASSERT_EQ(image->height(), kSize);
  EXPECT_EQ(_target->colorTarget()->format(), PhGpuTextureFormat::RGBA16F);

  const PhImage master = masterImage();
  for (int y : {kSize / 8, kSize / 2, kSize - 1 - kSize / 8})
    for (int x : {1, kSize * 2, kSize * 4 - 2})
      EXPECT_NEAR(image->getPixel(x, y).r, master.getPixel(x / 4, y).r, 0.1f)
          << "at " << x << "," << y;
}

// A texture rebuilt while the canvas holds still -- resized in the editor, say
// -- gets the frame again, without the canvas drawing anything new.
TEST_F(PhCanvasTargetRender, ARebuiltTextureGetsTheFrameAgain) {
  edit([&] { _canvas->setTargetTexture(_target); });
  if (!_target->acquireImage())
    GTEST_SKIP() << "offscreen render unavailable";

  _target->setSize(kSize * 2, kSize * 2);
  idleStep();

  auto image = _target->acquireImage();
  ASSERT_TRUE(image && image->isValid());
  ASSERT_EQ(image->width(), kSize * 2);
  int red = 0;
  for (int y = 0; y < kSize * 2; ++y)
    for (int x = 0; x < kSize * 2; ++x)
      if (image->getPixel(x, y).r > 0.9f)
        ++red;
  EXPECT_GT(red, 0) << "the rebuilt texture stayed empty";
}

// With mipmaps the target carries a whole chain, down to 1x1, and the frame
// still lands in the level everything reads at full size.
TEST_F(PhCanvasTargetRender, MipmapsGiveTheTargetAWholeChain) {
  _target->setSize(kSize * 4, kSize);
  _target->setMipmaps(true);
  edit([&] { _canvas->setTargetTexture(_target); });

  auto image = _target->acquireImage();
  if (!image)
    GTEST_SKIP() << "offscreen render unavailable";
  // 128 wide: 128, 64, 32, 16, 8, 4, 2, 1.
  EXPECT_EQ(_target->colorTarget()->mipLevels(), 8u);

  const PhImage master = masterImage();
  for (int y : {kSize / 8, kSize / 2, kSize - 1 - kSize / 8})
    EXPECT_NEAR(image->getPixel(kSize * 2, y).r,
                master.getPixel(kSize / 2, y).r, 0.1f)
        << "row " << y;
}

// Turning them off again rebuilds the target as a single level, and it is
// filled again without the canvas drawing anything new.
TEST_F(PhCanvasTargetRender, TurningMipmapsOffRebuildsASingleLevel) {
  _target->setMipmaps(true);
  edit([&] { _canvas->setTargetTexture(_target); });
  if (!_target->acquireImage())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(_target->colorTarget()->mipLevels(), 1u);

  _target->setMipmaps(false);
  idleStep();

  auto image = _target->acquireImage();
  ASSERT_TRUE(image && image->isValid());
  EXPECT_EQ(_target->colorTarget()->mipLevels(), 1u);
  int red = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      if (image->getPixel(x, y).r > 0.9f)
        ++red;
  EXPECT_GT(red, 0) << "the rebuilt texture stayed empty";
}

// A canvas's colour is premultiplied and a texture's is not: whatever shows the
// texture scales it by its alpha.
TEST_F(PhCanvasTargetRender, AClearCanvasArrivesAsAStraightPicture) {
  for (const auto format :
       {PhRenderTextureFormat::RGBA8, PhRenderTextureFormat::RGBA16F}) {
    _target->setFormat(format);
    edit([&] {
      _canvas->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
      _canvasNode->getChild(0)->setOpacity(0.5f);
      _canvas->setTargetTexture(_target);
    });
    auto image = _target->acquireImage();
    if (!image)
      GTEST_SKIP() << "offscreen render unavailable";
    const PhColor top = image->getPixel(kSize / 2, kSize / 8);
    const PhColor bottom = image->getPixel(kSize / 2, kSize - 1 - kSize / 8);
    const PhColor &filled = top.a > bottom.a ? top : bottom;
    const PhColor &clear = top.a > bottom.a ? bottom : top;
    // A float texture is toned down to be read back; still premultiplied, it
    // would come out near a half.
    EXPECT_NEAR(filled.r, 1.0f, 0.05f);
    EXPECT_NEAR(filled.a, 0.5f, 0.01f);
    EXPECT_NEAR(clear.a, 0.0f, 0.01f);
  }
}

// Taking the texture away stops the copies, and leaves the canvas as it was.
TEST_F(PhCanvasTargetRender, ClearingTheTargetLeavesTheCanvasAlone) {
  edit([&] { _canvas->setTargetTexture(_target); });
  edit([&] { _canvas->setTargetTexture({}); });
  EXPECT_FALSE(_scene->hasCanvasTargets());
  EXPECT_FALSE(_canvas->targetTexture());
}

// A 3D surface showing the texture has to keep redrawing: the canvas changes
// on its own clock, and nothing in the 3D scene changes with it.
TEST(PhCanvasTargetLiveness, AMaterialShowingARenderTextureIsLive) {
  auto target = std::make_shared<PhRenderTextureResource>();
  EXPECT_TRUE(target->isLive());

  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  EXPECT_FALSE(material->hasLiveTexture());
  material->setBaseColorMap(PhRef<PhTextureResource>(target));
  EXPECT_TRUE(material->hasLiveTexture());

  PhMeshRendererComponent3d renderer;
  EXPECT_FALSE(renderer.hasLiveContent());
  renderer.setMaterialAt(0, material);
  EXPECT_TRUE(renderer.hasLiveContent());
}
