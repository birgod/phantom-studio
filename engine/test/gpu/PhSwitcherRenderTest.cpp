#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhRef.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSwitcherLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <memory>

#include <gtest/gtest.h>

// What a transition is worth can only be read off the pixels halfway through
// it. The claim of mixing two drawn branches, rather than fading two layers'
// opacities against each other, is that what is behind the switcher shows
// through no more at the midpoint than it does through either branch.
namespace {

constexpr int kSize = 64;

class PhSwitcherRender : public ::testing::Test {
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

bool PhSwitcherRender::_engineReady = false;

struct SwitcherFixture {
  PhSceneComposite scene;
  PhCanvasLayerComponent *canvas = nullptr;
  PhSwitcherLayerComponent *switcher = nullptr;

  SwitcherFixture(const PhColor &background, const PhColor &a,
                  const PhColor &b) {
    auto *canvasLayer = scene.rootLayer()->createChild("Canvas");
    canvasLayer->setSize({float(kSize), float(kSize)});
    auto canvasComp = std::make_shared<PhCanvasLayerComponent>();
    canvasComp->setBackgroundColor(background);
    canvas = canvasComp.get();
    canvasLayer->addComponent(std::move(canvasComp));

    auto *switcherNode = canvasLayer->createChild("Switcher");
    switcherNode->setSize({float(kSize), float(kSize)});
    auto switcherComp = std::make_shared<PhSwitcherLayerComponent>();
    switcherComp->setEasing(PhTweenEasing::Linear);
    switcherComp->setDuration(1.0);
    switcher = switcherComp.get();
    switcherNode->addComponent(std::move(switcherComp));

    addLayer(switcherNode, "A", a);
    addLayer(switcherNode, "B", b);
    scene.load();
  }

  // Untextured: the renderer draws its white fallback times the tint, so the
  // colour read back is the one authored here.
  static void addLayer(PhLayer *parent, const char *name, const PhColor &c) {
    auto *node = parent->createChild(name);
    node->setSize({float(kSize), float(kSize)});
    auto renderer = std::make_shared<PhRendererLayerComponent>();
    renderer->setTint(c);
    node->addComponent(std::move(renderer));
  }

