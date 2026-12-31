#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhTexturePool.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhBlurLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGlowLayerComponent.hpp>
#include <scene/composite/components/PhGroupLayerComponent.hpp>
#include <scene/composite/components/PhMotionBlurLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhWipeLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// Where the edge of a wipe is can only be told from the pixels.
namespace {

constexpr int kSize = 128;
constexpr float kNear = 0.03f;
using Kind = PhWipeLayerComponent::Kind;

class PhWipeLayerRender : public ::testing::Test {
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
                       const PhVector2f &size, float red = 1.0f) {
    PhLayer *made = in.createChild("Rect");
    made->setSize(size);
    made->setPosition(at);
    add<PhRendererLayerComponent>(*made)->setTint(
        PhColor(red, 0.0f, 0.0f, 1.0f));
    return made;
  }
  static PhWipeLayerComponent *wipe(PhLayer &layer, Kind kind, float progress,
                                    float angle = 0.0f) {
    auto *made = add<PhWipeLayerComponent>(layer);
    made->setKind(kind);
    made->setProgress(progress);
    made->setAngle(angle);
    return made;
  }

  // The red of a pixel, from the left and from the top.
  std::vector<float> picture() {
    scene.beginRenderEpoch();
    int width = 0, height = 0;
    const auto texture = shown->renderToTexture(width, height);
    auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
    std::vector<float> out(kSize * kSize, -1.0f);
    if (!texture || !gpu || width != kSize || height != kSize)
      return out;
    auto commands = gpu->device()->acquireCommandBuffer();
    PhImage image(width, height, PhImage::Format::RGBA8);
    if (!commands || !phDownload8Bits(*commands, *texture, image.data()))
      return out;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x)
        out[static_cast<size_t>(y * kSize + x)] = image.getPixel(x, y).r;
    return out;
  }
  static float at(const std::vector<float> &of, int x, int y) {
    return of[static_cast<size_t>(y * kSize + x)];
  }
  // How many pixels of white it is.
  static float sum(const std::vector<float> &of) {
    float all = 0.0f;
    for (const float each : of)
      all += each;
    return all;
  }

  PhSceneComposite scene;
  PhLayer *canvas = nullptr;
  PhCanvasLayerComponent *shown = nullptr;
};

bool PhWipeLayerRender::_engineReady = false;

} // namespace

// From 14 to 114, and what it has passed is there.
TEST_F(PhWipeLayerRender, AnEdgeGoesTheWayItIsTold) {
  PhLayer *layer = rect(*canvas, {0.0f, 0.0f}, {100.0f, 100.0f});
  auto *edge = wipe(*layer, Kind::Straight, 0.3f);
  auto is = picture();
  EXPECT_NEAR(sum(is), 3000.0f, 60.0f);
  EXPECT_NEAR(at(is, 16, 64), 1.0f, kNear);
  EXPECT_NEAR(at(is, 42, 64), 1.0f, kNear);
  EXPECT_NEAR(at(is, 46, 64), 0.0f, kNear);
  EXPECT_NEAR(at(is, 42, 16), 1.0f, kNear);

  edge->setAngle(90.0f);
  is = picture();
  EXPECT_NEAR(at(is, 64, 112), 1.0f, kNear) << "up, from below";
  EXPECT_NEAR(at(is, 64, 80), 0.0f, kNear);
  edge->setAngle(180.0f);
  is = picture();
  EXPECT_NEAR(at(is, 112, 64), 1.0f, kNear);
  EXPECT_NEAR(at(is, 80, 64), 0.0f, kNear);
  // From corner to corner, half of it.
  edge->setAngle(45.0f);
  edge->setProgress(0.5f);
  is = picture();
  EXPECT_NEAR(sum(is), 5000.0f, 60.0f);
  EXPECT_NEAR(at(is, 20, 108), 1.0f, kNear);
  EXPECT_NEAR(at(is, 108, 20), 0.0f, kNear);

  // The way it goes is the same when it takes it away.
  edge->setAngle(0.0f);
  edge->setProgress(0.3f);
  edge->setLeaving(true);
  is = picture();
  EXPECT_NEAR(at(is, 42, 64), 0.0f, kNear);
  EXPECT_NEAR(at(is, 46, 64), 1.0f, kNear);
  edge->setReverse(true);
  is = picture();
  EXPECT_NEAR(at(is, 82, 64), 1.0f, kNear);
  EXPECT_NEAR(at(is, 86, 64), 0.0f, kNear);
}

