#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhColorAdjust.hpp>
#include <render/PhColorLut.hpp>
#include <resource/color/PhColorLutResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/PhSceneCompositeArchive.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhColorAdjustLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// A colour correction is two implementations of one piece of arithmetic -- the
// shader and PhColorAdjust::apply / PhColorLut::sample -- and whether a value
// reached the shader at all, in the right slot of the right block, is only
// visible in the pixels. So each test draws a layer and reads it back.
namespace {

constexpr int kPatches = 4;      // the picture is a 4x4 grid of colours
constexpr int kPatchPixels = 16; // each drawn this large
constexpr int kCanvasSize = kPatches * kPatchPixels;
// One 8-bit step for what was read, one for what was written.
constexpr float kTolerance = 2.5f / 255.0f;

class PhLayerColorAdjustRender : public ::testing::Test {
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

bool PhLayerColorAdjustRender::_engineReady = false;

// Sixteen colours spread over the cube, none of them on a table's grid points
// and none grey, so a wrong channel, a wrong tile or a half-texel offset all
// land on different numbers.
PhColor patchColor(int x, int y) {
  const int i = y * kPatches + x;
  return PhColor(0.07f + 0.059f * static_cast<float>(i),
                 0.93f - 0.211f * static_cast<float>((i * 5) % 16) / 4.0f,
                 0.11f + 0.83f * static_cast<float>((i * 7) % 16) / 15.0f,
                 1.0f);
}

std::shared_ptr<PhImageTextureResource> patchTexture() {
  PhImage image(kPatches, kPatches, PhPixelFormat::RGBA8);
  for (int y = 0; y < kPatches; ++y)
    for (int x = 0; x < kPatches; ++x)
      image.setPixel(x, y, patchColor(x, y));

  auto texture = std::make_shared<PhImageTextureResource>();
  // One texel per patch, so the middle of a patch is that texel and nothing
  // of its neighbours.
  texture->setMinFilter(PhTextureFilter::Nearest);
  texture->setMagFilter(PhTextureFilter::Nearest);
  texture->pushImage(std::make_shared<PhImage>(std::move(image)));
  texture->update();
  return texture;
}

// One layer showing the patches, filling an opaque canvas.
struct LayerFixture {
  PhSceneComposite scene;
  PhCanvasLayerComponent *canvas = nullptr;
  PhLayer *layer = nullptr;
  PhRendererLayerComponent *renderer = nullptr;
  std::shared_ptr<PhImageTextureResource> texture = patchTexture();

  LayerFixture() {
    const PhVector2f size{static_cast<float>(kCanvasSize),
                          static_cast<float>(kCanvasSize)};
    auto *canvasLayer =
        scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvasLayer->setSize(size);
    auto canvasComp = std::make_shared<PhCanvasLayerComponent>();
    canvasComp->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas = canvasComp.get();
    canvasLayer->addComponent(std::move(canvasComp));

    layer = canvasLayer->addChild(std::make_unique<PhLayer>("Layer"));
    layer->setSize(size);
    auto sprite = std::make_shared<PhSpriteLayerComponent>();
    sprite->setTexture(PhRef<PhTextureResource>(texture));
    layer->addComponent(std::move(sprite));
    auto rendererComp = std::make_shared<PhRendererLayerComponent>();
    renderer = rendererComp.get();
    layer->addComponent(std::move(rendererComp));
  }

  PhColorAdjustLayerComponent *addAdjust() {
    auto adjust = std::make_shared<PhColorAdjustLayerComponent>();
    auto *raw = adjust.get();
    layer->addComponent(std::move(adjust));
    return raw;
  }

