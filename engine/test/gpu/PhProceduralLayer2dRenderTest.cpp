#include <PhCanvasComponent2d.hpp>
#include <PhColor.hpp>
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhImage.hpp>
#include <PhNode2d.hpp>
#include <PhNoiseComponent2d.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhScene2d.hpp>
#include <PhSolidColorComponent2d.hpp>
#include <chrono>
#include <cmath>
#include <gtest/gtest.h>
#include <memory>
#include <thread>

// Layers that make their picture rather than show one: a flat colour and noise.
namespace {

constexpr int kCanvasSize = 64;

class PhProceduralLayer2dRender : public ::testing::Test {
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

bool PhProceduralLayer2dRender::_engineReady = false;

// A black canvas with one layer covering it, built the way the preset does:
// the content component and a renderer beside it.
template <typename Content> struct LayerFixture {
  PhScene2d scene;
  PhCanvasComponent2d *canvas = nullptr;
  PhRendererComponent2d *renderer = nullptr;
  Content *content = nullptr;

  LayerFixture() {
    auto *canvasNode = scene.getRootNode()->addChild(std::make_unique<PhNode2d>("Canvas"));
    canvasNode->setSize(
        {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
    auto canvasComp = std::make_shared<PhCanvasComponent2d>();
    canvasComp->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas = canvasComp.get();
    canvasNode->addComponent(std::move(canvasComp));

    auto *node = canvasNode->addChild(std::make_unique<PhNode2d>("Layer"));
    node->setSize(
        {static_cast<float>(kCanvasSize), static_cast<float>(kCanvasSize)});
    auto contentComp = std::make_shared<Content>();
    content = contentComp.get();
    node->addComponent(std::move(contentComp));
    auto rendererComp = std::make_shared<PhRendererComponent2d>();
    renderer = rendererComp.get();
    node->addComponent(std::move(rendererComp));
  }

  // Each read is a new runtime step: the canvas renders once per step.
  bool readBack(PhImage &out) {
    scene.beginRenderEpoch();
    int w = 0, h = 0;
    auto texture = canvas->renderToTexture(w, h);
    if (!texture || w <= 0 || h <= 0)
      return false;
    auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
    if (!gs || !gs->getDevice())
      return false;
    auto cb = gs->getDevice()->acquireCommandBuffer();
    if (!cb || !cb->isValid())
      return false;
    out.resize(w, h, PhImage::Format::RGBA8);
    if (!texture->download(*cb, out.data()))
      return false;
    cb->submit(/*waitForIdle=*/true);
    return true;
  }
};

// Mean absolute difference of the red channel, 0..1.
float difference(const PhImage &a, const PhImage &b) {
  double sum = 0.0;
  for (int y = 0; y < kCanvasSize; ++y)
    for (int x = 0; x < kCanvasSize; ++x)
      sum += std::abs(a.getPixel(x, y).r - b.getPixel(x, y).r);
  return static_cast<float>(sum / (kCanvasSize * kCanvasSize));
}

} // namespace

TEST_F(PhProceduralLayer2dRender, SolidColorFillsTheNodeWithItsColor) {
  LayerFixture<PhSolidColorComponent2d> fixture;
  fixture.content->setColor(PhColor(0.2f, 0.6f, 0.8f, 1.0f));

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  for (int p : {1, kCanvasSize / 2, kCanvasSize - 2}) {
    const PhColor c = image.getPixel(p, p);
    EXPECT_NEAR(c.r, 0.2f, 0.02f);
    EXPECT_NEAR(c.g, 0.6f, 0.02f);
    EXPECT_NEAR(c.b, 0.8f, 0.02f);
  }
}

// The renderer's tint modulates every kind of content, a flat colour included.
TEST_F(PhProceduralLayer2dRender, SolidColorIsModulatedByTheRendererTint) {
  LayerFixture<PhSolidColorComponent2d> fixture;
  fixture.content->setColor(PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  fixture.renderer->setTint(PhColor(0.5f, 1.0f, 1.0f, 1.0f));

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  const PhColor c = image.getPixel(kCanvasSize / 2, kCanvasSize / 2);
  EXPECT_NEAR(c.r, 0.4f, 0.02f);
  EXPECT_NEAR(c.g, 0.8f, 0.02f);
}

TEST_F(PhProceduralLayer2dRender,
       EveryNoiseTypeVariesAndStaysBetweenItsColors) {
  for (PhNoiseType type : {PhNoiseType::White, PhNoiseType::Value,
                           PhNoiseType::Perlin, PhNoiseType::Cellular}) {
    LayerFixture<PhNoiseComponent2d> fixture;
    fixture.content->setType(type);
    fixture.content->setScale(8.0f);
    // Red is the noise, green is fixed: a colour outside the pair would show
    // as green moving.
    fixture.content->setLowColor(PhColor(0.0f, 0.5f, 0.0f, 1.0f));
    fixture.content->setHighColor(PhColor(1.0f, 0.5f, 0.0f, 1.0f));

    PhImage image;
    ASSERT_TRUE(fixture.readBack(image));
    float lo = 1.0f;
    float hi = 0.0f;
    for (int y = 0; y < kCanvasSize; ++y)
      for (int x = 0; x < kCanvasSize; ++x) {
        const PhColor c = image.getPixel(x, y);
        lo = std::min(lo, c.r);
        hi = std::max(hi, c.r);
        ASSERT_NEAR(c.g, 0.5f, 0.02f) << "type " << static_cast<int>(type);
      }
    EXPECT_GT(hi - lo, 0.3f)
        << "type " << static_cast<int>(type) << " came out flat";
  }
}

// `scale` is the size of one cell in node units. White noise is one value per
// cell, so an 8-unit scale on a 64-unit node is an 8x8 grid of flat blocks.
TEST_F(PhProceduralLayer2dRender, ScaleIsTheSizeOfOneCell) {
  LayerFixture<PhNoiseComponent2d> fixture;
  fixture.content->setType(PhNoiseType::White);
  fixture.content->setScale(8.0f);

  PhImage image;
  ASSERT_TRUE(fixture.readBack(image));
  int distinctNeighbours = 0;
  for (int by = 0; by < 8; ++by)
    for (int bx = 0; bx < 8; ++bx) {
      const float corner = image.getPixel(bx * 8 + 1, by * 8 + 1).r;
      for (int y = 1; y < 7; ++y)
        for (int x = 1; x < 7; ++x)
          ASSERT_NEAR(image.getPixel(bx * 8 + x, by * 8 + y).r, corner, 0.01f)
              << "block " << bx << "," << by << " is not flat";
      if (bx > 0 &&
          std::abs(image.getPixel(bx * 8 - 2, by * 8 + 1).r - corner) > 0.01f)
        ++distinctNeighbours;
    }
  EXPECT_GT(distinctNeighbours, 40) << "neighbouring cells share a value";
}

TEST_F(PhProceduralLayer2dRender, TheSeedDecidesThePicture) {
  auto render = [](int seed, PhImage &out) {
    LayerFixture<PhNoiseComponent2d> fixture;
    fixture.content->setScale(8.0f);
    fixture.content->setSeed(seed);
    return fixture.readBack(out);
  };
  PhImage a, b, c;
  ASSERT_TRUE(render(1, a));
  ASSERT_TRUE(render(1, b));
  ASSERT_TRUE(render(2, c));
  EXPECT_LT(difference(a, b), 0.001f) << "the same seed drew two pictures";
  EXPECT_GT(difference(a, c), 0.02f) << "a different seed drew the same one";
}

// Speed runs on wall time, so a never-started scene (an editor's) animates.
TEST_F(PhProceduralLayer2dRender, NoiseMovesOnlyWhenItHasASpeed) {
  LayerFixture<PhNoiseComponent2d> fixture;
  fixture.content->setScale(8.0f);
  EXPECT_FALSE(fixture.content->hasLiveContent())
      << "a still noise must not ask to be redrawn";

  PhImage before;
  ASSERT_TRUE(fixture.readBack(before));

  fixture.content->setSpeed(20.0f);
  EXPECT_TRUE(fixture.content->hasLiveContent());
  fixture.content->onUpdateContent();
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  fixture.content->onUpdateContent();

  PhImage after;
  ASSERT_TRUE(fixture.readBack(after));
  EXPECT_GT(difference(before, after), 0.02f) << "the noise did not evolve";
}

TEST_F(PhProceduralLayer2dRender, NoiseParametersStayInRange) {
  PhNoiseComponent2d noise;
  noise.setScale(0.0f);
  EXPECT_GT(noise.getScale(), 0.0f) << "a zero cell divides by zero";
  noise.setOctaves(0);
  EXPECT_EQ(noise.getOctaves(), 1);
  noise.setOctaves(100);
  EXPECT_EQ(noise.getOctaves(), 8);
  noise.setRoughness(2.0f);
  EXPECT_FLOAT_EQ(noise.getRoughness(), 1.0f);
}