// Nothing before it has begun, and exactly as without it once it is done, at no
// cost.
TEST_F(PhWipeLayerRender, IsAllOrNothingAtItsEnds) {
  PhLayer *layer = rect(*canvas, {3.0f, 0.0f}, {60.0f, 40.0f}, 0.7f);
  layer->setRotation(17.0f);
  const auto without = picture();
  auto *edge = wipe(*layer, Kind::Straight, 1.0f);
  for (const Kind kind :
       {Kind::Straight, Kind::Middle, Kind::Iris, Kind::Clock}) {
    edge->setKind(kind);
    for (const bool leaving : {false, true}) {
      edge->setLeaving(leaving);
      edge->setProgress(leaving ? 1.0f : 0.0f);
      EXPECT_FLOAT_EQ(sum(picture()), 0.0f);
      EXPECT_TRUE(layer->isDrawnAsOne());
      edge->setProgress(leaving ? 0.0f : 1.0f);
      EXPECT_EQ(picture(), without);
      EXPECT_FALSE(layer->isDrawnAsOne());
    }
  }
  // All of it but for the last bit.
  edge->setLeaving(false);
  edge->setKind(Kind::Straight);
  edge->setProgress(0.9999f);
  EXPECT_NEAR(sum(picture()), sum(without), 3.0f);
  // A fade is of one picture throughout.
  layer->setOpacity(0.5f);
  edge->setProgress(1.0f);
  EXPECT_TRUE(layer->isDrawnAsOne());
}

TEST_F(PhWipeLayerRender, OpensFromTheMiddleAndRoundAbout) {
  PhLayer *layer = rect(*canvas, {0.0f, 0.0f}, {100.0f, 100.0f});
  auto *edge = wipe(*layer, Kind::Middle, 0.5f);
  auto is = picture();
  EXPECT_NEAR(sum(is), 5000.0f, 60.0f);
  EXPECT_NEAR(at(is, 41, 64), 1.0f, kNear);
  EXPECT_NEAR(at(is, 37, 64), 0.0f, kNear);
  EXPECT_NEAR(at(is, 90, 64), 0.0f, kNear);

  // A circle that is in the corners at the end.
  edge->setKind(Kind::Iris);
  is = picture();
  const float radius = 0.5f * std::hypot(50.0f, 50.0f);
  EXPECT_NEAR(sum(is), 3.14159f * radius * radius, 80.0f);
  EXPECT_NEAR(at(is, 64, 64), 1.0f, kNear);
  EXPECT_NEAR(at(is, 64 + 32, 64), 1.0f, kNear);
  EXPECT_NEAR(at(is, 64 + 38, 64), 0.0f, kNear);
  edge->setReverse(true);
  is = picture();
  EXPECT_NEAR(at(is, 64, 64), 0.0f, kNear) << "from outside";
  EXPECT_NEAR(at(is, 16, 16), 1.0f, kNear);
  edge->setReverse(false);

  // From twelve o'clock on, to the right.
  edge->setKind(Kind::Clock);
  edge->setAngle(90.0f);
  edge->setProgress(0.25f);
  is = picture();
  EXPECT_NEAR(sum(is), 2500.0f, 60.0f);
  EXPECT_NEAR(at(is, 80, 40), 1.0f, kNear);
  EXPECT_NEAR(at(is, 80, 90), 0.0f, kNear);
  EXPECT_NEAR(at(is, 40, 40), 0.0f, kNear);
  edge->setReverse(true);
  is = picture();
  EXPECT_NEAR(at(is, 40, 40), 1.0f, kNear);
  EXPECT_NEAR(at(is, 80, 40), 0.0f, kNear);
}

