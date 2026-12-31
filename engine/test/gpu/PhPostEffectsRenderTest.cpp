#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhColorSpace.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <math/PhHalf.hpp>
#include <render/PhColorAdjust.hpp>
#include <render/PhColorTransformProvider.hpp>
#include <render/PhPostEffects.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhSkin3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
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
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhMotionBlurComponent3d.hpp>
#include <scene/3d/components/PhPanoramicCameraComponent3d.hpp>
#include <scene/3d/components/PhSkinComponent3d.hpp>
#include <scene/3d/components/PhViewTransformComponent3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGlowLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include "PhTestProviders.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <numbers>
#include <string>
#include <tuple>
#include <utility>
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

  PhNode3d *ball(const PhVector3f &at, float radius, const PhColor &color,
                 PhNode3d *under = nullptr) {
    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeSphereGeometry(radius, 24, 16));
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    keep.push_back(mesh);
    keep.push_back(material);
    auto *node = (under ? under : scene.rootNode())
                     ->addChild(std::make_unique<PhNode3d>("Ball"));
    node->transform().setPosition(at);
    auto meshComponent = std::make_shared<PhMeshComponent3d>();
    meshComponent->setMesh(PhRef<PhMesh3dResource>(mesh));
    node->addComponent(std::move(meshComponent));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    node->addComponent(std::move(renderer));
    return node;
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

// What a lens mirrors within itself is across the middle from the light, and
// the light itself is as it was.
TEST_F(PhPostEffectsRender, AFlaresGhostIsAcrossTheMiddle) {
  Stage stage;
  // 28 pixels to the right of the middle, and 14 up.
  stage.ball({2.5f, 1.25f, 10.0f}, 0.4f, PhColor(4.0f, 4.0f, 4.0f, 1.0f));
  auto bloom = stage.add<PhBloomComponent3d>();
  bloom->setIntensity(0.0f);
  const PhImage plain = stage.render();
  if (!plain.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  // Which side of the picture is which is the camera's to say.
  const int side = plain.getPixel(kMiddle + 28, kMiddle - 14).r > 0.5f ? 1 : -1;
  ASSERT_GT(plain.getPixel(kMiddle + side * 28, kMiddle - 14).r, 0.5f);

  bloom->setFlare(1.0f);
  bloom->setFlareGhosts(1);
  bloom->setFlareHalo(0.0f);
  const PhImage ghost = stage.render();
  EXPECT_GT(ghost.getPixel(kMiddle - side * 28, kMiddle + 14).r, 0.3f);
  EXPECT_LT(light(ghost.getPixel(kMiddle + side * 28, kMiddle + 14).r), 0.01f);
  EXPECT_LT(light(ghost.getPixel(kMiddle - side * 28, kMiddle - 14).r), 0.01f);

  // The ring, on the side the light is on.
  bloom->setFlareGhosts(0);
  bloom->setFlareHalo(0.25f);
  const PhImage ring = stage.render();
  double all = 0.0, onIt = 0.0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      if (plain.getPixel(x, y).r > 0.0f)
        continue;
      const float seen = light(ring.getPixel(x, y).r);
      const float away = std::hypot(x + 0.5f - kMiddle, y + 0.5f - kMiddle);
      all += seen;
      if (std::abs(away - 0.25f * kSize) < 0.1f * kSize)
        onIt += seen;
    }
  EXPECT_GT(all, 1.0);
  EXPECT_GT(onIt, 0.95 * all);
}

