#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhColorAdjust.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/color/PhColorLutResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhBloomComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhColorGradingComponent3d.hpp>
#include <scene/3d/components/PhEnvironmentComponent3d.hpp>
#include <scene/3d/components/PhLensEffectsComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhPanoramicCameraComponent3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGlowLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// What a scene does to its picture after drawing it: read back from a real
// render, because which order the passes go in, what they do to a transparent
// background and whether every view gets them are only visible in the pixels.
namespace {

constexpr int kSize = 128;
constexpr int kMiddle = kSize / 2;
constexpr float kStep = 1.0f / 255.0f;

class PhPostEffectsRender : public ::testing::Test {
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

bool PhPostEffectsRender::_engineReady = false;

float light(float signal) { return std::pow(signal, 2.2f); }

// A camera at the origin looking along +Z, and unlit spheres.
struct Stage {
  PhScene3d scene;
  std::vector<std::shared_ptr<void>> keep;
  std::shared_ptr<PhCameraComponent3d> camera;
  PhNode3d *effects = nullptr;

  Stage() {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto *node =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    camera = std::make_shared<PhCameraComponent3d>();
    node->addComponent(camera);
    camera->setResolution({kSize, kSize});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
    effects = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Effects"));
  }

  void ball(const PhVector3f &at, float radius, const PhColor &color) {
    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeSphereGeometry(radius, 24, 16));
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    keep.push_back(mesh);
    keep.push_back(material);
    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Ball"));
    node->transform().setPosition(at);
    auto meshComponent = std::make_shared<PhMeshComponent3d>();
    meshComponent->setMesh(PhRef<PhMesh3dResource>(mesh));
    node->addComponent(std::move(meshComponent));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    node->addComponent(std::move(renderer));
  }

  // One colour from edge to edge: the inside of a ball round the camera would
  // be culled, a big one in front is not.
  void wall(const PhColor &color) { ball({0.0f, 0.0f, 60.0f}, 50.0f, color); }

  template <typename T> std::shared_ptr<T> add() {
    auto component = std::make_shared<T>();
    effects->addComponent(component);
    return component;
  }

  PhImage render(bool fxaa = false) {
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(scene.clearColor());
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(fxaa);
    if (!renderer.render(scene) || !renderer.image())
      return {};
    const PhImage &drawn = *renderer.image();
    PhImage image(drawn.width(), drawn.height(), PhPixelFormat::RGBA8);
    std::memcpy(image.data(), drawn.data(),
                static_cast<size_t>(drawn.width()) * drawn.height() * 4);
    return image;
  }
};

// The largest difference between two pictures, in 8-bit steps.
int difference(const PhImage &a, const PhImage &b) {
  if (a.width() != b.width() || a.height() != b.height())
    return 256;
  int most = 0;
  for (size_t i = 0; i < static_cast<size_t>(a.width()) * a.height() * 4; ++i)
    most = std::max(most, std::abs(int(a.data()[i]) - int(b.data()[i])));
  return most;
}

} // namespace

// ── Bloom
// ─────────────────────────────────────────────────────────────────────