  bool readBack(PhImage &out) {
    int w = 0, h = 0;
    auto target = canvas->renderToTexture(w, h);
    if (!target || w <= 0 || h <= 0)
      return false;
    auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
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

PhColor patchPixel(const PhImage &image, int x, int y) {
  return image.getPixel(x * kPatchPixels + kPatchPixels / 2,
                        y * kPatchPixels + kPatchPixels / 2);
}

// Every patch of `graded` is `expected(the same patch of plain)`. Read from
// the uncorrected render rather than from patchColor(), so the comparison
// starts from the 8-bit colour the shader was actually handed -- and does not
// care which way up the picture is.
template <typename Expected>
void expectPatches(const PhImage &plain, const PhImage &graded,
                   Expected expected, const char *what) {
  for (int y = 0; y < kPatches; ++y) {
    for (int x = 0; x < kPatches; ++x) {
      const PhColor want = expected(patchPixel(plain, x, y));
      const PhColor got = patchPixel(graded, x, y);
      EXPECT_NEAR(got.r, std::clamp(want.r, 0.0f, 1.0f), kTolerance)
          << what << ": red of patch " << x << "," << y;
      EXPECT_NEAR(got.g, std::clamp(want.g, 0.0f, 1.0f), kTolerance)
          << what << ": green of patch " << x << "," << y;
      EXPECT_NEAR(got.b, std::clamp(want.b, 0.0f, 1.0f), kTolerance)
          << what << ": blue of patch " << x << "," << y;
    }
  }
}

// A table with a bend in every channel and every channel reading another, so
// nothing about it survives a swapped axis or a linear approximation.
PhColorLut bentTable(int size) {
  PhColorLut lut = PhColorLut::identity(size);
  const float step = 1.0f / static_cast<float>(size - 1);
  for (int b = 0; b < size; ++b)
    for (int g = 0; g < size; ++g)
      for (int r = 0; r < size; ++r) {
        const float fr = r * step, fg = g * step, fb = b * step;
        lut.setEntry(
            r, g, b,
            PhColor(fb * fb, 1.0f - fr, 0.25f + 0.5f * std::sqrt(fg), 1.0f));
      }
  return lut;
}

std::shared_ptr<PhColorLutResource> tableResource(PhColorLut lut) {
  auto resource = std::make_shared<PhColorLutResource>();
  resource->setLut(std::move(lut));
  return resource;
}

} // namespace

// Adding the component is not a decision to change the picture. With nothing
// set it supplies no material, and the layer is the sprite it was -- exactly.
TEST_F(PhLayerColorAdjustRender, NeutralSettingsLeaveEveryByteAlone) {
  PhImage plain;
  {
    LayerFixture fixture;
    ASSERT_TRUE(fixture.readBack(plain));
  }
  LayerFixture fixture;
  auto *adjust = fixture.addAdjust();
  EXPECT_EQ(adjust->material(), nullptr);
  PhImage neutral;
  ASSERT_TRUE(fixture.readBack(neutral));

  ASSERT_EQ(plain.totalBytes(), neutral.totalBytes());
  EXPECT_EQ(std::memcmp(plain.data(), neutral.data(), plain.totalBytes()), 0);
  // And it is a picture, not a blank that would also compare equal to itself.
  EXPECT_GT(std::abs(patchPixel(plain, 0, 0).r - patchPixel(plain, 3, 3).r),
            0.3f);
}

TEST_F(PhLayerColorAdjustRender, TheShaderAgreesWithTheCpuForm) {
  PhImage plain;
  {
    LayerFixture fixture;
    ASSERT_TRUE(fixture.readBack(plain));
  }

  // Each control alone, so a value landing in another's slot is a failure
  // with a name on it, then all of them at once for the order.
  struct Case {
    const char *name;
    PhColorAdjust adjust;
  };
  std::vector<Case> cases(7);
  cases[0].name = "brightness";
  cases[0].adjust.brightness = 0.15f;
  cases[1].name = "contrast";
  cases[1].adjust.contrast = 1.6f;
  cases[2].name = "saturation";
  cases[2].adjust.saturation = 0.3f;
  cases[3].name = "hue";
  cases[3].adjust.hue = 75.0f;
  cases[4].name = "gamma";
  cases[4].adjust.gamma = 1.8f;
  cases[5].name = "gain";
  cases[5].adjust.gain = PhColor(0.9f, 0.6f, 1.2f, 1.0f);
  cases[6].name = "everything";
  cases[6].adjust.brightness = -0.05f;
  cases[6].adjust.contrast = 1.2f;
  cases[6].adjust.saturation = 1.4f;
  cases[6].adjust.hue = -30.0f;
  cases[6].adjust.gamma = 0.8f;
  cases[6].adjust.gain = PhColor(1.1f, 0.95f, 0.8f, 1.0f);

  for (const Case &c : cases) {
    LayerFixture fixture;
    fixture.addAdjust()->setAdjust(c.adjust);
    PhImage graded;
    ASSERT_TRUE(fixture.readBack(graded)) << c.name;
    expectPatches(
        plain, graded, [&](const PhColor &in) { return c.adjust.apply(in); },
        c.name);
  }
}

// The picture is corrected and then tinted. The other way round, a tint would
// move with the contrast pivot and change the colours it was meant to scale.
TEST_F(PhLayerColorAdjustRender, TheTintComesAfterTheCorrection) {
  PhImage plain;
  {
    LayerFixture fixture;
    ASSERT_TRUE(fixture.readBack(plain));
  }
  PhColorAdjust settings;
  settings.contrast = 1.8f;
  const PhColor tint(0.5f, 1.0f, 0.75f, 1.0f);

  LayerFixture fixture;
  fixture.addAdjust()->setAdjust(settings);
  fixture.renderer->setTint(tint);
  PhImage graded;
  ASSERT_TRUE(fixture.readBack(graded));

  expectPatches(
      plain, graded,
      [&](const PhColor &in) {
        const PhColor c = settings.apply(in);
        return PhColor(c.r * tint.r, c.g * tint.g, c.b * tint.b, 1.0f);
      },
      "tint after correction");
}

// The table that changes nothing has to change nothing. What fails this is
// reading the table between texel centres instead of through them: every
// colour comes back pulled towards the middle by half a texel, which no other
// check notices because the picture still looks like the picture.
TEST_F(PhLayerColorAdjustRender, AnIdentityTableReturnsThePicture) {
  PhImage plain;
  {
    LayerFixture fixture;
    ASSERT_TRUE(fixture.readBack(plain));
  }
  // Small, so half a texel is a large error; odd-sized grid of tiles, so the
  // last row of tiles is short.
  for (int size : {2, 5, 17}) {
    LayerFixture fixture;
    auto table = tableResource(PhColorLut::identity(size));
    auto *adjust = fixture.addAdjust();
    adjust->setLut(PhRef<PhColorLutResource>(table));
    ASSERT_NE(adjust->material(), nullptr) << "a table is something to apply";
    PhImage looked;
    ASSERT_TRUE(fixture.readBack(looked));
    expectPatches(
        plain, looked, [](const PhColor &in) { return in; }, "identity table");
  }
}

TEST_F(PhLayerColorAdjustRender, ATableIsReadAsTheCpuReadsIt) {
  PhImage plain;
  {
    LayerFixture fixture;
    ASSERT_TRUE(fixture.readBack(plain));
  }
  // Nine tiles in three rows: blue has to pick the right tile in both
  // directions of the grid.
  auto table = tableResource(bentTable(9));

  LayerFixture fixture;
  fixture.addAdjust()->setLut(PhRef<PhColorLutResource>(table));
  PhImage looked;
  ASSERT_TRUE(fixture.readBack(looked));
  expectPatches(
      plain, looked,
      [&](const PhColor &in) { return table->table()->lut.sample(in); },
      "bent table");
}

// Controls first, table last: a table that matches a projector has to see the
// values that are about to leave.
TEST_F(PhLayerColorAdjustRender,
       TheTableComesAfterTheControlsAndMixesByAmount) {
  PhImage plain;
  {
    LayerFixture fixture;
    ASSERT_TRUE(fixture.readBack(plain));
  }
  auto table = tableResource(bentTable(9));
  PhColorAdjust settings;
  settings.brightness = 0.1f;
  settings.saturation = 0.6f;

  LayerFixture fixture;
  auto *adjust = fixture.addAdjust();
  adjust->setAdjust(settings);
  adjust->setLut(PhRef<PhColorLutResource>(table));
  adjust->setLutAmount(0.25f);
  PhImage looked;
  ASSERT_TRUE(fixture.readBack(looked));
  expectPatches(
      plain, looked,
      [&](const PhColor &in) {
        const PhColor corrected = settings.apply(in);
        return corrected.lerp(table->table()->lut.sample(corrected), 0.25f);
      },
      "a quarter of the table");
}

// A table that is not there -- an asset whose file did not parse -- is not a
// reason to draw nothing. The controls still apply.
TEST_F(PhLayerColorAdjustRender, AMissingTableStillDrawsTheCorrection) {
  PhImage plain;
  {
    LayerFixture fixture;
    ASSERT_TRUE(fixture.readBack(plain));
  }
  auto empty = std::make_shared<PhColorLutResource>();
  PhColorAdjust settings;
  settings.contrast = 1.5f;

  LayerFixture fixture;
  auto *adjust = fixture.addAdjust();
  adjust->setAdjust(settings);
  adjust->setLut(PhRef<PhColorLutResource>(empty));
  PhImage graded;
  ASSERT_TRUE(fixture.readBack(graded));
  expectPatches(
      plain, graded, [&](const PhColor &in) { return settings.apply(in); },
      "no table");
}

// What is authored is what comes back. The panel edits flat rows that are not
// stored themselves, so this is the check that the value behind them is.
TEST_F(PhLayerColorAdjustRender, TheSettingsSurviveASavedScene) {
  PhColorAdjust settings;
  settings.brightness = -0.2f;
  settings.contrast = 1.3f;
  settings.saturation = 0.4f;
  settings.hue = 45.0f;
  settings.gamma = 2.2f;
  settings.gain = PhColor(0.9f, 1.0f, 1.1f, 1.0f);

  PhArchive saved;
  {
    LayerFixture fixture;
    auto *adjust = fixture.addAdjust();
    adjust->setAdjust(settings);
    adjust->setLutAmount(0.5f);
    saved = PhSceneCompositeArchive::saveScene(fixture.scene);
  }

  PhSceneComposite restored;
  ASSERT_TRUE(PhSceneCompositeArchive::loadScene(restored, saved));
  PhColorAdjustLayerComponent *adjust = nullptr;
  for (auto *canvas : restored.getCanvases())
    for (size_t i = 0; i < canvas->getChildCount(); ++i)
      if (auto *found =
              canvas->getChild(i)->getComponent<PhColorAdjustLayerComponent>())
        adjust = found;
  ASSERT_NE(adjust, nullptr) << "the component did not come back at all";

  EXPECT_FLOAT_EQ(adjust->getBrightness(), settings.brightness);
  EXPECT_FLOAT_EQ(adjust->getContrast(), settings.contrast);
  EXPECT_FLOAT_EQ(adjust->getSaturation(), settings.saturation);
  EXPECT_FLOAT_EQ(adjust->getHue(), settings.hue);
  EXPECT_FLOAT_EQ(adjust->getGamma(), settings.gamma);
  EXPECT_FLOAT_EQ(adjust->getGain().r, settings.gain.r);
  EXPECT_FLOAT_EQ(adjust->getGain().b, settings.gain.b);
  EXPECT_FLOAT_EQ(adjust->getLutAmount(), 0.5f);
}