  PhColor centre() { return picture().getPixel(kSize / 2, kSize / 2); }
  // From the top left.
  PhImage picture() {
    // A new step, so the canvas and the switcher draw again.
    scene.beginRenderEpoch();
    int w = 0, h = 0;
    auto texture = canvas->renderToTexture(w, h);
    EXPECT_TRUE(texture);
    if (!texture)
      return PhImage(kSize, kSize, PhImage::Format::RGBA8);
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    auto cb = gs->device()->acquireCommandBuffer();
    PhImage image;
    image.resize(w, h, PhImage::Format::RGBA8);
    EXPECT_TRUE(phDownload8Bits(*cb, *texture, image.data()));
    cb->submit(/*waitForIdle=*/true);
    return image;
  }
};

const PhColor kBlack{0.0f, 0.0f, 0.0f, 1.0f};
const PhColor kRed{1.0f, 0.0f, 0.0f, 1.0f};
const PhColor kGreen{0.0f, 1.0f, 0.0f, 1.0f};

} // namespace

TEST_F(PhSwitcherRender, OnlyTheSelectedChildIsDrawn) {
  SwitcherFixture f(kBlack, kRed, kGreen);
  const PhColor first = f.centre();
  EXPECT_NEAR(first.r, 1.0f, 0.02f);
  EXPECT_NEAR(first.g, 0.0f, 0.02f);

  f.switcher->setTransition(PhTransition::Cut);
  f.switcher->setIndex(1);
  const PhColor second = f.centre();
  EXPECT_NEAR(second.r, 0.0f, 0.02f);
  EXPECT_NEAR(second.g, 1.0f, 0.02f);
}

TEST_F(PhSwitcherRender, ACrossfadeMixesTheTwoBranches) {
  SwitcherFixture f(kBlack, kRed, kGreen);
  f.switcher->setIndex(1);
  f.switcher->advance(0.25);
  const PhColor quarter = f.centre();
  EXPECT_NEAR(quarter.r, 0.75f, 0.02f);
  EXPECT_NEAR(quarter.g, 0.25f, 0.02f);

  f.switcher->advance(1.0);
  const PhColor done = f.centre();
  EXPECT_NEAR(done.r, 0.0f, 0.02f);
  EXPECT_NEAR(done.g, 1.0f, 0.02f);
}

// Two half-transparent layers over white. Through either one alone, half the
// white shows (blue, which neither layer has, reads 0.5). Fading their
// opacities against each other would let more through at the midpoint --
// 0.5625 -- and the picture would visibly lift while it changed.
TEST_F(PhSwitcherRender, WhatIsBehindShowsThroughNoMoreHalfway) {
  const PhColor white{1.0f, 1.0f, 1.0f, 1.0f};
  SwitcherFixture f(white, PhColor(1.0f, 0.0f, 0.0f, 0.5f),
                    PhColor(0.0f, 1.0f, 0.0f, 0.5f));
  const PhColor alone = f.centre();
  EXPECT_NEAR(alone.b, 0.5f, 0.02f);

  f.switcher->setIndex(1);
  f.switcher->advance(0.5);
  const PhColor halfway = f.centre();
  EXPECT_NEAR(halfway.b, 0.5f, 0.02f);
  EXPECT_NEAR(halfway.r, 0.75f, 0.02f);
  EXPECT_NEAR(halfway.g, 0.75f, 0.02f);
}

namespace {

// Of the pixel at a place, how much of the second picture there is.
double turnedAt(const PhImage &picture, int x, int y) {
  const PhColor pixel = picture.getPixel(x, y);
  EXPECT_NEAR(pixel.r + pixel.g, 1.0, 0.02) << x << ", " << y;
  return pixel.g;
}

// Red gives way to green, so far.
PhImage changed(SwitcherFixture &f, PhTransition transition, double progress) {
  f.switcher->setTransition(PhTransition::Cut);
  f.switcher->setIndex(0);
  f.switcher->setTransition(transition);
  f.switcher->setIndex(1);
  f.switcher->advance(progress);
  return f.picture();
}

} // namespace

TEST_F(PhSwitcherRender, AWipeCrossesThePictureTheWayItIsTold) {
  SwitcherFixture f(kBlack, kRed, kGreen);
  PhImage picture = changed(f, PhTransition::Wipe, 0.25);
  EXPECT_NEAR(turnedAt(picture, 12, 5), 1.0, 0.02);
  EXPECT_NEAR(turnedAt(picture, 12, 60), 1.0, 0.02);
  EXPECT_NEAR(turnedAt(picture, 20, 32), 0.0, 0.02);
  f.switcher->setAngle(90.0f);
  picture = changed(f, PhTransition::Wipe, 0.25);
  EXPECT_NEAR(turnedAt(picture, 5, 52), 1.0, 0.02) << "up, from below";
  EXPECT_NEAR(turnedAt(picture, 5, 44), 0.0, 0.02);
  // Its edge as wide as the picture: a slope over all of it.
  f.switcher->setAngle(0.0f);
  f.switcher->setSoftness(1.0f);
  picture = changed(f, PhTransition::Wipe, 0.5);
  EXPECT_NEAR(turnedAt(picture, 0, 5), 1.0, 0.03);
  EXPECT_NEAR(turnedAt(picture, 32, 5), 0.5, 0.03);
  EXPECT_NEAR(turnedAt(picture, 63, 5), 0.0, 0.03);
}

// Whatever it is, it begins with the one picture and ends with the other.
TEST_F(PhSwitcherRender, EachOfThemGoesAllTheWay) {
  SwitcherFixture f(kBlack, kRed, kGreen);
  for (const float softness : {0.0f, 0.5f})
    for (const float angle : {0.0f, 30.0f, 180.0f})
      for (const PhTransition transition :
           {PhTransition::Dissolve, PhTransition::Wipe, PhTransition::Slide,
            PhTransition::Push, PhTransition::Iris, PhTransition::Dip,
            PhTransition::Tiles, PhTransition::Zoom, PhTransition::Spin,
            PhTransition::Shrink, PhTransition::Hue}) {
        f.switcher->setSoftness(softness);
        f.switcher->setAngle(angle);
        for (const double progress : {0.0, 0.9999}) {
          const PhImage picture = changed(f, transition, progress);
          for (const auto &[x, y] :
               {std::pair{0, 0}, {63, 63}, {0, 63}, {31, 32}, {63, 20}})
            EXPECT_NEAR(turnedAt(picture, x, y), progress > 0.5 ? 1.0 : 0.0,
                        0.03)
                << static_cast<int>(transition) << " at " << x << ", " << y;
        }
      }
}

TEST_F(PhSwitcherRender, ASlideCoversAndAPushTakesAlong) {
  SwitcherFixture f(kBlack, kRed, kGreen);
  // The one going out is red on its left half alone.
  PhLayer *a = f.switcher->layer()->children()[0];
  a->setSize({kSize / 2.0f, float(kSize)});
  a->setPosition({-kSize / 4.0f, 0.0f});
  const auto redAt = [](const PhImage &picture, int x) {
    return picture.getPixel(x, 32).r;
  };
  PhImage picture = f.picture();
  ASSERT_NEAR(redAt(picture, 10), 1.0, 0.02);
  ASSERT_NEAR(redAt(picture, 40), 0.0, 0.02);

  picture = changed(f, PhTransition::Slide, 0.25);
  EXPECT_NEAR(picture.getPixel(10, 32).g, 1.0, 0.02);
  EXPECT_NEAR(redAt(picture, 24), 1.0, 0.02);
  EXPECT_NEAR(redAt(picture, 40), 0.0, 0.02) << "it stays where it is";
  picture = changed(f, PhTransition::Push, 0.25);
  EXPECT_NEAR(picture.getPixel(10, 32).g, 1.0, 0.02);
  EXPECT_NEAR(redAt(picture, 40), 1.0, 0.02) << "it goes along";
  EXPECT_NEAR(redAt(picture, 56), 0.0, 0.02);
}

TEST_F(PhSwitcherRender, AnIrisOpensFromTheMiddleAndCloses) {
  SwitcherFixture f(kBlack, kRed, kGreen);
  PhImage picture = changed(f, PhTransition::Iris, 0.5);
  EXPECT_NEAR(turnedAt(picture, 32, 32), 1.0, 0.02);
  EXPECT_NEAR(turnedAt(picture, 32, 12), 1.0, 0.02);
  EXPECT_NEAR(turnedAt(picture, 3, 3), 0.0, 0.02);
  f.switcher->setReverse(true);
  picture = changed(f, PhTransition::Iris, 0.5);
  EXPECT_NEAR(turnedAt(picture, 32, 32), 0.0, 0.02);
  EXPECT_NEAR(turnedAt(picture, 3, 3), 1.0, 0.02);
}

TEST_F(PhSwitcherRender, ADissolveTurnsAsManyGrainsAsItIsFar) {
  SwitcherFixture f(kBlack, kRed, kGreen);
  f.switcher->setGrain(2.0f);
  const PhImage picture = changed(f, PhTransition::Dissolve, 0.3);
  int turned = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      const double part = turnedAt(picture, x, y);
      EXPECT_TRUE(part < 0.02 || part > 0.98);
      EXPECT_NEAR(part, turnedAt(picture, x & ~1, y & ~1), 0.01) << "a grain";
      turned += part > 0.5 ? 1 : 0;
    }
  EXPECT_NEAR(turned / double(kSize * kSize), 0.3, 0.05);
}

