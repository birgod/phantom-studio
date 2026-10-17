#include <PhCanvasComponent2d.hpp>
#include <PhColor.hpp>
#include <PhCropEditComponent2d.hpp>
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhImage.hpp>
#include <PhImageTextureResource.hpp>
#include <PhNode2d.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhScene2d.hpp>
#include <PhScene2dRenderer.hpp>
#include <PhSpriteComponent2d.hpp>
#include <PhWarpComponent2d.hpp>
#include <gtest/gtest.h>
#include <memory>

// A crop is a rewrite of the UVs, and a wrong one still draws a picture -- just
// the wrong part of it, or the right part upside down. So each test crops down
// to patches whose colours say exactly which texels landed where.
namespace {

constexpr int kPatches = 4;      // the picture is a 4x4 grid of colours
constexpr int kPatchPixels = 16; // the uncropped layer draws each this large
constexpr int kCanvasSize = kPatches * kPatchPixels;
constexpr float kTolerance = 2.5f / 255.0f;

class PhCrop2dRender : public ::testing::Test {
protected:
  static bool _engineReady;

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
  }
};

bool PhCrop2dRender::_engineReady = false;

// Every patch its own colour, so a patch read back names the texel it came
// from. Row 0 is the top of the picture, as an image file has it.
PhColor patchColor(int x, int y) {
  const int i = y * kPatches + x;
  return PhColor(0.05f + 0.06f * static_cast<float>(i),
                 0.95f - 0.06f * static_cast<float>(i),
                 static_cast<float>(x) / 3.0f, 1.0f);
}

std::shared_ptr<PhImageTextureResource> patchTexture() {
  PhImage image(kPatches, kPatches, PhPixelFormat::RGBA8);
  for (int y = 0; y < kPatches; ++y)
    for (int x = 0; x < kPatches; ++x)
      image.setPixel(x, y, patchColor(x, y));

  auto texture = std::make_shared<PhImageTextureResource>();
  // Nearest, so a cropped edge is that texel and not a blend with the one
  // outside the crop.
  texture->setMinFilter(PhTextureFilter::Nearest);
  texture->setMagFilter(PhTextureFilter::Nearest);
  texture->pushImage(std::make_shared<PhImage>(std::move(image)));
  texture->update();
  return texture;
}

// One sprite layer filling an opaque canvas.
struct LayerFixture {
  PhScene2d scene;
  PhCanvasComponent2d *canvas = nullptr;
  PhNode2d *layer = nullptr;
  PhSpriteComponent2d *sprite = nullptr;
  PhRendererComponent2d *renderer = nullptr;
  std::shared_ptr<PhImageTextureResource> texture = patchTexture();

  explicit LayerFixture(bool sized = true) {
    const PhVector2f size{static_cast<float>(kCanvasSize),
                          static_cast<float>(kCanvasSize)};
    auto *canvasNode = new PhNode2d("Canvas");
    scene.getRootNode()->addChild(canvasNode);
    canvasNode->setSize(size);
    auto canvasComp = std::make_shared<PhCanvasComponent2d>();
    canvasComp->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas = canvasComp.get();
    canvasNode->addComponent(std::move(canvasComp));

    layer = new PhNode2d("Layer");
    canvasNode->addChild(layer);
    if (sized)
      layer->setSize(size);
    auto spriteComp = std::make_shared<PhSpriteComponent2d>();
    sprite = spriteComp.get();
    spriteComp->setTexture(PhSharedRef<PhTextureResource>(texture));
    layer->addComponent(std::move(spriteComp));
    auto rendererComp = std::make_shared<PhRendererComponent2d>();
    renderer = rendererComp.get();
    layer->addComponent(std::move(rendererComp));
  }

  void crop(float left, float top, float right, float bottom) {
    sprite->setCropLeft(left);
    sprite->setCropTop(top);
    sprite->setCropRight(right);
    sprite->setCropBottom(bottom);
  }

  bool readBack(PhImage &out) {
    int w = 0, h = 0;
    auto target = canvas->renderToTexture(w, h);
    if (!target || w <= 0 || h <= 0)
      return false;
    auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
    if (!gs || !gs->getDevice())
      return false;
    auto cb = gs->getDevice()->acquireCommandBuffer();
    if (!cb || !cb->isValid())
      return false;
    out.resize(w, h, PhImage::Format::RGBA8);
    if (!target->download(*cb, out.data()))
      return false;
    cb->submit(/*waitForIdle=*/true);
    return true;
  }
};

void expectColor(const PhImage &image, int x, int y, const PhColor &want,
                 const char *what) {
  const PhColor got = image.getPixel(x, y);
  EXPECT_NEAR(got.r, want.r, kTolerance) << what << " at " << x << "," << y;
  EXPECT_NEAR(got.g, want.g, kTolerance) << what << " at " << x << "," << y;
  EXPECT_NEAR(got.b, want.b, kTolerance) << what << " at " << x << "," << y;
}

// Inset from each corner and the middle: all of the canvas, none of an edge.
void expectFilledWith(const PhImage &image, const PhColor &want,
                      const char *what) {
  for (int x : {4, kCanvasSize / 2, kCanvasSize - 5})
    for (int y : {4, kCanvasSize / 2, kCanvasSize - 5})
      expectColor(image, x, y, want, what);
}

} // namespace

