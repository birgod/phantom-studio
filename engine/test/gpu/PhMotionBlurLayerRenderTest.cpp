#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhTexturePool.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhBlurLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGroupLayerComponent.hpp>
#include <scene/composite/components/PhMotionBlurLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>
#include "PhCanvasPixels.hpp"
#include "PhTexturePoolTesting.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <numeric>
#include <vector>

#include <Eigen/Core>
#include <gtest/gtest.h>

// A picture of what moves is that of all the moments the shutter was open for:
// told from many sharp ones, or by hand where that is easy.
namespace {

constexpr int kSize = 256;
// The red of each pixel, 0 to 1, or linear light in an HDR scene.
using Picture = std::vector<float>;

class PhMotionBlurLayerRender : public ::testing::Test {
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

  // The next frame.
  void step(double frames = 1.0) {
    now += frames / scene.resolvedFps();
    scene.advanceContent(now);
  }

  Picture picture() {
    scene.beginRenderEpoch();
    int width = 0, height = 0;
    const auto texture = shown->renderToTexture(width, height);
    auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!texture || !gpu || width != kSize || height != kSize)
      return Picture(kSize * kSize, -1.0f);
    auto commands = gpu->device()->acquireCommandBuffer();
    Picture out;
    if (texture->format() == PhGpuTextureFormat::RGBA16F) {
      std::vector<Eigen::half> light(4 * kSize * kSize);
      if (!commands || !texture->download(*commands, light.data()))
        return Picture(kSize * kSize, -1.0f);
      for (size_t i = 0; i < light.size(); i += 4)
        out.push_back(static_cast<float>(light[i]));
      return out;
    }
    std::vector<uint8_t> bytes(4 * kSize * kSize);
    if (!commands || !phDownload8Bits(*commands, *texture, bytes.data()))
      return Picture(kSize * kSize, -1.0f);
    for (size_t i = 0; i < bytes.size(); i += 4)
      out.push_back(static_cast<float>(bytes[i]) / 255.0f);
    return out;
  }
  static float at(const Picture &of, int x, int y = kSize / 2) {
    return of[static_cast<size_t>(y) * kSize + x];
  }

  // The mean of sharp pictures of the last frame, with `place` putting the
  // layers where they are at 0 (its beginning) to 1.
  Picture meanOf(const std::function<void(float)> &place, float shutter) {
    scene.stop();
    constexpr int kMoments = 96;
    Picture sum(kSize * kSize, 0.0f);
    for (int i = 0; i < kMoments; ++i) {
      place(1.0f - shutter * (static_cast<float>(i) + 0.5f) / kMoments);
      scene.advanceContent(now);
      const Picture one = picture();
      for (size_t p = 0; p < sum.size(); ++p)
        sum[p] += one[p] / kMoments;
    }
    return sum;
  }
  // Within what 8 bits and an edge of a pixel make of it.
  static void expectSame(const Picture &is, const Picture &expected,
                         int mostOff = 30) {
    float most = 0.0f;
    double all = 0.0;
    int off = 0; // at an edge, which goes on in steps
    for (size_t i = 0; i < is.size(); ++i) {
      most = std::max(most, std::abs(is[i] - expected[i]));
      all += std::abs(is[i] - expected[i]);
      off += std::abs(is[i] - expected[i]) > 0.1f;
    }
    EXPECT_LT(most, 0.2f);
    EXPECT_LT(off, mostOff);
    EXPECT_LT(all / static_cast<double>(is.size()), 0.004);
  }

  PhSceneComposite scene;
  PhLayer *canvas = nullptr;
  PhCanvasLayerComponent *shown = nullptr;
  double now = 1.0;
};

bool PhMotionBlurLayerRender::_engineReady = false;

} // namespace