TEST_F(PhPostEffectsRender, BloomSpreadsEvenlyAroundALight) {
  Stage stage;
  stage.ball({0.0f, 0.0f, 10.0f}, 0.6f, PhColor(4.0f, 4.0f, 4.0f, 1.0f));
  const PhImage without = stage.render();
  if (!without.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  auto bloom = stage.add<PhBloomComponent3d>();
  const PhImage with = stage.render();

  EXPECT_EQ(without.getPixel(kMiddle + 20, kMiddle).r, 0.0f);
  float last = 1.0f;
  for (int away : {12, 20, 30, 45}) {
    const float right = with.getPixel(kMiddle + away, kMiddle).r;
    EXPECT_GT(right, 0.0f) << away << " pixels away";
    EXPECT_LT(right, last) << away << " pixels away";
    last = right;
    // The middle lies between pixels, so the other side is one nearer.
    EXPECT_NEAR(with.getPixel(kMiddle - 1 - away, kMiddle).r, right, 4 * kStep);
    EXPECT_NEAR(with.getPixel(kMiddle, kMiddle + away).r, right, 4 * kStep);
    EXPECT_NEAR(with.getPixel(kMiddle, kMiddle - 1 - away).r, right, 4 * kStep);
  }
}

TEST_F(PhPostEffectsRender, BloomIsAsBrightAsItsIntensity) {
  Stage stage;
  stage.ball({0.0f, 0.0f, 10.0f}, 0.6f, PhColor(4.0f, 4.0f, 4.0f, 1.0f));
  auto bloom = stage.add<PhBloomComponent3d>();
  bloom->setIntensity(1.0f);
  const PhImage one = stage.render();
  if (!one.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  bloom->setIntensity(2.0f);
  const PhImage two = stage.render();

  const float once = light(one.getPixel(kMiddle + 16, kMiddle).r);
  const float twice = light(two.getPixel(kMiddle + 16, kMiddle).r);
  ASSERT_GT(once, 0.01f);
  ASSERT_LT(twice, 0.95f);
  EXPECT_NEAR(twice / once, 2.0f, 0.1f);

  bloom->setIntensity(0.0f);
  const PhImage none = stage.render();
  bloom->setEnabled(false);
  EXPECT_EQ(difference(none, stage.render()), 0);
}

TEST_F(PhPostEffectsRender, WhatIsBelowTheThresholdDoesNotGlow) {
  Stage stage;
  stage.ball({0.0f, 0.0f, 10.0f}, 0.6f, PhColor(0.4f, 0.4f, 0.4f, 1.0f));
  const PhImage without = stage.render();
  if (!without.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  auto bloom = stage.add<PhBloomComponent3d>();
  // One step: the picture is dithered as soon as there is an effect.
  EXPECT_LE(difference(without, stage.render()), 1);
  bloom->setThreshold(0.1f);
  EXPECT_GT(difference(without, stage.render()), 1);
}

// Shown over black, the light around an object on nothing is the light it has
// in front of black: the alpha it brings neither hides it nor adds to it.
TEST_F(PhPostEffectsRender, BloomOverNothingCoversAsMuchAsItShows) {
  auto draw = [](float backgroundAlpha) {
    Stage stage;
    stage.ball({0.0f, 0.0f, 10.0f}, 0.6f, PhColor(4.0f, 2.0f, 1.0f, 1.0f));
    stage.add<PhBloomComponent3d>();
    stage.scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, backgroundAlpha));
    return stage.render(true);
  };
  const PhImage black = draw(1.0f);
  if (!black.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const PhImage nothing = draw(0.0f);

  for (int away : {14, 24, 40}) {
    const PhColor over = nothing.getPixel(kMiddle + away, kMiddle);
    const PhColor in = black.getPixel(kMiddle + away, kMiddle);
    EXPECT_GT(over.a, 0.0f);
    EXPECT_LT(over.a, 1.0f);
    EXPECT_FLOAT_EQ(in.a, 1.0f);
    EXPECT_NEAR(over.r * over.a, in.r, 3 * kStep) << away;
    EXPECT_NEAR(over.g * over.a, in.g, 3 * kStep) << away;
    EXPECT_NEAR(over.b * over.a, in.b, 3 * kStep) << away;
  }
}

// A light right behind the panoramic camera is cut in two by the edges of the
// picture; its glow has to come out of both sides alike.
TEST_F(PhPostEffectsRender, BloomGoesOverAPanoramasSeam) {
  Stage stage;
  // Beside the seam, so that all of it is at one edge of the picture.
  stage.ball({1.6f, 0.0f, 10.0f}, 1.0f, PhColor(6.0f, 6.0f, 6.0f, 1.0f));
  stage.add<PhBloomComponent3d>();
  auto target = std::make_shared<PhRenderTextureResource>();
  target->setSize(256, 128);
  target->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto camera = std::make_shared<PhPanoramicCameraComponent3d>();
  camera->setLayout(PhEnvironmentLayout::Equirectangular);
  camera->setFaceSize(128);
  camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));
  stage.effects->addComponent(camera);
  stage.scene.load();
  if (!stage.render().isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const auto image = target->acquireImage();
  ASSERT_TRUE(image && image->isValid());

  const float left = image->getPixel(0, 64).r;
  const float right = image->getPixel(255, 64).r;
  EXPECT_GT(std::min(left, right), 0.05f);
  EXPECT_NEAR(left, right, 0.08f) << "the glow stops at the seam";
}

// ── Grading
// ───────────────────────────────────────────────────────────────────

TEST_F(PhPostEffectsRender, GradingIsTheSameArithmeticAsALayers) {
  Stage stage;
  stage.wall(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  const PhImage plain = stage.render();
  if (!plain.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_NEAR(plain.getPixel(kMiddle, kMiddle).r, 0.7f, 2 * kStep);
  auto grading = stage.add<PhColorGradingComponent3d>();
  EXPECT_EQ(difference(plain, stage.render()), 0) << "neutral settings";

  PhColorAdjust adjust;
  adjust.contrast = 1.3f;
  adjust.saturation = 0.6f;
  adjust.hue = 25.0f;
  adjust.gamma = 1.4f;
  adjust.brightness = 0.05f;
  grading->setAdjust(adjust);
  const PhColor want = adjust.apply(plain.getPixel(kMiddle, kMiddle));
  const PhColor got = stage.render().getPixel(kMiddle, kMiddle);
  EXPECT_NEAR(got.r, want.r, 3 * kStep);
  EXPECT_NEAR(got.g, want.g, 3 * kStep);
  EXPECT_NEAR(got.b, want.b, 3 * kStep);
}

// Lifting black is for what is in the picture, not for what is not.
TEST_F(PhPostEffectsRender, GradingLeavesNothingAsNothing) {
  Stage stage;
  stage.scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  stage.ball({0.0f, 0.0f, 10.0f}, 0.6f, PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  stage.add<PhColorGradingComponent3d>()->setBrightness(0.5f);
  const PhImage image = stage.render(true);
  if (!image.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_EQ(image.getPixel(4, 4).a, 0.0f);
  EXPECT_EQ(image.getPixel(kMiddle, kMiddle).a, 1.0f);
}

// ── Lens
// ──────────────────────────────────────────────────────────────────────

TEST_F(PhPostEffectsRender, TheVignetteIsInTheCorners) {
  Stage stage;
  stage.wall(PhColor(0.6f, 0.6f, 0.6f, 1.0f));
  const PhImage plain = stage.render(true);
  if (!plain.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  auto lens = stage.add<PhLensEffectsComponent3d>();
  EXPECT_EQ(difference(plain, stage.render(true)), 0) << "all at nothing";
  lens->setVignette(1.0f);
  lens->setVignetteSoftness(0.5f);
  const PhImage image = stage.render(true);
  const float whole = plain.getPixel(kMiddle, kMiddle).r;
  ASSERT_NEAR(whole, 0.6f, 2 * kStep);
  EXPECT_NEAR(image.getPixel(kMiddle, kMiddle).r, whole, kStep);
  for (int x : {0, kSize - 1})
    for (int y : {0, kSize - 1})
      EXPECT_LT(image.getPixel(x, y).r, 0.12f);
}

TEST_F(PhPostEffectsRender,
       ChromaticAberrationPartsRedFromBlueAwayFromTheMiddle) {
  Stage stage;
  stage.ball({3.6f, 0.0f, 10.0f}, 0.7f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  stage.add<PhLensEffectsComponent3d>()->setChromaticAberration(1.0f);
  const PhImage image = stage.render();
  if (!image.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  double red = 0, redAt = 0, blue = 0, blueAt = 0;
  for (int x = 0; x < kSize; ++x) {
    const PhColor pixel = image.getPixel(x, kMiddle);
    red += pixel.r;
    redAt += pixel.r * x;
    blue += pixel.b;
    blueAt += pixel.b * x;
  }
  ASSERT_GT(red, 1.0);
  ASSERT_GT(blue, 1.0);
  EXPECT_GT(std::abs(redAt / red - blueAt / blue), 0.3);
}

TEST_F(PhPostEffectsRender, GrainIsTheScenesTimeAndNothingElse) {
  Stage stage;
  stage.wall(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  auto lens = stage.add<PhLensEffectsComponent3d>();
  lens->setGrain(0.6f);
  stage.scene.load();
  stage.scene.start();
  const PhImage first = stage.render();
  if (!first.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_EQ(difference(first, stage.render()), 0) << "no time has passed";
  stage.scene.update(0.1);
  const PhImage later = stage.render();
  EXPECT_GT(difference(first, later), 8);
  // Grain, not a change of exposure.
  double sums[2] = {};
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      sums[0] += first.getPixel(x, y).g;
      sums[1] += later.getPixel(x, y).g;
    }
  EXPECT_NEAR(sums[0] / sums[1], 1.0, 0.01);

  stage.scene.stop();
  stage.scene.start();
  EXPECT_EQ(difference(first, stage.render()), 0) << "from the start again";
  stage.scene.stop();
}

// ── Every view of a scene
// ─────────────────────────────────────────────────────

// A camera's texture shows the scene as the viewport does: the environment's
// exposure and curve, and the effects.
TEST_F(PhPostEffectsRender, ACamerasTextureIsGradedAsTheViewIs) {
  Stage stage;
  stage.wall(PhColor(0.7f, 0.5f, 0.3f, 1.0f));
  auto sky = std::make_shared<PhImage>(8, 4, PhImage::Format::RGBA8);
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 8; ++x)
      sky->setPixel(x, y, PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(sky);
  texture->prepareGpuResources();
  auto environment = stage.add<PhEnvironmentComponent3d>();
  environment->setTexture(PhRef<PhTextureResource>(texture));
  environment->setToneMapping(PhToneMapping::Reinhard);
  environment->setExposure(0.6f);
  stage.add<PhColorGradingComponent3d>()->setSaturation(0.3f);
  stage.add<PhLensEffectsComponent3d>()->setVignette(0.8f);

  auto target = std::make_shared<PhRenderTextureResource>();
  target->setSize(kSize, kSize);
  auto *node =
      stage.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Second"));
  auto second = std::make_shared<PhCameraComponent3d>();
  second->setResolution({kSize, kSize});
  second->setPerspective(60.0f, 0.1f, 100.0f);
  second->setTargetTexture(PhRef<PhRenderTextureResource>(target));
  node->addComponent(second);
  stage.scene.load();

  const PhImage view = stage.render(true);
  if (!view.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const auto image = target->acquireImage();
  ASSERT_TRUE(image && image->isValid());
  for (int at : {2, 30, kMiddle}) {
    const PhColor a = view.getPixel(at, at);
    const PhColor b = image->getPixel(at, at);
    EXPECT_GT(a.r, 0.02f) << at;
    EXPECT_NEAR(a.r, b.r, 2 * kStep) << at;
    EXPECT_NEAR(a.g, b.g, 2 * kStep) << at;
    EXPECT_NEAR(a.b, b.b, 2 * kStep) << at;
  }
}

// ── A canvas's glow
// ───────────────────────────────────────────────────────────

namespace {

struct GlowingCanvas {
  PhSceneComposite scene;
  PhLayer *node = nullptr;
  std::shared_ptr<PhCanvasLayerComponent> canvas;

  explicit GlowingCanvas(const PhColor &tint, float backgroundAlpha = 1.0f) {
    node = scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    node->setSize({kSize, kSize});
    canvas = std::make_shared<PhCanvasLayerComponent>();
    canvas->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, backgroundAlpha));
    node->addComponent(canvas);
    auto *fill = node->addChild(std::make_unique<PhLayer>("Fill"));
    fill->setSize({24.0f, 24.0f});
    auto renderer = std::make_shared<PhRendererLayerComponent>();
    renderer->setTint(tint);
    fill->addComponent(std::move(renderer));
  }

  std::shared_ptr<PhGlowLayerComponent> glow() {
    auto component = std::make_shared<PhGlowLayerComponent>();
    node->addComponent(component);
    return component;
  }

  // As the canvas holds it: premultiplied.
  PhImage read() {
    scene.beginRenderEpoch();
    int w = 0, h = 0;
    auto texture = canvas->renderToTexture(w, h);
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!texture || !gs || !gs->device() ||
        texture->format() != PhGpuTextureFormat::RGBA8)
      return {};
    auto cb = gs->device()->acquireCommandBuffer();
    PhImage image(w, h, PhPixelFormat::RGBA8);
    if (!cb || !texture->download(*cb, image.data()))
      return {};
    cb->submit(/*waitForIdle=*/true);
    return image;
  }
};

} // namespace

TEST_F(PhPostEffectsRender, ACanvasGlowsAroundWhatIsBright) {
  GlowingCanvas white(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const PhImage plain = white.read();
  if (!plain.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  auto glow = white.glow();
  const PhImage glowing = white.read();
  EXPECT_EQ(plain.getPixel(kMiddle + 20, kMiddle).r, 0.0f);
  EXPECT_GT(glowing.getPixel(kMiddle + 20, kMiddle).r, 0.05f);
  EXPECT_EQ(glowing.getPixel(kMiddle, kMiddle).r, 1.0f);
  glow->setIntensity(0.0f);
  EXPECT_EQ(difference(plain, white.read()), 0);

  GlowingCanvas grey(PhColor(0.4f, 0.4f, 0.4f, 1.0f));
  const PhImage dull = grey.read();
  grey.glow();
  EXPECT_EQ(difference(dull, grey.read()), 0) << "nothing bright enough";
}

TEST_F(PhPostEffectsRender, AGlowOnASeeThroughCanvasBringsItsOwnCoverage) {
  GlowingCanvas opaque(PhColor(1.0f, 0.8f, 0.6f, 1.0f));
  GlowingCanvas open(PhColor(1.0f, 0.8f, 0.6f, 1.0f), 0.0f);
  opaque.glow();
  open.glow();
  const PhImage black = opaque.read();
  const PhImage nothing = open.read();
  if (!black.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  for (int away : {16, 24, 36}) {
    const PhColor in = black.getPixel(kMiddle + away, kMiddle);
    const PhColor over = nothing.getPixel(kMiddle + away, kMiddle);
    EXPECT_GT(in.r, 2 * kStep) << away;
    EXPECT_NEAR(over.r, in.r, 2 * kStep) << away;
    EXPECT_NEAR(over.b, in.b, 2 * kStep) << away;
    EXPECT_NEAR(over.a, std::max({over.r, over.g, over.b}), 2 * kStep) << away;
  }
}

// Bands are runs of one value with a step between them. Dithered, the two
// values either side of a step are mixed.
TEST_F(PhPostEffectsRender, AGlowsFalloffHasNoBands) {
  GlowingCanvas canvas(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  canvas.glow()->setRadius(1.0f);
  const PhImage image = canvas.read();
  if (!image.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  int turns = 0;
  for (int x = kMiddle + 16; x < kSize - 2; ++x) {
    const float step =
        image.getPixel(x + 1, kMiddle).r - image.getPixel(x, kMiddle).r;
    if (step > 0.0f)
      ++turns;
    EXPECT_LT(step, 1.5f * kStep) << x;
  }
  EXPECT_GT(turns, 0) << "a clean staircase: not dithered";
}
