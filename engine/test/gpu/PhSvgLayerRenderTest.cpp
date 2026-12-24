#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/preview/PhSvgPreviewProvider.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/vector/PhSvgResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSvgLayerComponent.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include <gtest/gtest.h>

// An SVG in a layer, by the pixels of the canvas it is on.
namespace {

namespace fs = std::filesystem;
constexpr int kSize = 200;

class PhSvgLayerRender : public ::testing::Test {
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
    file = fs::temp_directory_path() /
           (std::string("PhSvgLayerRender_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name() +
            ".svg");
    canvasLayer =
        scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvasLayer->setSize(
        {static_cast<float>(kSize), static_cast<float>(kSize)});
    auto component = std::make_shared<PhCanvasLayerComponent>();
    component->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas = component.get();
    canvasLayer->addComponent(std::move(component));
  }
  void TearDown() override {
    std::error_code ignored;
    fs::remove(file, ignored);
  }

  // Over the whole canvas; 20 units a side.
  PhSvgLayerComponent *show(const std::string &inner) {
    std::ofstream(file) << "<svg xmlns='http://www.w3.org/2000/svg' "
                           "viewBox='0 0 20 20' width='40' height='40'>"
                        << inner << "</svg>";
    auto picture = std::make_shared<PhSvgResource>();
    picture->loadSource(file.string());
    picture->load();
    EXPECT_TRUE(picture->drawing()) << picture->status().message;
    layer = canvasLayer->addChild(std::make_unique<PhLayer>("Svg"));
    auto svg = std::make_shared<PhSvgLayerComponent>();
    svg->setPicture(PhRef<PhSvgResource>(std::move(picture)));
    auto *raw = svg.get();
    layer->addComponent(std::move(svg));
    auto drawer = std::make_shared<PhRendererLayerComponent>();
    renderer = drawer.get();
    layer->addComponent(std::move(drawer));
    return raw;
  }
  void draw() {
    scene.load(); // once: its content is brought up to date from then on
    scene.advanceContent(now += 0.1);
    scene.beginRenderEpoch();
    int w = 0, h = 0;
    auto texture = canvas->renderToTexture(w, h);
    ASSERT_TRUE(texture && w > 0 && h > 0);
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    auto cb = gs->device()->acquireCommandBuffer();
    ASSERT_TRUE(cb && cb->isValid());
    image.resize(w, h, PhImage::Format::RGBA8);
    ASSERT_TRUE(texture->download(*cb, image.data()));
    cb->submit(/*waitForIdle=*/true);
  }
  // At a place in the drawing's units.
  void expectAt(float x, float y, float r, float g, float b) {
    const PhColor color = image.getPixel(static_cast<int>(x * kSize / 20.0f),
                                         static_cast<int>(y * kSize / 20.0f));
    EXPECT_NEAR(color.r, r, 0.02f) << x << ", " << y;
    EXPECT_NEAR(color.g, g, 0.02f) << x << ", " << y;
    EXPECT_NEAR(color.b, b, 0.02f) << x << ", " << y;
  }

  fs::path file;
  PhSceneComposite scene;
  double now = 0.0;
  PhLayer *canvasLayer = nullptr, *layer = nullptr;
  PhCanvasLayerComponent *canvas = nullptr;
  PhRendererLayerComponent *renderer = nullptr;
  PhImage image;
};

bool PhSvgLayerRender::_engineReady = false;

} // namespace

TEST_F(PhSvgLayerRender, IsUprightAndInItsColours) {
  show("<rect width='10' height='10' fill='red'/>"
       "<rect x='5' y='5' width='10' height='10' fill='lime'/>"
       "<rect x='10' y='10' width='10' height='10' fill='#336699'/>");
  layer->setSize({kSize, kSize});
  draw();
  expectAt(2, 2, 1, 0, 0);
  expectAt(7, 7, 0, 1, 0);
  expectAt(18, 18, 0.2f, 0.4f, 0.6f);
  expectAt(18, 2, 0, 0, 0);
  expectAt(2, 18, 0, 0, 0);
}

TEST_F(PhSvgLayerRender, IsAsLargeAsItsFileSaysUntilSomebodyElseDoes) {
  show("<rect width='20' height='20' fill='red'/>");
  draw();
  EXPECT_NEAR(layer->size().x(), 40.0f, 1e-3f);
  EXPECT_NEAR(layer->size().y(), 40.0f, 1e-3f);
  layer->setSize({120.0f, 60.0f});
  draw();
  EXPECT_NEAR(layer->size().x(), 120.0f, 1e-3f);
}