TEST_F(PhSwitcherRender, ADipGoesThroughItsColour) {
  SwitcherFixture f(kBlack, kRed, kGreen);
  f.switcher->setColor(PhColor(0.2f, 0.4f, 0.8f, 1.0f));
  const PhColor halfway = changed(f, PhTransition::Dip, 0.5).getPixel(32, 32);
  EXPECT_NEAR(halfway.r, 0.2, 0.02);
  EXPECT_NEAR(halfway.g, 0.4, 0.02);
  EXPECT_NEAR(halfway.b, 0.8, 0.02);
  EXPECT_NEAR(changed(f, PhTransition::Dip, 0.25).getPixel(32, 32).r, 0.6,
              0.02);
}

TEST_F(PhSwitcherRender, APatternSaysWhatIsFirst) {
  SwitcherFixture f(kBlack, kRed, kGreen);
  // Without a picture it is a crossfade.
  EXPECT_NEAR(turnedAt(changed(f, PhTransition::Pattern, 0.5), 32, 32), 0.5,
              0.03);
  auto image = std::make_shared<PhImage>(2, 2, PhPixelFormat::RGBA8);
  image->setPixel(0, 0, PhColor(0.9f, 0.9f, 0.9f, 1.0f));
  image->setPixel(1, 0, PhColor(0.6f, 0.6f, 0.6f, 1.0f));
  image->setPixel(0, 1, PhColor(0.3f, 0.3f, 0.3f, 1.0f));
  image->setPixel(1, 1, PhColor(0.1f, 0.1f, 0.1f, 1.0f));
  auto pattern = std::make_shared<PhImageTextureResource>();
  pattern->pushImage(std::move(image));
  f.switcher->setPattern(PhRef<PhTextureResource>(pattern));
  const PhImage picture = changed(f, PhTransition::Pattern, 0.45);
  EXPECT_NEAR(turnedAt(picture, 2, 2), 0.0, 0.02);
  EXPECT_NEAR(turnedAt(picture, 61, 2), 0.0, 0.02);
  EXPECT_NEAR(turnedAt(picture, 2, 61), 1.0, 0.02);
  EXPECT_NEAR(turnedAt(picture, 61, 61), 1.0, 0.02);
}

