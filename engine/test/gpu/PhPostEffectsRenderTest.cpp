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
#include <scene/3d/components/PhDepthOfFieldComponent3d.hpp>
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
#include <numbers>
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

// ── Depth of field
// ─────────────────────────────────────────────────────────────

namespace {

// The light of a picture's middle row, right of the middle.
std::vector<float> rightHalf(const PhImage &image) {
  std::vector<float> row;
  for (int x = kMiddle; x < kSize; ++x)
    row.push_back(light(image.getPixel(x, kMiddle).r));
  return row;
}

double lightOf(const PhImage &image) {
  double sum = 0.0;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x)
      sum += light(image.getPixel(x, y).r);
  return sum;
}

} // namespace

// The disc a far light becomes is as wide as the lens says, evenly lit, and as
// much light as before.
TEST_F(PhPostEffectsRender, DepthOfFieldSpreadsALightIntoADisc) {
  Stage stage;
  const float signal = std::pow(20.0f, 1.0f / 2.2f);
  stage.ball({0.0f, 0.0f, 40.0f}, 0.4f, PhColor(signal, signal, signal, 1.0f));
  auto blur = stage.add<PhDepthOfFieldComponent3d>();
  blur->setFocusDistance(40.0f);
  blur->setMaxBlur(0.1f);
  const PhImage sharp = stage.render();
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  blur->setEnabled(false);
  EXPECT_EQ(difference(sharp, stage.render()), 0) << "what is in focus stays";
  blur->setEnabled(true);

  // f = 12 mm / tan 30 = 20.8 mm, so at 1 m a point at 40 m is spread over
  // f / (2 N) / (1 - f) * (1 - 1 / 40) of the focal length.
  blur->setFocusDistance(1.0f);
  blur->setAperture(0.1f);
  const float focalPixels = kMiddle / std::tan(std::numbers::pi_v<float> / 6);
  const float radius = 0.0208f / (0.2f * 0.9792f) * 0.975f * focalPixels;
  ASSERT_NEAR(radius, 11.5f, 0.3f);
  // As much light as the ball sends (2 x 2 pixels), evenly over the disc.
  const float level =
      20.0f * 4.0f / (std::numbers::pi_v<float> * radius * radius);
  const std::vector<float> row = rightHalf(stage.render());
  for (int x = 0; x < static_cast<int>(radius) - 3; ++x)
    EXPECT_NEAR(row[x], level, 0.5f * level) << x;
  EXPECT_LT(row[static_cast<int>(radius) + 5], 0.1f * level);
}

