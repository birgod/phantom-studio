#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <os/PhFilePath.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhSpriteSheetResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/PhSceneCompositeRenderer.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhCropEditLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>
#include <scene/composite/components/PhWarpLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>

#include <gtest/gtest.h>

// A crop is a rewrite of the UVs, and a wrong one still draws a picture -- just
// the wrong part of it, or the right part upside down. So each test crops down
// to patches whose colours say exactly which texels landed where.
namespace {

constexpr int kPatches = 4;      // the picture is a 4x4 grid of colours
constexpr int kPatchPixels = 16; // the uncropped layer draws each this large
constexpr int kCanvasSize = kPatches * kPatchPixels;
constexpr float kTolerance = 2.5f / 255.0f;

class PhLayerCropRender : public ::testing::Test {
protected:
  static bool _engineReady;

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
  }
};

bool PhLayerCropRender::_engineReady = false;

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
  PhSceneComposite scene;
  PhCanvasLayerComponent *canvas = nullptr;
  PhLayer *layer = nullptr;
  PhSpriteLayerComponent *sprite = nullptr;
  PhRendererLayerComponent *renderer = nullptr;
  std::shared_ptr<PhImageTextureResource> texture = patchTexture();

  explicit LayerFixture(bool sized = true) {
    const PhVector2f size{static_cast<float>(kCanvasSize),
                          static_cast<float>(kCanvasSize)};
    auto *canvasLayer =
        scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvasLayer->setSize(size);
    auto canvasComp = std::make_shared<PhCanvasLayerComponent>();
    canvasComp->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas = canvasComp.get();
    canvasLayer->addComponent(std::move(canvasComp));

    layer = canvasLayer->addChild(std::make_unique<PhLayer>("Layer"));
    if (sized)
      layer->setSize(size);
    auto spriteComp = std::make_shared<PhSpriteLayerComponent>();
    sprite = spriteComp.get();
    spriteComp->setTexture(PhRef<PhTextureResource>(texture));
    layer->addComponent(std::move(spriteComp));
    auto rendererComp = std::make_shared<PhRendererLayerComponent>();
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
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device())
      return false;
    auto cb = gs->device()->acquireCommandBuffer();
    if (!cb || !cb->isValid())
      return false;
    out.resize(w, h, PhImage::Format::RGBA8);
    if (!phDownload8Bits(*cb, *target, out.data()))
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
TEST_F(PhLayerCropRender, ACropShowsOnlyThePartItNames) {
  LayerFixture fixture;
  fixture.crop(0.5f, 0.0f, 0.25f, 0.75f);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  expectFilledWith(image, patchColor(2, 0), "the one patch left by the crop");
}