TEST_F(PhMotionBlurLayerRender, DrawsItOutWhereItWasWhileTheShutterWasOpen) {
  PhLayer *layer = rect(*canvas, {-32.0f, 0.0f}, {64.0f, 64.0f});
  const Picture without = picture();
  auto *blur = add<PhMotionBlurLayerComponent>(*layer);
  blur->setShutterAngle(360.0f);
  scene.start();
  step();
  step();
  EXPECT_FALSE(blur->moves());
  EXPECT_EQ(picture(), without) << "standing still";

  // From 64..128 to 96..160.
  layer->setPosition({0.0f, 0.0f});
  step();
  EXPECT_TRUE(blur->moves());
  Picture is = picture();
  EXPECT_NEAR(at(is, 60), 0.0f, 0.01f);
  EXPECT_NEAR(at(is, 80), 0.5f, 0.03f);
  EXPECT_NEAR(at(is, 112), 1.0f, 0.01f);
  EXPECT_NEAR(at(is, 144), 0.5f, 0.03f);
  EXPECT_NEAR(at(is, 164), 0.0f, 0.01f);
  // Half of the frame: only from 80 on.
  blur->setShutterAngle(180.0f);
  is = picture();
  EXPECT_NEAR(at(is, 76), 0.0f, 0.01f);
  EXPECT_NEAR(at(is, 88), 0.5f, 0.04f);
  EXPECT_NEAR(at(is, 152), 0.5f, 0.04f);
  blur->setShutterAngle(0.0f);
  EXPECT_NEAR(at(picture(), 94), 0.0f, 0.01f);

  // And sharp again once it stands.
  blur->setShutterAngle(180.0f);
  step();
  is = picture();
  EXPECT_NEAR(at(is, 94), 0.0f, 0.01f);
  EXPECT_NEAR(at(is, 98), 1.0f, 0.01f);
}

// A step that took two frames went twice as far as the shutter saw.
TEST_F(PhMotionBlurLayerRender, IsOfAFrameHoweverLongAStepTook) {
  PhLayer *layer = rect(*canvas, {-32.0f, 0.0f}, {64.0f, 64.0f});
  add<PhMotionBlurLayerComponent>(*layer)->setShutterAngle(360.0f);
  scene.start();
  step();
  layer->setPosition({0.0f, 0.0f});
  step(2.0);
  const Picture is = picture();
  EXPECT_NEAR(at(is, 76), 0.0f, 0.01f);
  EXPECT_NEAR(at(is, 88), 0.5f, 0.04f);
}

TEST_F(PhMotionBlurLayerRender, TurnsGrowsAndGoesWithWhatItIsIn) {
  PhLayer *arm = canvas->createChild("Arm");
  arm->setPosition({-20.0f, 10.0f});
  PhLayer *layer = rect(*arm, {50.0f, 0.0f}, {40.0f, 24.0f});
  add<PhMotionBlurLayerComponent>(*layer)->setShutterAngle(270.0f);
  const auto place = [&](float t) {
    arm->setRotation(15.0f * t);
    layer->setRotation(20.0f * t);
    layer->setScale({1.0f + 0.5f * t, 1.0f + 0.2f * t});
  };
  place(0.0f);
  scene.start();
  step();
  place(1.0f);
  step();
  const Picture is = picture();
  expectSame(is, meanOf(place, 0.75f));
  // It is blurred at all.
  place(1.0f);
  const Picture sharp = picture();
  float most = 0.0f;
  for (size_t i = 0; i < is.size(); ++i)
    most = std::max(most, std::abs(is[i] - sharp[i]));
  EXPECT_GT(most, 0.4f);
}

// Further than there are moments in one go: smooth all the same.
TEST_F(PhMotionBlurLayerRender, ALongWayHasNoStepsInIt) {
  PhLayer *layer = rect(*canvas, {-110.0f, 0.0f}, {6.0f, 64.0f});
  add<PhMotionBlurLayerComponent>(*layer)->setShutterAngle(360.0f);
  scene.start();
  step();
  layer->setPosition({-80.0f, 0.0f});
  step();
  layer->setPosition({40.0f, 0.0f});
  step();
  const Picture is = picture();
  // 6 wide, 120 on its way: a twentieth of it everywhere.
  for (int x = 56; x < 160; ++x)
    EXPECT_NEAR(at(is, x), 0.05f, 0.009f) << x;
  double sum = 0.0;
  for (int x = 0; x < kSize; ++x)
    sum += at(is, x);
  EXPECT_NEAR(sum, 6.0, 0.7) << "as much light as there was";
}