TEST_F(PhPostEffectsRender, DepthOfFieldKeepsAsMuchLight) {
  Stage stage;
  stage.ball({0.0f, 0.0f, 20.0f}, 2.0f, PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  const PhImage sharp = stage.render();
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  auto blur = stage.add<PhDepthOfFieldComponent3d>();
  blur->setMaxBlur(0.1f);
  blur->setAperture(0.2f);
  for (const float focus : {1.5f, 200.0f}) {
    // Behind what is sharp, then before it.
    blur->setFocusDistance(focus);
    blur->setAperture(focus < 20.0f ? 0.4f : 0.02f);
    const PhImage blurred = stage.render();
    EXPECT_GT(difference(sharp, blurred), 40) << focus;
    EXPECT_NEAR(lightOf(blurred) / lightOf(sharp), 1.0, 0.1) << focus;
  }
}

// A sharp thing keeps its edge against a blurred background, and its colour
// does not run out into that.
TEST_F(PhPostEffectsRender, DepthOfFieldDoesNotSpreadWhatIsSharp) {
  Stage stage;
  stage.ball({0.0f, 0.0f, 5.0f}, 1.0f, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  stage.wall(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  const PhImage sharp = stage.render();
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  auto blur = stage.add<PhDepthOfFieldComponent3d>();
  // The nearest of the ball, which is what the middle row's edge is close to.
  blur->setFocusDistance(4.9f);
  blur->setAperture(0.2f);
  blur->setMaxBlur(0.1f);
  const PhImage blurred = stage.render();
  int edge = kMiddle;
  while (sharp.getPixel(edge, kMiddle).r > 0.5f)
    ++edge;
  for (int x = edge + 2; x < edge + 12; ++x)
    EXPECT_LT(blurred.getPixel(x, kMiddle).r, 0.25f) << x - edge;
  for (int x = kMiddle; x < edge - 2; ++x)
    EXPECT_GT(blurred.getPixel(x, kMiddle).r, 0.95f) << edge - x;
}

// What is near is spread over the sharp things beside it.
TEST_F(PhPostEffectsRender, DepthOfFieldSpreadsTheNearOverTheSharp) {
  Stage stage;
  stage.ball({0.0f, 0.0f, 1.0f}, 0.2f, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  stage.wall(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  const PhImage sharp = stage.render();
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  auto blur = stage.add<PhDepthOfFieldComponent3d>();
  blur->setFocusDistance(10.0f);
  blur->setAperture(0.1f);
  blur->setMaxBlur(0.08f);
  const PhImage blurred = stage.render();
  int edge = kMiddle;
  while (sharp.getPixel(edge, kMiddle).r > 0.5f)
    ++edge;
  const PhColor beside = blurred.getPixel(edge + 4, kMiddle);
  EXPECT_GT(beside.r, 0.2f);
  EXPECT_GT(beside.b, 0.2f);
  // Half its light crosses the edge.
  EXPECT_NEAR(light(blurred.getPixel(edge, kMiddle).r), 0.5f, 0.2f);
  EXPECT_LT(blurred.getPixel(kSize - 2, kMiddle).r, 0.05f);
}

// Over nothing the blurred edge is see-through, and over black the same
// picture as with a black background.
TEST_F(PhPostEffectsRender, DepthOfFieldOverNothingIsSeeThrough) {
  auto draw = [](float backgroundAlpha) {
    Stage stage;
    stage.ball({0.0f, 0.0f, 20.0f}, 2.0f, PhColor(0.8f, 0.6f, 0.4f, 1.0f));
    auto blur = stage.add<PhDepthOfFieldComponent3d>();
    blur->setFocusDistance(1.5f);
    blur->setAperture(0.4f);
    blur->setMaxBlur(0.1f);
    stage.scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, backgroundAlpha));
    return stage.render();
  };
  const PhImage black = draw(1.0f);
  if (!black.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const PhImage nothing = draw(0.0f);
  int partly = 0;
  for (int x = kMiddle; x < kSize; ++x) {
    const PhColor over = nothing.getPixel(x, kMiddle);
    partly += over.a > 0.1f && over.a < 0.9f;
    EXPECT_NEAR(light(over.r) * over.a, light(black.getPixel(x, kMiddle).r),
                6 * kStep)
        << x;
  }
  EXPECT_GE(partly, 3);
}

TEST_F(PhPostEffectsRender, DepthOfFieldFollowsItsTarget) {
  Stage stage;
  stage.ball({0.0f, 0.0f, 20.0f}, 2.0f, PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  const PhImage sharp = stage.render();
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  auto blur = stage.add<PhDepthOfFieldComponent3d>();
  blur->setFocusDistance(1.0f);
  blur->setAperture(0.4f);
  blur->setMaxBlur(0.1f);
  EXPECT_GT(difference(sharp, stage.render()), 40);

  auto *mark =
      stage.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Mark"));
  // Beside the ball and as far along the view, though further from the eye.
  mark->transform().setPosition({15.0f, 0.0f, 20.0f});
  blur->setFocusTarget(PhRef<PhNode3d>(mark));
  EXPECT_LE(difference(sharp, stage.render()), 1);
  mark->transform().setPosition({15.0f, 0.0f, 1.0f});
  EXPECT_GT(difference(sharp, stage.render()), 40);

  // The view things are arranged in stays sharp.
  PhScene3dRenderer editor;
  editor.setSize(kSize, kSize);
  editor.setClearColor(stage.scene.clearColor());
  editor.postProcess().setFxaaEnabled(false);
  editor.postProcess().setToneMapping(PhToneMapping::None);
  ASSERT_TRUE(editor.renderEditor(stage.scene, *stage.camera, {}));
  EXPECT_LT(light(editor.image()->getPixel(kSize - 20, kMiddle).r), 0.02f);
}

// A camera's texture is blurred the same with several samples, and through a
// lens that bends.
TEST_F(PhPostEffectsRender, DepthOfFieldInACamerasTexture) {
  auto draw = [](bool msaa, bool bends) {
    Stage stage;
    stage.ball({0.0f, 0.0f, 20.0f}, 2.0f, PhColor(0.8f, 0.8f, 0.8f, 1.0f));
    auto blur = stage.add<PhDepthOfFieldComponent3d>();
    blur->setFocusDistance(1.5f);
    blur->setAperture(0.4f);
    blur->setMaxBlur(0.1f);
    auto target = std::make_shared<PhRenderTextureResource>();
    target->setSize(kSize, kSize);
    target->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    stage.camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));
    stage.camera->setAntiAliasing(
        msaa ? PhCameraComponent3d::AntiAliasing::MSAA4x
             : PhCameraComponent3d::AntiAliasing::None);
    if (bends) {
      // As good as none in the middle, but drawn the long way round.
      stage.camera->setDistortion(PhLensDistortion::BrownConrady);
      stage.camera->setDistortionCoefficients({0.01f, 0.0f, 0.0f, 0.0f, 0.0f});
      stage.camera->setDrawDistortion(true);
    }
    stage.scene.load();
    stage.render();
    const auto image = target->acquireImage();
    PhImage copy;
    if (image && image->isValid()) {
      copy = PhImage(kSize, kSize, PhPixelFormat::RGBA8);
      std::memcpy(copy.data(), image->data(), size_t(kSize) * kSize * 4);
    }
    return copy;
  };
  const PhImage plain = draw(false, false);
  if (!plain.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  // Blurred at all: the ball alone would end 11 pixels from the middle.
  EXPECT_GT(light(plain.getPixel(kMiddle + 13, kMiddle).r), 0.02f);
  EXPECT_LT(difference(plain, draw(true, false)), 24);
  EXPECT_LT(difference(plain, draw(false, true)), 24);
  EXPECT_LT(difference(plain, draw(true, true)), 24);
}