TEST_F(PhSwitcherRender, TilesOpenOneAfterTheOther) {
  SwitcherFixture f(kBlack, kRed, kGreen);
  f.switcher->setTiles(4); // 16 pixels each
  const PhImage picture = changed(f, PhTransition::Tiles, 0.5);
  EXPECT_NEAR(turnedAt(picture, 8, 8), 1.0, 0.02);
  EXPECT_NEAR(turnedAt(picture, 0, 0), 1.0, 0.02) << "all of the first";
  EXPECT_NEAR(turnedAt(picture, 40, 40), 1.0, 0.02) << "the middle of this";
  EXPECT_NEAR(turnedAt(picture, 47, 47), 0.0, 0.02) << "and not its corner";
  EXPECT_NEAR(turnedAt(picture, 56, 8), 0.0, 0.02);
}

TEST_F(PhSwitcherRender, ShrinkGoesToAPointAndComesFromIt) {
  SwitcherFixture f(kBlack, kRed, kGreen);
  PhImage picture = changed(f, PhTransition::Shrink, 0.5);
  EXPECT_NEAR(turnedAt(picture, 32, 32), 0.0, 0.02);
  EXPECT_NEAR(turnedAt(picture, 18, 18), 0.0, 0.02);
  EXPECT_NEAR(turnedAt(picture, 13, 32), 1.0, 0.02);
  f.switcher->setReverse(true);
  picture = changed(f, PhTransition::Shrink, 0.25);
  EXPECT_NEAR(turnedAt(picture, 32, 32), 1.0, 0.02);
  EXPECT_NEAR(turnedAt(picture, 20, 32), 0.0, 0.02);
}

TEST_F(PhSwitcherRender, AHueGoesColourByColour) {
  // Red is first of all, and grey last.
  SwitcherFixture red(kBlack, kRed, kGreen);
  EXPECT_NEAR(changed(red, PhTransition::Hue, 0.2).getPixel(32, 32).g, 1.0,
              0.02);
  SwitcherFixture grey(kBlack, PhColor(0.5f, 0.5f, 0.5f, 1.0f), kGreen);
  EXPECT_NEAR(changed(grey, PhTransition::Hue, 0.9).getPixel(32, 32).g, 0.5,
              0.02);
}
