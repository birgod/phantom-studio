#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhPictureMix.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGlowLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShineLayerComponent.hpp>
#include <scene/composite/components/PhWipeLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <cmath>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// Where there is light, and on what, can only be told from the pixels.
namespace {

constexpr int kSize = 128;
constexpr float kNear = 0.03f;

class PhShineLayerRender : public ::testing::Test {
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
    canvas = scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvas->setSize({kSize, kSize});
    shown = add<PhCanvasLayerComponent>(*canvas);
    shown->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  }

  template <typename Component> static Component *add(PhLayer &layer) {
    auto made = std::make_shared<Component>();
    auto *raw = made.get();
    layer.addComponent(std::move(made));
    return raw;
  }
  static PhLayer *rect(PhLayer &in, const PhVector2f &at,
                       const PhVector2f &size, const PhColor &color) {
    PhLayer *made = in.createChild("Rect");
    made->setSize(size);
    made->setPosition(at);
    add<PhRendererLayerComponent>(*made)->setTint(color);
    return made;
  }
  // A sharp one, straight to the right.
  static PhShineLayerComponent *shine(PhLayer &layer, float progress) {
    auto *made = add<PhShineLayerComponent>(layer);
    made->setAngle(0.0f);
    made->setSoftness(0.0f);
    made->setWidth(0.2f);
    made->setIntensity(0.4f);
    made->setProgress(progress);
    return made;
  }

  // From the left and from the top.
  std::vector<PhColor> picture() {
    scene.beginRenderEpoch();
    int width = 0, height = 0;
    const auto texture = shown->renderToTexture(width, height);
    auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
    std::vector<PhColor> out(kSize * kSize, PhColor(-1.0f, -1.0f, -1.0f));
    if (!texture || !gpu || width != kSize || height != kSize)
      return out;
    auto commands = gpu->device()->acquireCommandBuffer();
    PhImage image(width, height, PhImage::Format::RGBA8);
    if (!commands || !phDownload8Bits(*commands, *texture, image.data()))
      return out;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x)
        out[static_cast<size_t>(y * kSize + x)] = image.getPixel(x, y);
    return out;
  }
  static PhColor at(const std::vector<PhColor> &of, int x, int y) {
    return of[static_cast<size_t>(y * kSize + x)];
  }

  PhSceneComposite scene;
  PhLayer *canvas = nullptr;
  PhCanvasLayerComponent *shown = nullptr;
};

bool PhShineLayerRender::_engineReady = false;

const PhColor kRed(0.5f, 0.0f, 0.0f, 1.0f);

} // namespace

// From 14 to 114. Half way it is from 54 to 74.
TEST_F(PhShineLayerRender, ABandGoesFromOneSideToTheOther) {
  PhLayer *layer = rect(*canvas, {0.0f, 0.0f}, {100.0f, 100.0f}, kRed);
  auto *light = shine(*layer, 0.5f);
  auto is = picture();
  for (const int x : {56, 64, 72}) {
    EXPECT_NEAR(at(is, x, 64).r, 0.9f, kNear) << x;
    EXPECT_NEAR(at(is, x, 64).g, 0.4f, kNear) << x;
  }
  for (const int x : {20, 51, 77, 110}) {
    EXPECT_NEAR(at(is, x, 64).r, 0.5f, kNear) << x;
    EXPECT_NEAR(at(is, x, 64).g, 0.0f, kNear) << x;
  }
  EXPECT_NEAR(at(is, 64, 8).g, 0.0f, kNear) << "nothing is there to be lit";
  // A tenth of 120 on from 4.
  light->setProgress(0.1f);
  is = picture();
  EXPECT_NEAR(at(is, 16, 64).g, 0.4f, kNear);
  EXPECT_NEAR(at(is, 24, 64).g, 0.4f, kNear);
  EXPECT_NEAR(at(is, 29, 64).g, 0.0f, kNear);
  EXPECT_NEAR(at(is, 10, 64).g, 0.0f, kNear);
  light->setAngle(90.0f);
  is = picture();
  EXPECT_NEAR(at(is, 64, 108).g, 0.4f, kNear) << "up, from below";
  EXPECT_NEAR(at(is, 64, 64).g, 0.0f, kNear);
}

// Exactly as without it before it has come and once it is gone, at no cost.
TEST_F(PhShineLayerRender, IsNotThereAtItsEnds) {
  PhLayer *layer = rect(*canvas, {3.0f, 0.0f}, {60.0f, 40.0f}, kRed);
  layer->setRotation(17.0f);
  const auto without = picture();
  auto *light = shine(*layer, 0.0f);
  light->setDim(0.5f);
  for (const float end : {0.0f, 1.0f}) {
    light->setProgress(end);
    EXPECT_FALSE(layer->isDrawnAsOne());
    EXPECT_EQ(picture(), without);
  }
  // Nor is there a leap to them.
  for (const float near : {0.002f, 0.998f}) {
    light->setProgress(near);
    EXPECT_TRUE(layer->isDrawnAsOne());
    const auto is = picture();
    EXPECT_NEAR(at(is, 67, 64).r, 0.5f, 0.01f);
  }
  light->setProgress(0.5f);
  light->setIntensity(0.0f);
  light->setDim(0.0f);
  EXPECT_FALSE(layer->isDrawnAsOne());
}