TEST_F(PhWipeLayerRender, HasASoftEdgeAndManyBands) {
  PhLayer *layer = rect(*canvas, {0.0f, 0.0f}, {100.0f, 100.0f});
  auto *edge = wipe(*layer, Kind::Straight, 0.5f);
  edge->setSoftness(0.5f);
  auto is = picture();
  for (int x = 15; x < 113; ++x)
    EXPECT_LE(at(is, x + 1, 64), at(is, x, 64) + 0.005f) << x;
  EXPECT_NEAR(at(is, 64, 64), 0.5f, 0.02f);
  EXPECT_NEAR(at(is, 39, 64), 1.0f, 0.03f);
  EXPECT_NEAR(at(is, 89, 64), 0.0f, 0.03f);

  // Four of 25 pixels each, 10 of them seen.
  edge->setSoftness(0.0f);
  edge->setBands(4);
  edge->setProgress(0.4f);
  is = picture();
  EXPECT_NEAR(sum(is), 4000.0f, 80.0f);
  for (int band = 0; band < 4; ++band) {
    EXPECT_NEAR(at(is, 14 + band * 25 + 5, 64), 1.0f, kNear) << band;
    EXPECT_NEAR(at(is, 14 + band * 25 + 17, 64), 0.0f, kNear) << band;
  }
  // Turned, where they meet is as smooth as where they end.
  edge->setAngle(30.0f);
  is = picture();
  const auto between = std::ranges::count_if(
      is, [](float each) { return each > 0.02f && each < 0.98f; });
  // Of the one there are 270 pixels, and of the other 300.
  EXPECT_GT(between, 450);
}

// It is of all there is to be seen, however the layer is turned.
TEST_F(PhWipeLayerRender, GoesOverAllThatIsInIt) {
  PhLayer *group = canvas->createChild("Group");
  group->setSize({4.0f, 4.0f});
  rect(*group, {-40.0f, 0.0f}, {20.0f, 20.0f});
  rect(*group, {40.0f, 0.0f}, {20.0f, 20.0f});
  // It counts for nothing: it is not drawn.
  group->createChild("Empty")->setSize({128.0f, 128.0f});
  auto *edge = wipe(*group, Kind::Straight, 0.1f);
  // 100 wide in all: half of the first.
  EXPECT_NEAR(sum(picture()), 200.0f, 25.0f);
  edge->setProgress(0.5f);
  EXPECT_NEAR(sum(picture()), 400.0f, 1.0f);
  edge->setProgress(0.9f);
  EXPECT_NEAR(sum(picture()), 600.0f, 25.0f);

  group->setRotation(90.0f);
  edge->setProgress(0.5f);
  const auto is = picture();
  EXPECT_NEAR(at(is, 64, 104), 1.0f, kNear) << "its left is below";
  EXPECT_NEAR(at(is, 64, 24), 0.0f, kNear);
  // Half as large as the matte leaves of it.
  group->setRotation(0.0f);
  auto *cut = add<PhGroupLayerComponent>(*group);
  PhLayer *matte = rect(*group, {-40.0f, 0.0f}, {20.0f, 20.0f});
  cut->setMatte(PhRef<PhLayer>(matte));
  EXPECT_NEAR(sum(picture()), 200.0f, 25.0f);
}

// The line around a shape and what a blur spreads are a part of it: neither is
// missing until the very end.
TEST_F(PhWipeLayerRender, ReachesAsFarAsWhatIsDrawn) {
  PhLayer *layer = canvas->createChild("Shape");
  layer->setSize({60.0f, 60.0f});
  auto *shape = add<PhShapeLayerComponent>(*layer);
  add<PhRendererLayerComponent>(*layer);
  shape->setKind(PhShapeLayerComponent::Kind::Rectangle);
  shape->setFillColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  shape->setLineColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  shape->setLineWidth(20.0f);
  shape->onUpdateContent();
  auto *edge = wipe(*layer, Kind::Straight, 0.5f);
  EXPECT_NEAR(sum(picture()), 3200.0f, 60.0f);
  edge->setProgress(0.0625f);
  EXPECT_NEAR(sum(picture()), 400.0f, 45.0f) << "of 80, not of 60";
  shape->setLineWidth(0.0f);
  shape->onUpdateContent();
  add<PhBlurLayerComponent>(*layer)->setRadius(20.0f);
  edge->setProgress(1.0f);
  const float all = sum(picture());
  edge->setProgress(0.97f);
  EXPECT_NEAR(sum(picture()), all, 15.0f);
}

