#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhDrawing.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhDrawingLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <cmath>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// What is drawn on a layer, by the pixels of the canvas it is on.
namespace {

constexpr int kSize = 200;

class PhDrawingLayerRender : public ::testing::Test {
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
    canvasLayer =
        scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvasLayer->setSize(
        {static_cast<float>(kSize), static_cast<float>(kSize)});
    auto component = std::make_shared<PhCanvasLayerComponent>();
    component->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas = component.get();
    canvasLayer->addComponent(std::move(component));
  }
  PhDrawingLayerComponent *show() {
    layer = canvasLayer->addChild(std::make_unique<PhLayer>("Drawing"));
    layer->setSize({static_cast<float>(kSize), static_cast<float>(kSize)});
    auto made = std::make_shared<PhDrawingLayerComponent>();
    made->setDrawingSize({20.0f, 20.0f});
    auto *raw = made.get();
    layer->addComponent(std::move(made));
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
    ASSERT_TRUE(phDownload8Bits(*cb, *texture, image.data()));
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

  PhSceneComposite scene;
  double now = 0.0;
  PhLayer *canvasLayer = nullptr, *layer = nullptr;
  PhCanvasLayerComponent *canvas = nullptr;
  PhRendererLayerComponent *renderer = nullptr;
  PhImage image;
};

bool PhDrawingLayerRender::_engineReady = false;

} // namespace

TEST_F(PhDrawingLayerRender, IsUprightAndInItsColours) {
  auto *drawing = show();
  drawing->rect({0, 0}, {10, 10}, PhColor(1.0f, 0.0f, 0.0f, 1.0f), 0, 0);
  drawing->rect({5, 5}, {10, 10}, PhColor(0.0f, 1.0f, 0.0f, 1.0f), 0, 0);
  drawing->circle({15, 15}, 3, PhColor(0.2f, 0.4f, 0.6f, 1.0f), 0);
  draw();
  expectAt(2, 2, 1, 0, 0);
  expectAt(8, 8, 0, 1, 0);
  expectAt(15, 15, 0.2f, 0.4f, 0.6f);
  expectAt(18, 2, 0, 0, 0);
  expectAt(2, 18, 0, 0, 0);
  // More on top of it, without what was there.
  drawing->rect({0, 0}, {4, 4}, PhColor(0.0f, 0.0f, 1.0f, 1.0f), 0, 0);
  draw();
  expectAt(2, 2, 0, 0, 1);
  expectAt(8, 8, 0, 1, 0);
  drawing->clear();
  draw();
  expectAt(8, 8, 0, 0, 0);
}

TEST_F(PhDrawingLayerRender, IsSeenThroughOnceHoweverALineBends) {
  auto *drawing = show();
  drawing->lines({{4, 4}, {16, 4}, {16, 16}, {4, 16}},
                 PhColor(1.0f, 1.0f, 1.0f, 0.5f), 4, true);
  draw();
  for (const auto &[x, y] :
       {std::pair(4.5f, 4.5f), {10.5f, 4.5f}, {16.5f, 15.5f}, {4.5f, 10.5f}})
    expectAt(x, y, 0.5f, 0.5f, 0.5f);
  expectAt(10, 10, 0, 0, 0);
}

TEST_F(PhDrawingLayerRender, TakesTheTintAndTheOpacityOfItsLayer) {
  auto *drawing = show();
  drawing->rect({0, 0}, {20, 20}, PhColor(1.0f, 1.0f, 1.0f, 1.0f), 0, 0);
  renderer->setTint(PhColor(1.0f, 0.5f, 0.0f, 1.0f));
  layer->setOpacity(0.5f);
  draw();
  expectAt(10, 10, 0.5f, 0.25f, 0);
}

TEST_F(PhDrawingLayerRender, ALetterIsTheRightWayUp) {
  auto *drawing = show();
  drawing->text("L", {4, 10}, 18, PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                PhTextAlign::Left);
  draw();
  if (drawing->shape()->empty())
    GTEST_SKIP() << "no font on this machine";
  // The foot of it is below and to the right.
  int above = 0, below = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      (y < kSize / 2 ? above : below) += image.getPixel(x, y).r > 0.5f;
  EXPECT_GT(above, 0);
  EXPECT_GT(below, above);
}

// Many that change at once are sent together, each its own, and one that needs
// more room than before has it.
TEST_F(PhDrawingLayerRender, ManyChangeEveryFrame) {
  std::vector<PhDrawingLayerComponent *> all;
  for (int i = 0; i < 10; ++i)
    all.push_back(show());
  for (int frame = 0; frame < 6; ++frame) {
    const auto shade = [&](int i) {
      return static_cast<float>((i + frame) % 10) * 0.1f;
    };
    for (int i = 0; i < 10; ++i) {
      all[static_cast<size_t>(i)]->clear();
      const int pieces = 1 + frame * i;
      for (int k = 0; k < pieces; ++k)
        all[static_cast<size_t>(i)]->rect(
            {static_cast<float>(i) * 2.0f,
             static_cast<float>(k) * 20.0f / static_cast<float>(pieces)},
            {2.0f, 20.0f / static_cast<float>(pieces)},
            PhColor(shade(i), 1.0f - shade(i), 0.5f, 1.0f), 0.0f, 0.0f);
    }
    draw();
    SCOPED_TRACE(frame);
    for (int i = 0; i < 10; ++i)
      for (const float y : {1.3f, 18.7f})
        expectAt(static_cast<float>(i) * 2.0f + 1.0f, y, shade(i),
                 1.0f - shade(i), 0.5f);
  }
}