TEST_F(PhSvgLayerRender, GradientsGoOnPastTheirEnds) {
  show("<defs><linearGradient id='g' gradientUnits='userSpaceOnUse' x1='0' "
       "x2='5' spreadMethod='reflect'><stop stop-color='black'/>"
       "<stop offset='1' stop-color='red'/></linearGradient>"
       "<radialGradient id='r' gradientUnits='userSpaceOnUse' cx='10' cy='15' "
       "r='5'><stop stop-color='blue'/><stop offset='1' stop-color='lime'/>"
       "</radialGradient></defs>"
       "<rect width='20' height='10' fill='url(#g)'/>"
       "<rect y='10' width='20' height='10' fill='url(#r)'/>");
  layer->setSize({kSize, kSize});
  draw();
  expectAt(2.5f, 5, 0.505f, 0, 0);
  expectAt(5, 5, 0.99f, 0, 0);
  expectAt(9, 5, 0.19f, 0, 0);
  expectAt(14, 5, 0.81f, 0, 0);
  expectAt(10, 15, 0, 0.015f, 0.985f);
  expectAt(12.5f, 15, 0, 0.51f, 0.49f);
  expectAt(1, 15, 0, 1, 0);
}

// Half faded out, one shape does not show through the next; what is
// translucent itself does.
TEST_F(PhSvgLayerRender, FadesAsOnePicture) {
  show("<rect width='20' height='20' fill='red'/>"
       "<rect width='10' height='20' fill='blue'/>"
       "<rect y='10' width='10' height='10' fill='lime' opacity='0.5'/>");
  layer->setSize({kSize, kSize});
  draw();
  expectAt(5, 15, 0, 0.5f, 0.5f);
  layer->setOpacity(0.5f);
  draw();
  expectAt(5, 5, 0, 0, 0.5f);
  expectAt(15, 5, 0.5f, 0, 0);
}

TEST_F(PhSvgLayerRender, InOneColourAndTinted) {
  auto *svg = show("<rect width='10' height='20'/>"
                   "<rect x='10' width='10' height='20' opacity='0.5'/>");
  layer->setSize({kSize, kSize});
  svg->setColor(PhColor(1.0f, 0.5f, 0.0f, 1.0f));
  draw();
  expectAt(5, 5, 0, 0, 0);
  svg->setSingleColor(true);
  draw();
  expectAt(5, 5, 1.0f, 0.5f, 0.0f);
  expectAt(15, 5, 0.5f, 0.25f, 0.0f);
  renderer->setTint(PhColor(0.5f, 1.0f, 1.0f, 1.0f));
  draw();
  expectAt(5, 5, 0.5f, 0.5f, 0.0f);
}

// The edge of a circle is a pixel wide whatever the size it is drawn at.
TEST_F(PhSvgLayerRender, StaysSharpWhenEnlarged) {
  show("<circle cx='10' cy='10' r='9.9' fill='white'/>");
  layer->setSize({kSize * 10.0f, kSize * 10.0f});
  // Its right edge in the middle of the canvas.
  layer->setPosition({-kSize * 4.95f, 0.0f});
  draw();
  int between = 0, inside = 0, outside = 0;
  for (int x = 0; x < kSize; ++x) {
    const float value = image.getPixel(x, kSize / 2).r;
    inside += value > 0.98f;
    outside += value < 0.02f;
    between += value >= 0.02f && value <= 0.98f;
  }
  EXPECT_LE(between, 2);
  EXPECT_NEAR(inside, kSize / 2, 2);
  EXPECT_NEAR(outside, kSize / 2, 2);
}

// A thumbnail, which has the masks and blurs that shapes cannot say.
TEST_F(PhSvgLayerRender, HasAThumbnailWithAllThatIsInTheFile) {
  std::ofstream(file)
      << "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 200 100'>"
         "<mask id='m'><rect x='0' width='50' height='100' fill='white'/>"
         "</mask><filter id='f' x='-1' y='-1' width='3' height='3'>"
         "<feGaussianBlur stdDeviation='5'/></filter>"
         "<rect width='100' height='100' fill='red' mask='url(#m)'/>"
         "<g opacity='.5'><rect x='110' y='10' width='30' height='30' "
         "fill='red'/><rect x='120' y='20' width='30' height='30' "
         "fill='blue'/></g>"
         "<rect x='170' y='60' width='20' height='20' fill='lime' "
         "filter='url(#f)'/></svg>";
  PhSvgPreviewProvider provider;
  const auto image = provider.generate(PhAsset(), file.string(), 200);
  ASSERT_NE(image, nullptr);
  EXPECT_EQ(image->width(), 200);
  EXPECT_EQ(image->height(), 100);
  EXPECT_NEAR(image->getPixel(25, 50).a, 1.0f, 0.02f);
  EXPECT_NEAR(image->getPixel(25, 50).r, 1.0f, 0.02f);
  EXPECT_NEAR(image->getPixel(75, 50).a, 0.0f, 0.02f);
  // Faded as one: the red does not shine through the blue.
  const PhColor both = image->getPixel(130, 30);
  EXPECT_NEAR(both.a, 0.5f, 0.02f);
  EXPECT_NEAR(both.r, 0.0f, 0.03f);
  EXPECT_NEAR(both.b, 1.0f, 0.03f);
  // Its edge is no longer one.
  EXPECT_NEAR(image->getPixel(170, 70).a, 0.5f, 0.1f);
  EXPECT_GT(image->getPixel(166, 70).a, 0.05f);
}