// A glow is of what is there, and goes over the edge.
TEST_F(PhWipeLayerRender, OnlyWhatIsThereShines) {
  PhLayer *layer = rect(*canvas, {0.0f, 0.0f}, {40.0f, 40.0f});
  auto *glow = add<PhGlowLayerComponent>(*layer);
  glow->setThreshold(0.0f);
  glow->setIntensity(1.0f);
  const float whole = at(picture(), 90, 64);
  EXPECT_GT(whole, 0.02f);
  wipe(*layer, Kind::Straight, 0.5f);
  const auto is = picture();
  EXPECT_NEAR(at(is, 60, 64), 1.0f, kNear);
  EXPECT_GT(at(is, 67, 64), 0.02f) << "past the edge";
  EXPECT_LT(at(is, 67, 64), 0.8f);
  EXPECT_LT(at(is, 90, 64), whole);
  // As one that is only that large: a pixel of the edge aside.
  layer->removeComponent(layer->getComponent<PhWipeLayerComponent>());
  layer->setSize({20.0f, 40.0f});
  layer->setPosition({-10.0f, 0.0f});
  const auto half = picture();
  for (const int x : {30, 50, 70, 90, 110})
    EXPECT_NEAR(at(is, x, 64), at(half, x, 64), 0.02f) << x;
}

// What comes in by one and goes out by another is what both leave of it.
TEST_F(PhWipeLayerRender, SeveralLeaveWhatIsInAllOfThem) {
  PhLayer *layer = rect(*canvas, {0.0f, 0.0f}, {100.0f, 100.0f});
  wipe(*layer, Kind::Straight, 0.6f);
  auto *out = wipe(*layer, Kind::Straight, 0.2f);
  out->setLeaving(true);
  auto is = picture();
  EXPECT_NEAR(sum(is), 4000.0f, 80.0f);
  EXPECT_NEAR(at(is, 30, 64), 0.0f, kNear);
  EXPECT_NEAR(at(is, 50, 64), 1.0f, kNear);
  EXPECT_NEAR(at(is, 80, 64), 0.0f, kNear);
  out->setProgress(1.0f);
  EXPECT_FLOAT_EQ(sum(picture()), 0.0f);
  out->setEnabled(false);
  EXPECT_NEAR(sum(picture()), 6000.0f, 80.0f);
}

// Its edge moves with the layer, and is drawn out with it.
TEST_F(PhWipeLayerRender, IsDrawnOutWithALayerThatMoves) {
  PhLayer *layer = rect(*canvas, {-20.0f, 0.0f}, {40.0f, 40.0f});
  add<PhMotionBlurLayerComponent>(*layer)->setShutterAngle(360.0f);
  wipe(*layer, Kind::Straight, 0.5f);
  scene.start();
  double now = 1.0;
  const auto step = [&] {
    now += 1.0 / scene.resolvedFps();
    scene.advanceContent(now);
  };
  step();
  layer->setPosition({-10.0f, 0.0f});
  step();
  // Its half goes from 24..44 to 34..54.
  const auto is = picture();
  EXPECT_NEAR(at(is, 22, 64), 0.0f, kNear);
  EXPECT_NEAR(at(is, 29, 64), 0.5f, 0.1f);
  EXPECT_NEAR(at(is, 39, 64), 1.0f, kNear);
  EXPECT_NEAR(at(is, 49, 64), 0.5f, 0.1f);
  EXPECT_NEAR(at(is, 58, 64), 0.0f, kNear);
}

// Light that is added is added while it is wiped, too.
TEST_F(PhWipeLayerRender, OneThatAddsItsLightStillDoes) {
  rect(*canvas, {0.0f, 0.0f}, {100.0f, 100.0f}, 0.3f);
  PhLayer *light = rect(*canvas, {0.0f, 0.0f}, {100.0f, 100.0f}, 0.4f);
  light->getComponent<PhRendererLayerComponent>()->setBlendMode(
      PhRendererLayerComponent::BlendMode::Additive);
  EXPECT_NEAR(at(picture(), 40, 64), 0.7f, kNear);
  wipe(*light, Kind::Straight, 0.5f);
  const auto is = picture();
  EXPECT_NEAR(at(is, 40, 64), 0.7f, kNear);
  EXPECT_NEAR(at(is, 90, 64), 0.3f, kNear);
}