TEST_F(PhMotionBlurLayerRender, WhatHasLeftTheCanvasWasThereBefore) {
  PhLayer *layer = rect(*canvas, {92.0f, 60.0f}, {60.0f, 100.0f});
  rect(*layer, {-10.0f, 20.0f}, {20.0f, 20.0f}, 0.3f);
  add<PhMotionBlurLayerComponent>(*layer)->setShutterAngle(360.0f);
  const auto place = [&](float t) {
    layer->setPosition({92.0f + 34.0f * t, 60.0f + 8.0f * t});
  };
  place(0.0f);
  scene.start();
  step();
  place(1.0f);
  step();
  const Picture blurred = picture();
  expectSame(blurred, meanOf(place, 1.0f));
  // As large as the canvas and more, it has no edge to be seen.
  layer->setPosition({0.0f, 0.0f});
  layer->setSize({kSize * 3.0f, kSize * 3.0f});
  scene.start();
  step();
  step();
  layer->setPosition({30.0f, 0.0f});
  step();
  const Picture is = picture();
  EXPECT_NEAR(at(is, 1, 20), 1.0f, 0.01f);
  EXPECT_NEAR(at(is, kSize - 2, 20), 1.0f, 0.01f);
}

// A line is drawn past the layer it is on, and all of it is there.
TEST_F(PhMotionBlurLayerRender, HasAllOfAShapeThatIsLargerThanItsLayer) {
  rect(*canvas, {0.0f, 0.0f}, {kSize, kSize}, 0.25f);
  PhLayer *group = canvas->createChild("Group");
  group->setSize({1.0f, 1.0f});
  add<PhMotionBlurLayerComponent>(*group)->setShutterAngle(360.0f);
  PhLayer *star = group->createChild("Star");
  star->setSize({60.0f, 60.0f});
  add<PhRendererLayerComponent>(*star);
  auto *shape = add<PhShapeLayerComponent>(*star);
  shape->setKind(PhShapeLayerComponent::Kind::Star);
  shape->setFillColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  shape->setLineColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  shape->setLineWidth(24.0f);
  // A little way and a long one, in one go and in two.
  for (const float way : {12.0f, 30.0f}) {
    const auto place = [&](float t) {
      group->setPosition({-40.0f + way * t, 0.5f * way * t});
      group->setRotation(15.0f * t);
    };
    place(0.0f);
    scene.start();
    step();
    place(0.0f);
    step();
    place(1.0f);
    step();
    ASSERT_TRUE(group->getComponent<PhMotionBlurLayerComponent>()->moves());
    const Picture is = picture();
    // With one that does not say where it draws, nothing is left out.
    PhLayer *unseen = rect(*group, {0.0f, 0.0f}, {1.0f, 1.0f});
    unseen->getComponent<PhRendererLayerComponent>()->setTint(
        PhColor(0.0f, 0.0f, 0.0f, 0.0f));
    EXPECT_EQ(is, picture()) << way;
    unseen->setActive(false);
    expectSame(is, meanOf(place, 1.0f), 60);
  }
}