// A crop names part of the picture and a flip mirrors that part: it does not
// pick the mirrored part of the whole. Readback rows run bottom-up but its
// columns run as drawn, so left is left here.
TEST_F(PhLayerCropRender, AFlipMirrorsWithinTheCrop) {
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
TEST_F(PhLayerCropRender, ACropHoldsOnAWarp) {
  LayerFixture fixture;
  auto warp = std::make_shared<PhWarpLayerComponent>();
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
TEST_F(PhLayerCropRender, TheCropToolShowsTheRestOfThePictureFaintly) {
  constexpr int kView = 128;
  PhSceneComposite scene;
  scene.setViewportSize(kView, kView);
  scene.setViewZoom(1.0f);
  scene.setViewOffset(0.0f, 0.0f);

  auto *canvasLayer =
      scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  canvasLayer->setSize({64.0f, 64.0f});
  auto canvas = std::make_shared<PhCanvasLayerComponent>();
  canvas->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  canvasLayer->addComponent(std::move(canvas));

  // The middle half of a white picture, at its own scale: the picture spans
  // world -32..32, the window -16..16 (view pixels 32..96 and 48..80).
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(PhImage::createSolid(8, 8, PhColor::White));
  texture->update();
  auto *layer = canvasLayer->addChild(std::make_unique<PhLayer>("Layer"));
  layer->setSize({32.0f, 32.0f});
  auto sprite = std::make_shared<PhSpriteLayerComponent>();
  sprite->setTexture(PhRef<PhTextureResource>(
      std::static_pointer_cast<PhTextureResource>(texture)));
  sprite->setCrop(
      {.left = 0.25f, .top = 0.25f, .right = 0.25f, .bottom = 0.25f});
  layer->addComponent(sprite);
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());

  PhSceneCompositeRenderer renderer;
  renderer.setSize(kView, kView);
  renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto grey = [&](int x, int y) { return renderer.image()->getPixel(x, y).r; };

  ASSERT_TRUE(renderer.render(scene));
  ASSERT_NE(renderer.image(), nullptr);
  EXPECT_LT(grey(38, 64), 0.02f) << "cropped away, with no tool to show it";

  auto tool = std::make_shared<PhCropEditLayerComponent>();
  layer->addComponent(tool);
  scene.addPriorityEventHandler(tool.get());
  ASSERT_TRUE(tool->hasTarget());
  ASSERT_TRUE(renderer.render(scene));

  // Beside, above and below the window (clear of the handles and outlines).
  for (auto [x, y] : {std::pair{38, 64}, std::pair{90, 64}, std::pair{64, 40},
                      std::pair{64, 88}})
    EXPECT_NEAR(grey(x, y), 0.4f, 0.06f)
        << "no faint picture at " << x << "," << y;
  EXPECT_GT(grey(64, 64), 0.98f) << "the window is the layer, untouched";
  EXPECT_LT(grey(10, 64), 0.02f) << "nothing past the picture's edge";

  scene.removePriorityEventHandler(tool.get());
}

// A layer nobody has sized takes its picture's size. Cropped, that is the size
// of what is left -- the whole frame's would stretch it.
TEST_F(PhLayerCropRender, AnUnsizedLayerTakesTheCroppedSize) {
  LayerFixture fixture(/*sized=*/false);
  fixture.crop(0.5f, 0.25f, 0.0f, 0.0f);
  fixture.renderer->onUpdateContent();

  EXPECT_FLOAT_EQ(fixture.layer->size().x(), kPatches * 0.5f);
  EXPECT_FLOAT_EQ(fixture.layer->size().y(), kPatches * 0.75f);
}

// One picture of a sheet, enlarged with a filter that mixes neighbours: up to
// its very edges there is nothing of the ones around it.
TEST_F(PhLayerCropRender, ASheetShowsOnePictureAndNothingOfTheNext) {
  LayerFixture fixture;
  fixture.texture->setMinFilter(PhTextureFilter::Linear);
  fixture.texture->setMagFilter(PhTextureFilter::Linear);
  fixture.texture->update();
  fixture.sprite->setColumns(kPatches);
  fixture.sprite->setRows(kPatches);
  fixture.sprite->setFrame(2 * kPatches + 1);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  expectFilledWith(image, patchColor(1, 2), "the second of the third row");
  for (int x : {0, kCanvasSize / 2, kCanvasSize - 1})
    for (int y : {0, kCanvasSize / 2, kCanvasSize - 1})
      expectColor(image, x, y, patchColor(1, 2), "the edge");
}

// A layer nobody has sized is as large as one picture of the sheet.
TEST_F(PhLayerCropRender, AnUnsizedLayerTakesTheSizeOfOnePictureOfASheet) {
  LayerFixture fixture(/*sized=*/false);
  fixture.sprite->setColumns(2);
  fixture.sprite->setRows(4);
  fixture.renderer->onUpdateContent();

  EXPECT_FLOAT_EQ(fixture.layer->size().x(), kPatches / 2.0f);
  EXPECT_FLOAT_EQ(fixture.layer->size().y(), kPatches / 4.0f);
}

// A picture whose empty edges a packer trimmed off is where it was before, and
// what is not in the sheet is empty. Flipped and cropped as if it were whole.
TEST_F(PhLayerCropRender, ATrimmedPictureStaysInItsPlace) {
  LayerFixture fixture(/*sized=*/false);
  // Of four by four, the left two in the third row: (1, 1) and (2, 1) here.
  const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "ph-trimmed-sheet.json";
  std::ofstream(path) << R"({"frames": [{"filename": "a",
    "frame": {"x": 1, "y": 1, "w": 2, "h": 1}, "trimmed": true,
    "spriteSourceSize": {"x": 0, "y": 2, "w": 2, "h": 1},
    "sourceSize": {"w": 4, "h": 4}}], "meta": {"size": {"w": 4, "h": 4}}})";
  auto sheet = std::make_shared<PhSpriteSheetResource>();
  sheet->loadSource(PhFilePath::toUtf8(path));
  sheet->load();
  std::error_code error;
  std::filesystem::remove(path, error);
  ASSERT_EQ(sheet->frameCount(), 1) << sheet->status().message;
  fixture.sprite->setSheet(PhRef<PhSpriteSheetResource>(sheet));

  fixture.renderer->onUpdateContent();
  EXPECT_FLOAT_EQ(fixture.layer->size().x(), 4.0f) << "with what was trimmed";
  EXPECT_FLOAT_EQ(fixture.layer->size().y(), 4.0f);
  fixture.layer->setSize({static_cast<float>(kCanvasSize), kCanvasSize});

  // What is seen, patch by patch: of the texture's second row, or nothing.
  const auto expect = [&](std::array<int, 4> row, int at, const char *what) {
    fixture.scene.beginRenderEpoch(); // a canvas is drawn once in one
    PhImage image;
    ASSERT_TRUE(fixture.readBack(image));
    for (int y = 0; y < kPatches; ++y)
      for (int x = 0; x < kPatches; ++x) {
        const int patch = y == at ? row[static_cast<size_t>(x)] : -1;
        expectColor(image, x * kPatchPixels + kPatchPixels / 2,
                    y * kPatchPixels + kPatchPixels / 2,
                    patch < 0 ? PhColor(0.0f, 0.0f, 0.0f, 1.0f)
                              : patchColor(patch, 1),
                    what);
      }
  };
  expect({1, 2, -1, -1}, 2, "as it is");
  fixture.sprite->setFlipHorizontal(true);
  expect({-1, -1, 2, 1}, 2, "mirrored");
  fixture.sprite->setFlipVertical(true);
  expect({-1, -1, 2, 1}, 1, "and upside down");
  fixture.sprite->setFlipHorizontal(false);
  fixture.sprite->setFlipVertical(false);
  fixture.crop(0.25f, 0.5f, 0.5f, 0.25f); // the second patch of the row alone
  fixture.scene.beginRenderEpoch();
  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  expectFilledWith(image, patchColor(2, 1), "cropped to one patch");
  fixture.crop(0.5f, 0.0f, 0.0f, 0.0f); // none of it
  expect({-1, -1, -1, -1}, 0, "cropped away");
}
