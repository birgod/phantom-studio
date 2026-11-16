#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSwitcherLayerComponent.hpp>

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

bool PhSwitcherRender::_engineReady = false;

struct SwitcherFixture {
  PhSceneComposite scene;
  PhCanvasLayerComponent *canvas = nullptr;
  PhSwitcherLayerComponent *switcher = nullptr;

  SwitcherFixture(const PhColor &background, const PhColor &a,
                  const PhColor &b) {
    auto *canvasLayer = scene.getRootLayer()->createChild("Canvas");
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

  PhColor centre() {
    // A new step, so the canvas and the switcher draw again.
    scene.beginRenderEpoch();
    int w = 0, h = 0;
    auto texture = canvas->renderToTexture(w, h);
    EXPECT_TRUE(texture);
    if (!texture)
      return {};
    auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
    auto cb = gs->getDevice()->acquireCommandBuffer();
    PhImage image;
    image.resize(w, h, PhImage::Format::RGBA8);
    EXPECT_TRUE(texture->download(*cb, image.data()));
    cb->submit(/*waitForIdle=*/true);
    return image.getPixel(kSize / 2, kSize / 2);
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