TEST_F(PhPostEffectsRender, StreaksGoTheWayTheyAreTold) {
  Stage stage;
  stage.ball({0.0f, 0.0f, 10.0f}, 0.5f, PhColor(4.0f, 4.0f, 4.0f, 1.0f));
  auto bloom = stage.add<PhBloomComponent3d>();
  bloom->setIntensity(0.0f);
  bloom->setStreaks(0.2f);
  bloom->setStreakLength(0.5f);
  const PhImage level = stage.render();
  if (!level.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  float last = 1.0f;
  for (int away : {12, 20, 30, 45}) {
    const float right = level.getPixel(kMiddle + away, kMiddle).r;
    EXPECT_GT(right, 0.02f) << away;
    EXPECT_LT(right, last) << away;
    last = right;
    EXPECT_NEAR(level.getPixel(kMiddle - 1 - away, kMiddle).r, right, 0.03f);
    if (away > 12)
      EXPECT_LT(level.getPixel(kMiddle, kMiddle - 1 - away).r, 0.01f) << away;
  }
  bloom->setStreakAngle(90.0f);
  const PhImage upright = stage.render();
  EXPECT_LT(upright.getPixel(kMiddle + 25, kMiddle).r, 0.01f);
  EXPECT_NEAR(upright.getPixel(kMiddle, kMiddle + 25).r,
              level.getPixel(kMiddle + 25, kMiddle).r, 0.03f);
  bloom->setStreakCount(2);
  const PhImage cross = stage.render();
  EXPECT_GT(cross.getPixel(kMiddle + 25, kMiddle).r, 0.05f);
  EXPECT_GT(cross.getPixel(kMiddle, kMiddle + 25).r, 0.05f);
}

// Dust adds as much as it is bright, where there is a glow.
TEST_F(PhPostEffectsRender, DirtLightsUpInTheGlow) {
  Stage stage;
  stage.ball({0.0f, 0.0f, 10.0f}, 0.6f, PhColor(4.0f, 4.0f, 4.0f, 1.0f));
  auto bloom = stage.add<PhBloomComponent3d>();
  auto picture = std::make_shared<PhImage>(PhImage(2, 1, PhPixelFormat::RGBA8));
  picture->setPixel(0, 0, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  picture->setPixel(1, 0, PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto dirt = std::make_shared<PhImageTextureResource>();
  dirt->setImage(picture);
  dirt->prepareGpuResources();
  const PhImage clean = stage.render();
  if (!clean.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(dirt->isGpuReady());
  bloom->setDirt(PhRef<PhTextureResource>(dirt));
  const PhImage dirty = stage.render();
  const auto more = [&](int x) {
    return light(dirty.getPixel(x, kMiddle).r) /
           light(clean.getPixel(x, kMiddle).r);
  };
  EXPECT_NEAR(more(kMiddle - 40), 2.0f, 0.15f);
  EXPECT_NEAR(more(kMiddle + 40), 1.0f, 0.05f);
  bloom->setDirtStrength(0.0f);
  EXPECT_LE(difference(clean, stage.render()), 1);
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

// What is baked into a table is drawn as PhColorLook has it, after the controls
// and before the table that was set.
TEST_F(PhPostEffectsRender, GradingHasTheColouristsControls) {
  Stage stage;
  stage.wall(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  auto grading = stage.add<PhColorGradingComponent3d>();
  const PhImage plain = stage.render();
  if (!plain.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const auto expect = [&](const PhColor &want, const char *what) {
    const PhColor got = stage.render().getPixel(kMiddle, kMiddle);
    EXPECT_NEAR(got.r, want.r, 0.015f) << what;
    EXPECT_NEAR(got.g, want.g, 0.015f) << what;
    EXPECT_NEAR(got.b, want.b, 0.015f) << what;
  };
  grading->setTemperature(-0.8f);
  grading->setVibrance(1.5f);
  grading->setMidtones(PhColor(1.0f, 1.2f, 1.1f));
  const PhColor looked =
      grading->look().apply(plain.getPixel(kMiddle, kMiddle));
  expect(looked, "the look");

  PhColorLut swapped = PhColorLut::identity(9);
  for (int b = 0; b < 9; ++b)
    for (int g = 0; g < 9; ++g)
      for (int r = 0; r < 9; ++r)
        swapped.setEntry(r, g, b, PhColor(b / 8.0f, g / 8.0f, r / 8.0f));
  auto table = std::make_shared<PhColorLutResource>();
  table->setLut(std::move(swapped));
  grading->setLut(PhRef<PhColorLutResource>(table));
  expect(PhColor(looked.b, looked.g, looked.r), "and a table after it");
  grading->setTemperature(0.0f);
  grading->setVibrance(1.0f);
  grading->setMidtones(PhColor(1.0f, 1.0f, 1.0f));
  grading->setLut({});
  EXPECT_EQ(difference(plain, stage.render()), 0) << "nothing again";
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

// ── View transform
// ─────────────────────────────────────────────────────────────────────

namespace {

// A configuration of one display and view: swaps red and blue, and rolls light
// off as x / (x + 1), as a picture for SDR or for HDR (PQ, BT.2020).
class SwappingColor : public PhColorTransformProvider {
public:
  std::atomic<uint64_t> number{1};
  std::atomic<int> bakes{0};
  std::atomic<bool> fails{false};
  std::atomic<bool> pq{false};
  std::atomic<bool> askedHdr{false};

  std::string name() const override { return "Swapping"; }
  uint64_t revision() const override { return number; }
  std::vector<std::string> displays() const override { return {"Monitor"}; }
  std::vector<std::string> views(const std::string &, bool) const override {
    return {"Swapped"};
  }
  std::vector<std::string> looks() const override { return {}; }
  std::vector<std::string> colorSpaces() const override { return {}; }
  PhColorConversion toLight(const std::string &, std::string &) override {
    return {};
  }

  // The light a colour comes out as.
  static PhRgbF shown(const PhColor &light) {
    const auto roll = [](float x) { return x / (x + 1.0f); };
    return {roll(light.b), roll(light.g), roll(light.r)};
  }

  bool bakeView(const PhViewTransformRequest &request,
                PhBakedViewTransform &out, std::string &error) override {
    ++bakes;
    askedHdr = request.hdr;
    if (fails) {
      error = "It fails.";
      return false;
    }
    if (pq)
      out.output = {PhColorPrimaries::BT2020, PhColorTransfer::Pq};
    out.lut = PhColorLut::identity(request.size);
    out.lut.setInput(PhColorLutInput::Pq);
    for (int b = 0; b < out.lut.size(); ++b)
      for (int g = 0; g < out.lut.size(); ++g)
        for (int r = 0; r < out.lut.size(); ++r) {
          const PhRgbF signal = phLinearToSignal(
              shown(PhColor(out.lut.inputAt(r), out.lut.inputAt(g),
                            out.lut.inputAt(b))),
              out.output);
          out.lut.setEntry(r, g, b, PhColor(signal.r, signal.g, signal.b));
        }
    out.display = "Monitor";
    out.view = "Swapped";
    return true;
  }
};

void waitForTables() {
  ASSERT_TRUE(
      PhEngine::instance().getSubsystem<PhResourceServer>().waitForLoads(
          std::chrono::seconds(20)));
}

void expectShown(const PhImage &image, const PhColor &wall, const char *what) {
  const PhRgbF want = SwappingColor::shown(
      PhColor(light(wall.r), light(wall.g), light(wall.b)));
  const PhColor got = image.getPixel(kMiddle, kMiddle);
  EXPECT_NEAR(got.r, std::pow(want.r, 1.0f / 2.2f), 2 * kStep) << what;
  EXPECT_NEAR(got.g, std::pow(want.g, 1.0f / 2.2f), 2 * kStep) << what;
  EXPECT_NEAR(got.b, std::pow(want.b, 1.0f / 2.2f), 2 * kStep) << what;
}

} // namespace

TEST_F(PhPostEffectsRender, AViewTransformIsDrawnInPlaceOfTheCurve) {
  const PhColor wall(0.8f, 0.5f, 0.2f, 1.0f);
  const auto color = std::make_shared<SwappingColor>();
  PhTestProviders providers;
  providers.add<PhColorTransformProvider>(color);
  Stage stage;
  stage.wall(wall);
  const PhImage plain = stage.render();
  if (!plain.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  auto view = stage.add<PhViewTransformComponent3d>();
  // By name: a plugin built here may have brought another.
  view->setProvider("Swapping");
  EXPECT_LE(difference(plain, stage.render()), 1)
      << "until there is a table the picture is as it was";
  waitForTables();
  expectShown(stage.render(), wall, "an SDR view");
  EXPECT_FALSE(color->askedHdr);
  EXPECT_EQ(color->bakes, 1) << "one table, however many pictures";

  // The same view as an HDR signal comes out the same in an SDR picture.
  color->pq = true;
  ++color->number;
  stage.render();
  waitForTables();
  expectShown(stage.render(), wall, "an HDR view");
  EXPECT_EQ(color->bakes, 2);

  // Without a table the curve is back, and it says why.
  color->fails = true;
  ++color->number;
  stage.render();
  waitForTables();
  EXPECT_LE(difference(plain, stage.render()), 1);
  stage.scene.load();
  stage.scene.updateContent();
  EXPECT_EQ(view->status().severity, PhSeverity::Error);
  EXPECT_EQ(view->status().message, "It fails.");
}

TEST_F(PhPostEffectsRender, AViewTransformNeedsAProvider) {
  Stage stage;
  stage.wall(PhColor(0.8f, 0.5f, 0.2f, 1.0f));
  const PhImage plain = stage.render();
  if (!plain.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  auto view = stage.add<PhViewTransformComponent3d>();
  view->setProvider("Swapping");
  EXPECT_LE(difference(plain, stage.render()), 1);
  stage.scene.load();
  stage.scene.updateContent();
  EXPECT_EQ(view->status().severity, PhSeverity::Error);

  // One that comes later is taken up.
  const auto color = std::make_shared<SwappingColor>();
  PhTestProviders providers;
  providers.add<PhColorTransformProvider>(color);
  EXPECT_NE(view->displayOptions().find("\nMonitor"), std::string::npos);
  EXPECT_NE(view->viewOptions().find("\nSwapped"), std::string::npos);
  stage.scene.updateContent();
  EXPECT_TRUE(view->hasLiveContent()) << "a stopped scene has to be redrawn";
  waitForTables();
  EXPECT_GT(difference(plain, stage.render()), 20);
  stage.scene.updateContent();
  EXPECT_EQ(view->status().message, "Swapped on Monitor");
  EXPECT_FALSE(view->hasLiveContent());

  // Named, it is only that one.
  view->setProvider("Another");
  EXPECT_LE(difference(plain, stage.render()), 1);
}

// An HDR scene draws in light, 1.0 the reference white, and a colour outside
// BT.709 keeps the negative channel it has there.
TEST_F(PhPostEffectsRender, AViewTransformInAnHdrScene) {
  const auto color = std::make_shared<SwappingColor>();
  color->pq = true;
  PhTestProviders providers;
  providers.add<PhColorTransformProvider>(color);

  auto *device = PhEngine::instance().getSubsystem<PhGpuServer>().device();
  auto source = device->newTexture();
  auto target = device->newTexture();
  const auto prepare = [](PhGpuTexture &texture) {
    texture.setType(PhGpuTextureType::Texture2D);
    texture.setFormat(PhGpuTextureFormat::RGBA16F);
    texture.setUsage(PhGpuTextureUsage::ColorTarget |
                     PhGpuTextureUsage::Sampler);
    texture.setSize(1, 1);
    texture.setMipLevels(1);
    return texture.create();
  };
  if (!prepare(*source) || !prepare(*target))
    GTEST_SKIP() << "no float targets";

  PhBakedViewTransform baked;
  std::string error;
  ASSERT_TRUE(color->bakeView({.hdr = true}, baked, error));
  // Every light as the green of BT.2020.
  const PhColorSpace pq = baked.output;
  const PhRgbF green =
      phSignalToLinear({0.0f, phNitsToPq(kPhReferenceWhiteNits), 0.0f}, pq);
  ASSERT_LT(green.r, -0.1f);
  PhColorLut wide = PhColorLut::identity(2);
  wide.setInput(PhColorLutInput::Pq);
  for (int i = 0; i < 8; ++i)
    wide.setEntry(i & 1, (i >> 1) & 1, (i >> 2) & 1,
                  PhColor(0.0f, phNitsToPq(kPhReferenceWhiteNits), 0.0f, 1.0f));

  const auto expectLight = [&](PhColorLut lut, const PhRgbF &want) {
    auto table = PhColorLutTable::make(std::move(lut));
    table->useTexture();
    PhPostEffects effects;
    effects.viewTransform = {.table = table, .output = pq};
    PhPostProcessChain chain;
    chain.setFormat(PhGpuTextureFormat::RGBA16F);
    chain.setSize(1, 1);
    chain.setFxaaEnabled(false);
    chain.setExposure(2.0f);
    chain.setEffects(effects);

    std::lock_guard lock(PhGpuServer::renderMutex());
    auto cb = device->acquireCommandBuffer();
    PhGpuColorTargetInfo clear;
    clear.texture = source.get();
    clear.clearColor = PhColor(4.0f, 0.5f, 0.05f, 1.0f);
    ASSERT_TRUE(cb->beginRenderPass(&clear, 1, nullptr));
    cb->endRenderPass();
    ASSERT_TRUE(chain.render(*cb, *source, *target));
    uint16_t halves[4] = {};
    ASSERT_TRUE(target->download(*cb, halves));
    EXPECT_NEAR(phHalfToFloat(halves[0]), want.r, 0.01f);
    EXPECT_NEAR(phHalfToFloat(halves[1]), want.g, 0.01f);
    EXPECT_NEAR(phHalfToFloat(halves[2]), want.b, 0.01f);
  };
  expectLight(std::move(baked.lut),
              SwappingColor::shown(PhColor(8.0f, 1.0f, 0.1f)));
  expectLight(std::move(wide), green);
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

// Through an anamorphic lens the disc is as high, half as wide, and the same
// light.
TEST_F(PhPostEffectsRender, DepthOfFieldOfAnAnamorphicLensIsTall) {
  Stage stage;
  const float signal = std::pow(20.0f, 1.0f / 2.2f);
  stage.ball({0.0f, 0.0f, 40.0f}, 0.4f, PhColor(signal, signal, signal, 1.0f));
  auto blur = stage.add<PhDepthOfFieldComponent3d>();
  blur->setFocusDistance(1.0f);
  blur->setAperture(0.1f);
  blur->setMaxBlur(0.1f);
  const PhImage round = stage.render();
  if (!round.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  blur->setBokehAspect(0.5f);
  const PhImage tall = stage.render();
  // How far from the middle half of the light is, across and down.
  const auto wide = [](const PhImage &image, bool across) {
    double sum = 0.0, moment = 0.0;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x) {
        const double lit = light(image.getPixel(x, y).r);
        const double away = (across ? x : y) + 0.5 - kMiddle;
        sum += lit;
        moment += lit * away * away;
      }
    return std::sqrt(moment / sum);
  };
  EXPECT_NEAR(wide(round, true) / wide(round, false), 1.0, 0.05);
  EXPECT_NEAR(wide(tall, true) / wide(tall, false), 0.5, 0.08);
  EXPECT_NEAR(wide(tall, false) / wide(round, false), 1.0, 0.08);
  EXPECT_NEAR(lightOf(tall) / lightOf(round), 1.0, 0.12);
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

// ── Motion blur
// ────────────────────────────────────────────────────────────────

namespace {

// A stage whose camera is somewhere else a frame (1/60 s) before what is drawn.
struct MovingStage : Stage {
  std::shared_ptr<PhMotionBlurComponent3d> blur;

  MovingStage() {
    blur = add<PhMotionBlurComponent3d>();
    blur->setShutterAngle(360.0f);
    blur->setMaxBlur(0.2f);
    EXPECT_FLOAT_EQ(scene.resolvedFps(), 60.0f);
  }
  PhImage drawAt(double time) {
    scene.advanceContent(time);
    return render();
  }
  PhImage move(const PhVector3f &from, const PhVector3f &to,
               double seconds = 1.0 / 60.0) {
    camera->node()->transform().setPosition(from);
    drawAt(1.0);
    camera->node()->transform().setPosition(to);
    return drawAt(1.0 + seconds);
  }
};

// The first and the last lit pixel of the middle row.
std::pair<int, int> litSpan(const PhImage &image, float atLeast = 0.02f) {
  int first = kSize, last = -1;
  for (int x = 0; x < kSize; ++x)
    if (light(image.getPixel(x, kMiddle).r) > atLeast) {
      first = std::min(first, x);
      last = x;
    }
  return {first, last};
}

// Pixels a metre is wide at `metres`.
float pixelsAt(float metres) {
  return kMiddle / std::tan(std::numbers::pi_v<float> / 6) / metres;
}

} // namespace

// A thing is drawn out as far as the camera moved past it, evenly, to both
// sides of where it is now, and keeps its light.
TEST_F(PhPostEffectsRender, MotionBlurIsAsLongAsTheMovement) {
  MovingStage stage;
  stage.ball({0.0f, 0.0f, 10.0f}, 0.2f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const PhImage sharp = stage.drawAt(0.5);
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const auto [first, last] = litSpan(sharp);

  // 1.4 m past something 10 m away.
  const PhImage blurred = stage.move({-1.4f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
  const float way = 1.4f * pixelsAt(10.0f);
  ASSERT_NEAR(way, 15.5f, 0.2f);
  const auto [from, to] = litSpan(blurred);
  EXPECT_NEAR(first - from, way / 2, 1.6f);
  EXPECT_NEAR(to - last, way / 2, 1.6f);
  EXPECT_NEAR(lightOf(blurred) / lightOf(sharp), 1.0, 0.12);
  // Not above or below.
  for (int y = 0; y < kSize; ++y)
    if (std::abs(y - kMiddle) > 5) {
      EXPECT_LT(blurred.getPixel(kMiddle, y).r, 0.02f) << y;
    }
}

// So is one that moves before a camera that does not.
TEST_F(PhPostEffectsRender, MotionBlurOfWhatMovesByItself) {
  MovingStage stage;
  PhNode3d *const ball =
      stage.ball({0.0f, 0.0f, 10.0f}, 0.2f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const PhImage sharp = stage.drawAt(0.5);
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const auto moveBall = [&](double at) {
    ball->transform().setPosition({-1.4f, 0.0f, 10.0f});
    stage.drawAt(at);
    ball->transform().setPosition({0.0f, 0.0f, 10.0f});
    return stage.drawAt(at + 1.0 / 60.0);
  };
  const auto [first, last] = litSpan(sharp);
  const PhImage blurred = moveBall(1.0);
  const float way = 1.4f * pixelsAt(10.0f);
  const auto [from, to] = litSpan(blurred);
  EXPECT_NEAR(first - from, way / 2, 1.6f);
  EXPECT_NEAR(to - last, way / 2, 1.6f);
  EXPECT_NEAR(lightOf(blurred) / lightOf(sharp), 1.0, 0.12);
  // Drawn once more, the step is the same one.
  EXPECT_LT(difference(blurred, stage.render()), 2);
  // At rest again it is sharp.
  EXPECT_LT(difference(sharp, stage.drawAt(1.0 + 2.0 / 60.0)), 2);

  // Behind something else it is not seen to move.
  stage.ball({0.0f, 0.0f, 5.0f}, 0.4f, PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  const PhImage covered = stage.drawAt(2.0);
  EXPECT_LT(difference(covered, moveBall(3.0)), 3);
}

// What bends goes as far as what moves: by its vertices, which others take the
// place of, or by its bones, on the GPU or not.
TEST_F(PhPostEffectsRender, MotionBlurOfWhatBends) {
  enum class By { Node, Vertices, Bones, BonesOnCpu };
  struct Bending : MovingStage {
    By by;
    PhNode3d *ball = nullptr, *bone = nullptr;
    std::shared_ptr<PhMesh3d> rest =
        PhPrimitiveMesh3d::makeSphereGeometry(0.2f, 24, 16);
    std::shared_ptr<PhSkinComponent3d> skin;

    explicit Bending(By how) : by(how) {
      ball = MovingStage::ball({0.0f, 0.0f, 10.0f}, 0.2f,
                               PhColor(1.0f, 1.0f, 1.0f, 1.0f));
      if (by != By::Bones && by != By::BonesOnCpu)
        return;
      rest->setInfluences(
          std::vector<PhMesh3d::Influence>(rest->vertexCount()));
      mesh()->setMesh(rest);
      auto *skeleton = scene.rootNode()->createChild("Skeleton");
      skeleton->transform().setPosition({0.0f, 0.0f, 10.0f});
      bone = skeleton->createChild("Bone");
      auto joints = std::make_shared<PhSkin3dResource>();
      joints->setJoints({{"Bone", PhMatrix4f::Identity()}});
      skin = std::make_shared<PhSkinComponent3d>();
      skin->setSkin(PhRef<PhSkin3dResource>(joints));
      skin->setSkeleton(PhRef<PhNode3d>(skeleton));
      skin->setGpu(by == By::Bones);
      ball->addComponent(skin);
    }
    PhMesh3dResource *mesh() const {
      return ball->getComponent<PhMeshComponent3d>()->mesh().get();
    }
    PhImage at(double time, float x) {
      if (by == By::Node) {
        ball->transform().setPosition({x, 0.0f, 10.0f});
      } else if (bone) {
        bone->transform().setPosition({x, 0.0f, 0.0f});
      } else {
        auto moved = std::make_shared<PhMesh3d>(*rest);
        PhByteArray bytes = rest->vertexData();
        std::vector<PhMesh3d::Vertex> vertices(rest->vertexCount());
        std::memcpy(vertices.data(), bytes.data(), bytes.size());
        for (PhMesh3d::Vertex &vertex : vertices)
          vertex.position =
              PhVector3f(vertex.position.x() + x, vertex.position.y(),
                         vertex.position.z());
        moved->setVertexData(
            PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                        bytes.size()),
            rest->vertexCount());
        mesh()->setMesh(moved);
      }
      return drawAt(time);
    }
  };
  Bending node(By::Node);
  const PhImage before = node.at(1.0, -1.4f);
  if (!before.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const PhImage blurred = node.at(1.0 + 1.0 / 60.0, 0.0f);
  const PhImage rested = node.at(1.0 + 2.0 / 60.0, 0.0f);
  ASSERT_GT(difference(blurred, rested), 60);
  for (const By by : {By::Vertices, By::Bones, By::BonesOnCpu}) {
    SCOPED_TRACE(static_cast<int>(by));
    Bending other(by);
    EXPECT_LE(difference(before, other.at(1.0, -1.4f)), 2);
    EXPECT_EQ(by == By::Bones, other.skin && other.skin->gpuSkinnedMesh())
        << "bent elsewhere than it should be";
    EXPECT_LE(difference(blurred, other.at(1.0 + 1.0 / 60.0, 0.0f)), 3);
    // Drawn once more, the step is the same one.
    EXPECT_LE(difference(blurred, other.render()), 3);
    EXPECT_LE(difference(rested, other.at(1.0 + 2.0 / 60.0, 0.0f)), 2);
    // While its node moves as well it goes both ways.
    PhNode3d *const all = other.bone ? other.bone->parent() : other.ball;
    all->transform().setPosition({0.7f, 0.0f, 10.0f});
    other.at(3.0, -2.1f);
    all->transform().setPosition({0.0f, 0.0f, 10.0f});
    EXPECT_LE(difference(blurred, other.at(3.0 + 1.0 / 60.0, 0.0f)), 3);
  }

  // Another mesh in its place did not come from where that one was.
  Bending other(By::Vertices);
  other.at(1.0, -1.4f);
  other.mesh()->setMesh(PhPrimitiveMesh3d::makeSphereGeometry(0.2f, 25, 16));
  const PhImage replaced = other.drawAt(1.0 + 1.0 / 60.0);
  EXPECT_LE(difference(replaced, other.drawAt(1.0 + 2.0 / 60.0)), 1);
}

// A camera that goes along with it sees it sharp, and all else drawn out.
// Copies are blurred as a node for each is, some of them hidden, and stand
// still where they do.
TEST_F(PhPostEffectsRender, MotionBlurOfCopiesIsThatOfANodeForEach) {
  const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);
  const float apart = 1.6f;
  MovingStage nodes, copied;
  auto *group =
      nodes.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Group"));
  for (const float at : {-apart, apart})
    nodes.ball({at, 0.0f, 0.0f}, 0.3f, white, group);
  auto *node =
      copied.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Copies"));
  auto copies = std::make_shared<PhMeshCopiesComponent3d>();
  copies->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry(0.3f, 24, 16))));
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(white);
  copies->setMaterials({material});
  copies->change(&PhMeshCopySettings::gridCount, PhVector3i(3, 1, 1), "layout");
  copies->change(&PhMeshCopySettings::spacing, PhVector3f(apart, 1.0f, 1.0f),
                 "layout");
  auto data = std::make_shared<PhMeshCopyData>();
  data->shown = {1, 0, 1}; // not the one in the middle
  copies->setData(data);
  node->addComponent(copies);

  const auto drawAt = [&](double time, float x, float turned) {
    std::pair<PhImage, PhImage> both;
    for (auto [stage, moved, into] :
         {std::tuple(&nodes, group, &both.first),
          std::tuple(&copied, node, &both.second)}) {
      moved->transform().setPosition({x, 0.0f, 8.0f});
      moved->transform().setRotation(
          PhQuaternionf(PhVector3f(0.0f, 0.0f, 1.0f), turned));
      *into = stage->drawAt(time);
    }
    return both;
  };
  const auto [sharp, sharpCopies] = drawAt(1.0, -0.5f, 0.0f);
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LE(difference(sharp, sharpCopies), 3);
  const auto [blurred, blurredCopies] = drawAt(1.0 + 1.0 / 60.0, 0.3f, 0.2f);
  EXPECT_LE(difference(blurred, blurredCopies), 3);
  const auto [rested, restedCopies] = drawAt(1.0 + 2.0 / 60.0, 0.3f, 0.2f);
  EXPECT_LE(difference(rested, restedCopies), 3);
  EXPECT_GT(difference(blurred, rested), 60);
}
TEST_F(PhPostEffectsRender, MotionBlurSparesWhatTheCameraFollows) {
  MovingStage stage;
  PhNode3d *const ball =
      stage.ball({0.0f, 0.0f, 10.0f}, 0.2f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const PhImage sharp = stage.drawAt(0.5);
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  ball->transform().setPosition({-1.4f, 0.0f, 10.0f});
  stage.camera->node()->transform().setPosition({-1.4f, 0.0f, 0.0f});
  stage.drawAt(1.0);
  ball->transform().setPosition({0.0f, 0.0f, 10.0f});
  stage.camera->node()->transform().setPosition({0.0f, 0.0f, 0.0f});
  EXPECT_LT(difference(sharp, stage.drawAt(1.0 + 1.0 / 60.0)), 3);
}

// Half the shutter, half the way; the same movement in twice the time as much
// again less; and no more than it may.
TEST_F(PhPostEffectsRender, MotionBlurIsWhatTheShutterSees) {
  MovingStage stage;
  stage.ball({0.0f, 0.0f, 10.0f}, 0.2f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const PhVector3f from(-1.4f, 0.0f, 0.0f), to(0.0f, 0.0f, 0.0f);
  const auto length = [](const PhImage &image) {
    const auto [first, last] = litSpan(image);
    return last - first + 1;
  };
  const PhImage sharp = stage.drawAt(0.5);
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const int own = length(sharp);
  const int all = length(stage.move(from, to)) - own;
  EXPECT_NEAR(length(stage.move(from, to, 2.0 / 60.0)) - own, all / 2, 2);
  stage.blur->setShutterAngle(180.0f);
  EXPECT_NEAR(length(stage.move(from, to)) - own, all / 2, 2);
  stage.blur->setShutterAngle(360.0f);
  stage.blur->setMaxBlur(0.05f);
  EXPECT_NEAR(length(stage.move(from, to)) - own, 0.05f * kSize, 2);
}

// Turning draws out what is infinitely far, and moving does not.
TEST_F(PhPostEffectsRender, MotionBlurTellsNearFromFar) {
  MovingStage stage;
  stage.ball({0.0f, 0.0f, 90.0f}, 2.0f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const PhImage sharp = stage.drawAt(0.5);
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LT(
      difference(sharp, stage.move({-0.05f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f})),
      3);
  PhNode3d &eye = *stage.camera->node();
  eye.setEulerAngles({0.0f, 6.0f, 0.0f});
  stage.drawAt(1.0);
  eye.setEulerAngles({0.0f, 0.0f, 0.0f});
  const auto [first, last] = litSpan(stage.drawAt(1.0 + 1.0 / 60.0));
  const auto [from, to] = litSpan(sharp);
  const float way =
      std::tan(6.0f * std::numbers::pi_v<float> / 180.0f) * pixelsAt(1.0f);
  EXPECT_NEAR((last - first) - (to - from), way, 2.5f);
}

// What is near is drawn out over the far, which stays as it is where it shows.
TEST_F(PhPostEffectsRender, MotionBlurDrawsTheNearOverTheFar) {
  MovingStage stage;
  stage.ball({0.0f, 0.0f, 2.0f}, 0.2f, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  stage.wall(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  const PhImage sharp = stage.drawAt(0.5);
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const PhImage blurred = stage.move({-0.2f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
  int edge = kMiddle;
  while (sharp.getPixel(edge, kMiddle).r > 0.5f)
    ++edge;
  // Half of the time it is past where its edge is now, and never both there
  // and not.
  EXPECT_NEAR(light(blurred.getPixel(edge, kMiddle).r), 0.5f, 0.15f);
  for (int x = kMiddle; x < kMiddle + 30; ++x) {
    const PhColor at = blurred.getPixel(x, kMiddle);
    EXPECT_NEAR(light(at.r) + light(at.b), 1.0f, 0.1f) << x;
  }
  EXPECT_LT(blurred.getPixel(edge + 10, kMiddle).r, 0.05f);
}

// Nothing for a camera that is still, one that cut to another place, or one
// drawn again at the same moment without having moved in it.
TEST_F(PhPostEffectsRender, MotionBlurNeedsMovement) {
  MovingStage stage;
  stage.ball({0.0f, 0.0f, 10.0f}, 0.2f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const PhVector3f here(0.0f, 0.0f, 0.0f);
  const PhImage sharp = stage.drawAt(0.5);
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_EQ(difference(sharp, stage.move(here, here)), 0) << "still";
  EXPECT_EQ(difference(sharp, stage.move({-1.4f, 0.0f, 0.0f}, here, 5.0)), 0)
      << "not looked through meanwhile";

  PhNode3d &eye = *stage.camera->node();
  eye.setEulerAngles({0.0f, 90.0f, 0.0f});
  stage.drawAt(10.0);
  eye.setEulerAngles({0.0f, 0.0f, 0.0f});
  EXPECT_EQ(difference(sharp, stage.drawAt(10.0 + 1.0 / 60.0)), 0) << "a cut";

  // Every drawing of a step shows the step's movement.
  const PhImage blurred = stage.move({-1.4f, 0.0f, 0.0f}, here);
  EXPECT_GT(difference(sharp, blurred), 40);
  EXPECT_EQ(difference(blurred, stage.render()), 0);
  // Back in time is a new beginning.
  EXPECT_EQ(difference(sharp, stage.drawAt(0.9)), 0);

  // The view things are arranged in stays sharp.
  stage.move({-1.4f, 0.0f, 0.0f}, here);
  PhScene3dRenderer editor;
  editor.setSize(kSize, kSize);
  editor.setClearColor(stage.scene.clearColor());
  editor.postProcess().setFxaaEnabled(false);
  editor.postProcess().setToneMapping(PhToneMapping::None);
  ASSERT_TRUE(editor.renderEditor(stage.scene, *stage.camera, {}));
  EXPECT_LT(light(editor.image()->getPixel(kMiddle + 6, kMiddle).r), 0.02f);
}

// Through a lens that bends, with several samples, in a texture of another
// shape than the camera's, and without perspective.
TEST_F(PhPostEffectsRender, MotionBlurInACamerasTexture) {
  enum Kind { Plain, Msaa, Bends, Wide };
  auto draw = [](Kind kind, bool moves) {
    MovingStage stage;
    stage.ball({0.0f, 0.0f, 10.0f}, 0.3f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    auto target = std::make_shared<PhRenderTextureResource>();
    target->setSize(kind == Wide ? kSize * 2 : kSize, kSize);
    target->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    stage.camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));
    stage.camera->setAntiAliasing(
        kind == Msaa ? PhCameraComponent3d::AntiAliasing::MSAA4x
                     : PhCameraComponent3d::AntiAliasing::None);
    if (kind == Bends) {
      stage.camera->setDistortion(PhLensDistortion::BrownConrady);
      stage.camera->setDistortionCoefficients({0.01f, 0.0f, 0.0f, 0.0f, 0.0f});
      stage.camera->setDrawDistortion(true);
    }
    stage.scene.load();
    const PhVector3f here(0.0f, 0.0f, 0.0f);
    stage.move(moves ? PhVector3f(-1.0f, 0.0f, 0.0f) : here, here);
    int lit = 0;
    if (const auto image = target->acquireImage(); image && image->isValid())
      for (int x = 0; x < image->width(); ++x)
        lit += light(image->getPixel(x, kMiddle).r) > 0.02f;
    return lit;
  };
  if (draw(Plain, false) == 0)
    GTEST_SKIP() << "offscreen render unavailable";
  const float way = 1.0f * pixelsAt(10.0f);
  for (const Kind kind : {Plain, Msaa, Bends})
    EXPECT_NEAR(draw(kind, true) - draw(kind, false), way, 2.5f) << kind;
  // Twice as wide shows the middle half of the height, twice as large.
  EXPECT_NEAR(draw(Wide, true) - draw(Wide, false), 2.0f * way, 3.5f);
}

TEST_F(PhPostEffectsRender, MotionBlurWithoutPerspective) {
  for (const float metres : {3.0f, 60.0f}) {
    MovingStage other;
    other.camera->setOrthographic(-4.0f, 4.0f, -4.0f, 4.0f, 0.1f, 100.0f);
    other.ball({0.0f, 0.0f, metres}, 0.3f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    const PhImage sharp = other.drawAt(0.5);
    if (!sharp.isValid())
      GTEST_SKIP() << "offscreen render unavailable";
    const auto [first, last] = litSpan(sharp);
    const auto [from, to] =
        litSpan(other.move({-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}));
    // 8 m across the picture.
    EXPECT_NEAR((to - from) - (last - first), kSize / 8.0f, 2.0f) << metres;
  }
}

// What the edge of the picture cuts through fades across its outline as
// anywhere: inside and outside of that are worked out apart.
TEST_F(PhPostEffectsRender, MotionBlurHasNoStepAtThePicturesEdge) {
  MovingStage stage;
  stage.ball({-1.15f, 0.0f, 2.0f}, 0.2f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const PhImage sharp = stage.drawAt(0.5);
  if (!sharp.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(light(sharp.getPixel(0, kMiddle).r), 0.9f);
  const PhImage blurred = stage.move({-0.4f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
  float most = 0.0f;
  for (int x = 1; x < kMiddle; ++x)
    most = std::max(most, std::abs(light(blurred.getPixel(x, kMiddle).r) -
                                   light(blurred.getPixel(x - 1, kMiddle).r)));
  // Evenly over some 22 pixels.
  EXPECT_LT(most, 0.12f);
}