TEST_F(PhShineLayerRender, HasSoftEdgesAndAColour) {
  PhLayer *layer = rect(*canvas, {0.0f, 0.0f}, {100.0f, 100.0f}, kRed);
  auto *light = shine(*layer, 0.5f);
  light->setSoftness(1.0f);
  light->setWidth(0.6f);
  light->setColor(PhColor(0.0f, 1.0f, 0.5f, 0.5f));
  const auto is = picture();
  EXPECT_NEAR(at(is, 64, 64).g, 0.2f, kNear);
  EXPECT_NEAR(at(is, 64, 64).b, 0.1f, kNear);
  EXPECT_NEAR(at(is, 64, 64).r, 0.5f, kNear);
  EXPECT_NEAR(at(is, 49, 64).g, 0.1f, kNear) << "half way to its end";
  EXPECT_NEAR(at(is, 32, 64).g, 0.0f, kNear);
  for (int x = 15; x < 63; ++x)
    EXPECT_LE(at(is, x, 64).g, at(is, x + 1, 64).g + 0.005f) << x;
}

// White cannot be lighter here: it is seen by what is beside it.
TEST_F(PhShineLayerRender, WhatIsWhiteIsDarkerBesideIt) {
  PhLayer *layer = rect(*canvas, {0.0f, 0.0f}, {100.0f, 100.0f},
                        PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  auto *light = shine(*layer, 0.5f);
  light->setDim(0.4f);
  auto is = picture();
  EXPECT_NEAR(at(is, 64, 64).g, 1.0f, kNear);
  EXPECT_NEAR(at(is, 30, 64).g, 0.6f, kNear);
  EXPECT_NEAR(at(is, 100, 64).g, 0.6f, kNear);
  // Little by little.
  light->setProgress(0.125f);
  EXPECT_NEAR(at(picture(), 100, 64).g, 0.8f, kNear);
}

// Its smooth edges stay as they are: no light goes past what is there.
TEST_F(PhShineLayerRender, IsOnlyOnWhatIsThere) {
  rect(*canvas, {0.0f, 0.0f}, {128.0f, 128.0f},
       PhColor(0.0f, 0.0f, 0.6f, 1.0f));
  PhLayer *group = canvas->createChild("Group");
  group->setSize({4.0f, 4.0f});
  rect(*group, {-40.0f, 0.0f}, {20.0f, 20.0f}, kRed);
  rect(*group, {40.0f, 0.0f}, {20.0f, 20.0f}, PhColor(0.5f, 0.0f, 0.0f, 0.5f));
  auto *light = shine(*group, 0.5f);
  light->setWidth(1.0f);
  const auto is = picture();
  EXPECT_NEAR(at(is, 24, 64).g, 0.4f, kNear);
  EXPECT_NEAR(at(is, 104, 64).g, 0.2f, kNear) << "half of it is there";
  EXPECT_NEAR(at(is, 104, 64).b, 0.5f, kNear);
  EXPECT_NEAR(at(is, 64, 64).g, 0.0f, kNear);
  EXPECT_NEAR(at(is, 64, 64).b, 0.6f, kNear);
}

TEST_F(PhShineLayerRender, GoesWithAWipeAndAGlow) {
  PhLayer *layer = rect(*canvas, {0.0f, 0.0f}, {60.0f, 60.0f}, kRed);
  auto *light = shine(*layer, 0.5f);
  light->setIntensity(1.0f);
  auto *edge = add<PhWipeLayerComponent>(*layer);
  edge->setProgress(0.5f);
  auto is = picture();
  EXPECT_NEAR(at(is, 61, 64).g, 1.0f, kNear);
  EXPECT_NEAR(at(is, 67, 64).g, 0.0f, kNear) << "wiped away";
  EXPECT_NEAR(at(is, 45, 64).g, 0.0f, kNear);
  layer->removeComponent(edge);
  // Only what is lit is light enough to glow.
  auto *glow = add<PhGlowLayerComponent>(*layer);
  glow->setThreshold(0.7f);
  glow->setSoftKnee(0.0f);
  EXPECT_GT(at(picture(), 64, 28).g, 0.01f);
  light->setProgress(1.0f);
  EXPECT_NEAR(at(picture(), 64, 28).g, 0.0f, 0.004f);
}

// A layer that adds its light adds that of the band as well.
TEST_F(PhShineLayerRender, OneThatAddsItsLightStillDoes) {
  rect(*canvas, {0.0f, 0.0f}, {100.0f, 100.0f}, PhColor(0.3f, 0.3f, 0.3f));
  PhLayer *layer =
      rect(*canvas, {0.0f, 0.0f}, {100.0f, 100.0f}, PhColor(0.2f, 0.0f, 0.0f));
  layer->getComponent<PhRendererLayerComponent>()->setBlendMode(
      PhRendererLayerComponent::BlendMode::Additive);
  shine(*layer, 0.5f);
  const auto is = picture();
  EXPECT_NEAR(at(is, 64, 64).r, 0.9f, kNear);
  EXPECT_NEAR(at(is, 64, 64).g, 0.7f, kNear);
  EXPECT_NEAR(at(is, 30, 64).r, 0.5f, kNear);
  EXPECT_NEAR(at(is, 30, 64).g, 0.3f, kNear);
}

// Several at once, up to as many as there is room for.
TEST_F(PhShineLayerRender, SeveralAddUp) {
  PhLayer *layer = rect(*canvas, {0.0f, 0.0f}, {100.0f, 100.0f}, kRed);
  for (size_t i = 0; i < PhPictureMix::kMostShines + 1; ++i)
    shine(*layer, 0.5f)->setIntensity(0.1f);
  EXPECT_NEAR(at(picture(), 64, 64).g, 0.4f, kNear);
}