// Down to one patch, chosen off-centre both ways: patch (2, 0) is the third
// column of the top row. A crop that ran from the bottom would show (2, 3); one
// that swapped its edges would show (1, 0).
TEST_F(PhCrop2dRender, ACropShowsOnlyThePartItNames) {
  LayerFixture fixture;
  fixture.crop(0.5f, 0.0f, 0.25f, 0.75f);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  expectFilledWith(image, patchColor(2, 0), "the one patch left by the crop");
}

// A crop names part of the picture and a flip mirrors that part: it does not
// pick the mirrored part of the whole. Readback rows run bottom-up but its
// columns run as drawn, so left is left here.
TEST_F(PhCrop2dRender, AFlipMirrorsWithinTheCrop) {
  LayerFixture fixture;
  fixture.crop(0.25f, 0.0f, 0.25f, 0.75f); // patches (1, 0) and (2, 0)
  fixture.sprite->setFlipHorizontal(true);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  const int y = kCanvasSize / 2;
  expectColor(image, kCanvasSize / 4, y, patchColor(2, 0), "left, flipped");
  expectColor(image, kCanvasSize * 3 / 4, y, patchColor(1, 0),
              "right, flipped");
}

// Projection mapping puts a source on a warp, and that is where cropping a
// movie down to the part meant for one surface matters most. The warp carries
// its own UVs; the crop has to reach them.
TEST_F(PhCrop2dRender, ACropHoldsOnAWarp) {
  LayerFixture fixture;
  auto warp = std::make_shared<PhWarpComponent2d>();
  auto *warpRaw = warp.get();
  fixture.layer->addComponent(std::move(warp));
  warpRaw->onUpdateContent();
  fixture.crop(0.5f, 0.0f, 0.25f, 0.75f);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  expectFilledWith(image, patchColor(2, 0), "the patch left on the warp");
}

// While cropping, the editor shows the rest of the picture faintly around the
// window -- and only around it: over the window the layer itself is drawn,
// with whatever its material does, and a copy on top would hide that. Read off
// the editor's viewport, which is where the tool draws; never a canvas.
TEST_F(PhCrop2dRender, TheCropToolShowsTheRestOfThePictureFaintly) {
  constexpr int kView = 128;
  PhScene2d scene;
  scene.setViewportSize(kView, kView);
  scene.setViewZoom(1.0f);
  scene.setViewOffset(0.0f, 0.0f);

  auto *canvasNode = new PhNode2d("Canvas");
  scene.getRootNode()->addChild(canvasNode);
  canvasNode->setSize({64.0f, 64.0f});
  auto canvas = std::make_shared<PhCanvasComponent2d>();
  canvas->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  canvasNode->addComponent(std::move(canvas));

  // The middle half of a white picture, at its own scale: the picture spans
  // world -32..32, the window -16..16 (view pixels 32..96 and 48..80).
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(PhImage::createSolid(8, 8, PhColor::White));
  texture->update();
  auto *layer = new PhNode2d("Layer");
  canvasNode->addChild(layer);
  layer->setSize({32.0f, 32.0f});
  auto sprite = std::make_shared<PhSpriteComponent2d>();
  sprite->setTexture(PhSharedRef<PhTextureResource>(
      std::static_pointer_cast<PhTextureResource>(texture)));
  sprite->setCrop({.left = 0.25f, .top = 0.25f, .right = 0.25f, .bottom = 0.25f});
  layer->addComponent(sprite);
  layer->addComponent(std::make_shared<PhRendererComponent2d>());

  PhScene2dRenderer renderer;
  renderer.setSize(kView, kView);
  renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto grey = [&](int x, int y) { return renderer.image()->getPixel(x, y).r; };

  ASSERT_TRUE(renderer.render(scene));
  ASSERT_NE(renderer.image(), nullptr);
  EXPECT_LT(grey(38, 64), 0.02f) << "cropped away, with no tool to show it";

  auto tool = std::make_shared<PhCropEditComponent2d>();
  layer->addComponent(tool);
  scene.addPriorityEventHandler(tool.get());
  ASSERT_TRUE(tool->hasTarget());
  ASSERT_TRUE(renderer.render(scene));

  // Beside, above and below the window (clear of the handles and outlines).
  for (auto [x, y] : {std::pair{38, 64}, std::pair{90, 64}, std::pair{64, 40},
                      std::pair{64, 88}})
    EXPECT_NEAR(grey(x, y), 0.4f, 0.06f) << "no faint picture at " << x << ","
                                         << y;
  EXPECT_GT(grey(64, 64), 0.98f) << "the window is the layer, untouched";
  EXPECT_LT(grey(10, 64), 0.02f) << "nothing past the picture's edge";

  scene.removePriorityEventHandler(tool.get());
}

// A layer nobody has sized takes its picture's size. Cropped, that is the size
// of what is left -- the whole frame's would stretch it.
TEST_F(PhCrop2dRender, AnUnsizedLayerTakesTheCroppedSize) {
  LayerFixture fixture(/*sized=*/false);
  fixture.crop(0.5f, 0.25f, 0.0f, 0.0f);
  fixture.renderer->onUpdateContent();

  EXPECT_FLOAT_EQ(fixture.layer->size().x(), kPatches * 0.5f);
  EXPECT_FLOAT_EQ(fixture.layer->size().y(), kPatches * 0.75f);
}