// One beside the layer goes a longer way than it when that turns.
TEST_F(PhMotionBlurLayerRender, ACopyBesideTheLayerHasNoStepsInItsWay) {
  PhLayer *layer = canvas->createChild("Copies");
  layer->setSize({8.0f, 3.0f});
  add<PhRendererLayerComponent>(*layer);
  add<PhShapeLayerComponent>(*layer)->setFillColor(
      PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  auto *repeater = add<PhShapeRepeaterLayerComponent>(*layer);
  repeater->setCopies(2);
  repeater->setMove({100.0f, 0.0f});
  add<PhMotionBlurLayerComponent>(*layer)->setShutterAngle(360.0f);
  const auto place = [&](float t) { layer->setRotation(20.0f * t); };
  place(0.0f);
  scene.start();
  step();
  place(1.0f);
  step();
  // 3 high and 8 wide, 35 on its way up: as much light in each row of that.
  const Picture is = picture();
  for (int y = 100; y < 122; ++y) {
    const auto row = is.begin() + y * kSize;
    EXPECT_NEAR(std::accumulate(row + 200, row + kSize, 0.0f), 0.7f, 0.15f)
        << y;
  }
}

// Light is what adds up, and more of it than white is not lost.
TEST_F(PhMotionBlurLayerRender, IsOfLinearLightInAnHdrScene) {
  scene.setColorMode(PhSceneColorMode::Hdr);
  PhLayer *layer = rect(*canvas, {-60.0f, 0.0f}, {64.0f, 64.0f}, 1.5f);
  add<PhMotionBlurLayerComponent>(*layer)->setShutterAngle(360.0f);
  scene.start();
  const float light = std::pow(1.5f, 2.2f);
  for (const float way : {20.0f, 34.0f}) {
    layer->setPosition({-60.0f, 0.0f});
    step(100.0); // it was not there before
    layer->setPosition({-60.0f + way, 0.0f});
    step();
    const Picture is = picture();
    const int half = 36 + static_cast<int>(way) / 2;
    EXPECT_NEAR(at(is, half), light * 0.5f, 0.1f) << way;
    EXPECT_NEAR(at(is, 88), light, 0.02f) << way;
    EXPECT_NEAR(at(is, 32), 0.0f, 0.01f) << way;
  }
}

// One in another is drawn out by how it moves within that, and both once.
TEST_F(PhMotionBlurLayerRender, OneInAnotherIsOfItsOwnWay) {
  PhLayer *outer = canvas->createChild("Outer");
  outer->setSize({120.0f, 120.0f});
  PhLayer *inner = rect(*outer, {0.0f, 0.0f}, {40.0f, 40.0f});
  add<PhMotionBlurLayerComponent>(*outer)->setShutterAngle(360.0f);
  scene.start();
  step();
  outer->setPosition({20.0f, 0.0f});
  step();
  const Picture without = picture();
  auto *own = add<PhMotionBlurLayerComponent>(*inner);
  own->setShutterAngle(360.0f);
  step();
  outer->setPosition({40.0f, 0.0f});
  step();
  ASSERT_TRUE(own->moves());
  const Picture with = picture();
  for (int x = 0; x < kSize - 20; ++x)
    EXPECT_NEAR(at(with, x + 20), at(without, x), 0.01f) << x;
  // Moving within it alone.
  step();
  inner->setPosition({0.0f, 24.0f});
  step();
  const Picture is = picture();
  EXPECT_NEAR(is[static_cast<size_t>(kSize / 2 - 32) * kSize + 168] +
                  is[static_cast<size_t>(kSize / 2 + 32) * kSize + 168],
              0.5f, 0.06f)
      << "half way out on one side, and gone on the other";
}

TEST_F(PhMotionBlurLayerRender, AMatteInItComesAlong) {
  PhLayer *layer = canvas->createChild("Group");
  layer->setSize({120.0f, 120.0f});
  rect(*layer, {0.0f, 0.0f}, {120.0f, 60.0f});
  PhLayer *matte = rect(*layer, {-20.0f, 0.0f}, {40.0f, 40.0f});
  add<PhGroupLayerComponent>(*layer)->setMatte(PhRef<PhLayer>(matte));
  add<PhMotionBlurLayerComponent>(*layer)->setShutterAngle(360.0f);
  const auto place = [&](float t) { layer->setPosition({30.0f * t, 0.0f}); };
  place(0.0f);
  scene.start();
  step();
  place(1.0f);
  step();
  const Picture blurred = picture();
  expectSame(blurred, meanOf(place, 1.0f));

  // One that stays where it is cuts it sharply.
  PhLayer *still = rect(*canvas, {0.0f, 0.0f}, {40.0f, 40.0f});
  still->setActive(false);
  layer->getComponent<PhGroupLayerComponent>()->setMatte(PhRef<PhLayer>(still));
  place(0.0f);
  scene.start();
  step();
  place(1.0f);
  step();
  const Picture is = picture();
  EXPECT_NEAR(at(is, 106), 0.0f, 0.01f);
  EXPECT_NEAR(at(is, 110), 1.0f, 0.01f);
}

TEST_F(PhMotionBlurLayerRender, FadesAndBlursAsAGroupDoes) {
  rect(*canvas, {0.0f, 0.0f}, {kSize, kSize}, 0.4f);
  PhLayer *layer = rect(*canvas, {-32.0f, 0.0f}, {64.0f, 64.0f});
  layer->setOpacity(0.5f);
  add<PhMotionBlurLayerComponent>(*layer)->setShutterAngle(360.0f);
  scene.start();
  step();
  layer->setPosition({0.0f, 0.0f});
  step();
  Picture is = picture();
  EXPECT_NEAR(at(is, 112), 0.7f, 0.01f);
  EXPECT_NEAR(at(is, 80), 0.4f + 0.6f * 0.25f, 0.02f);
  add<PhBlurLayerComponent>(*layer)->setRadius(8.0f);
  is = picture();
  EXPECT_NEAR(at(is, 112), 0.7f, 0.02f);
  EXPECT_GT(at(is, 62), 0.401f);
}

TEST_F(PhMotionBlurLayerRender, WhatIsPutSomewhereDidNotGoThere) {
  PhLayer *layer = rect(*canvas, {-100.0f, 0.0f}, {20.0f, 20.0f});
  auto *blur = add<PhMotionBlurLayerComponent>(*layer);
  scene.start();
  step();
  step();
  layer->setPosition({100.0f, 0.0f});
  step();
  EXPECT_FALSE(blur->moves());
  step();
  // As fast as it was before, it goes on.
  for (const float x : {80.0f, 40.0f, -30.0f}) {
    layer->setPosition({x, 0.0f});
    step();
    EXPECT_TRUE(blur->moves()) << x;
  }
  // The same turn, said another way.
  layer->setRotation(358.0f);
  step();
  layer->setRotation(2.0f);
  step();
  ASSERT_TRUE(blur->moves());
  const PhMatrix4f was = blur->worldAt(1.0f);
  EXPECT_GT(was(0, 0), 0.99f);
  // After a while out of sight.
  layer->setPosition({-20.0f, 0.0f});
  step(100.0);
  EXPECT_FALSE(blur->moves());
  // From nothing at all, and to it.
  layer->setScale({0.0f, 0.0f});
  step();
  layer->setScale({1.0f, 1.0f});
  step();
  for (const float value : picture())
    ASSERT_TRUE(value >= 0.0f && value <= 1.0f);
  layer->setScale({0.0f, 0.0f});
  step();
  for (const float value : picture())
    ASSERT_TRUE(value >= 0.0f && value <= 1.0f);
  blur->setShutterAngle(std::numeric_limits<float>::quiet_NaN());
  EXPECT_FLOAT_EQ(blur->shutterAngle(), 180.0f);
}

TEST_F(PhMotionBlurLayerRender, APictureThatIsHeldStaysAndAStoppedOneIsSharp) {
  PhLayer *layer = rect(*canvas, {-32.0f, 0.0f}, {64.0f, 64.0f});
  auto *blur = add<PhMotionBlurLayerComponent>(*layer);
  scene.start();
  step();
  layer->setPosition({-10.0f, 0.0f});
  step();
  const Picture before = picture();
  scene.pause();
  step();
  step();
  EXPECT_EQ(picture(), before);
  scene.resume();
  step();
  EXPECT_FALSE(blur->moves());
  scene.stop();
  step();
  layer->setPosition({10.0f, 0.0f});
  step();
  EXPECT_FALSE(blur->moves()) << "it is being edited";
}

// The pictures of what moves in and out of the canvas are of few sizes.
TEST_F(PhMotionBlurLayerRender, UsesTheSameTexturesAgain) {
  ASSERT_TRUE(phWaitForEmptyTexturePool());
  PhLayer *layer = rect(*canvas, {90.0f, 0.0f}, {64.0f, 64.0f});
  add<PhMotionBlurLayerComponent>(*layer);
  scene.start();
  step();
  for (int i = 0; i < 30; ++i) {
    layer->setPosition({90.0f + 3.0f * static_cast<float>(i % 13), 0.0f});
    step();
    picture();
  }
  const uint64_t some = PhTexturePool::bytes();
  for (int i = 0; i < 60; ++i) {
    layer->setPosition(
        {90.0f + 5.0f * static_cast<float>(i % 7), static_cast<float>(i % 5)});
    step();
    picture();
  }
  EXPECT_EQ(PhTexturePool::bytes(), some);
}