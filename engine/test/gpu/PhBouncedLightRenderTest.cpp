#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhAmbientOcclusionComponent3d.hpp>
#include <scene/3d/components/PhBouncedLightComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhEnvironmentComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhScreenReflectionsComponent3d.hpp>
#include <scene/3d/components/PhTemporalAntialiasComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What light things in a picture throw on each other, held against what is
// known of how much of it a card on a floor throws on that.
namespace {

constexpr int kSize = 192;
constexpr double kFrame = 1.0 / 60.0;
constexpr float kWide = 2.4f;
constexpr float kTall = 1.6f;

class PhBouncedLightRender : public ::testing::Test {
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

bool PhBouncedLightRender::_engineReady = false;

struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhBouncedLightComponent3d> light;

  explicit Stage(bool bounces) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    camera = std::make_shared<PhCameraComponent3d>();
    auto *eye = add("Camera");
    eye->addComponent(camera);
    eye->transform().setPosition({0.0f, 1.6f, -5.0f});
    eye->transform().lookAt(PhVector3f(0.0f, 0.4f, 0.0f));
    camera->setResolution({kSize, kSize});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    scene.setRuntimeCamera(camera.get());
    // Without any lamp a scene is given one.
    auto lamp = std::make_shared<PhLightComponent3d>();
    lamp->setIntensity(0.0f);
    add("Lamp")->addComponent(lamp);
    if (bounces) {
      light = std::make_shared<PhBouncedLightComponent3d>();
      add("Bounces")->addComponent(light);
    }
  }
  PhNode3d *add(const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }
  PhNode3d *box(const PhVector3f &sides, const PhVector3f &at,
                std::shared_ptr<PhMaterial3dResource> material) {
    auto *node = add("Box");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(sides.x(), sides.y(), sides.z()))));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    node->addComponent(renderer);
    node->transform().setPosition(at);
    return node;
  }
  PhNode3d *glowing(const PhVector3f &sides, const PhVector3f &at,
                    const PhColor &color) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    return box(sides, at, material);
  }
  // Its top at 0. All it does is scatter: none of the light is mirrored.
  void floor(float gray = 0.8f, float metalness = 0.0f) {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(gray, gray, gray, 1.0f));
    material->setBaseMetalness(metalness);
    material->setSpecularWeight(metalness);
    material->setSpecularRoughness(1.0f - metalness);
    box({30.0f, 1.0f, 30.0f}, {0.0f, -0.5f, 0.0f}, material);
  }
  // It stands on the floor, facing the camera, its front at z = 0.
  void card(const PhColor &color) {
    glowing({kWide, kTall, 0.5f}, {0.0f, 0.5f * kTall, 0.25f}, color);
  }
  void white() {
    auto image = std::make_shared<PhImage>(16, 8, PhPixelFormat::RGBA8);
    for (int y = 0; y < 8; ++y)
      for (int x = 0; x < 16; ++x)
        image->setPixel(x, y, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(image);
    texture->prepareGpuResources();
    auto around = std::make_shared<PhEnvironmentComponent3d>();
    around->setToneMapping(PhToneMapping::None);
    around->setTexture(PhRef<PhTextureResource>(texture));
    add("Environment")->addComponent(around);
  }

  PhImage drawAt(double time) {
    scene.advanceContent(time);
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(scene.clearColor());
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(scene) || !renderer.image())
      return {};
    const PhImage &drawn = *renderer.image();
    PhImage image(drawn.width(), drawn.height(), PhPixelFormat::RGBA8);
    std::memcpy(image.data(), drawn.data(),
                static_cast<size_t>(drawn.width()) * drawn.height() * 4);
    return image;
  }
  // After some pictures: each adds to those before it.
  PhImage settled(int pictures = 40) {
    PhImage image;
    for (int step = 0; step < pictures; ++step)
      image = drawAt(1.0 + step * kFrame);
    return image;
  }
};

const uint8_t *at(const PhImage &image, int x, int y) {
  return image.data() + (static_cast<size_t>(y) * image.width() + x) * 4;
}
int apart(const uint8_t *a, const uint8_t *b) {
  return std::max({std::abs(int(a[0]) - b[0]), std::abs(int(a[1]) - b[1]),
                   std::abs(int(a[2]) - b[2])});
}
int difference(const PhImage &a, const PhImage &b) {
  if (!a.isValid() || !b.isValid())
    return 256;
  int most = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      most = std::max(most, apart(at(a, x, y), at(b, x, y)));
  return most;
}
// The mean of a few pixels round where `world` is in the picture, in linear
// light.
PhVector3f lightAt(const Stage &stage, const PhImage &image,
                   const PhVector3f &world) {
  const PhMatrix4f seen = stage.camera->viewProjectionMatrix();
  const Eigen::Vector4f p =
      seen.toEigen() * Eigen::Vector4f(world.x(), world.y(), world.z(), 1.0f);
  const int x = static_cast<int>((p.x() / p.w() + 1.0f) * 0.5f * kSize);
  const int y = static_cast<int>((1.0f - p.y() / p.w()) * 0.5f * kSize);
  PhVector3f sum(0.0f, 0.0f, 0.0f);
  if (x < 1 || y < 1 || x >= kSize - 1 || y >= kSize - 1)
    return {-1.0f, -1.0f, -1.0f};
  for (int v = -1; v <= 1; ++v)
    for (int u = -1; u <= 1; ++u) {
      const uint8_t *pixel = at(image, x + u, y + v);
      for (int c = 0; c < 3; ++c)
        sum[c] += std::pow(static_cast<float>(pixel[c]) / 255.0f, 2.2f) / 9.0f;
    }
  return sum;
}
// How much of what is above a point of the floor, `before` metres before the
// middle of the card, the card is, as the floor takes light.
float shareOfCard(float before) {
  const float half = 0.5f * kWide;
  const float slant = std::sqrt(kTall * kTall + before * before);
  return (std::atan(half / before) - before / slant * std::atan(half / slant)) /
         std::numbers::pi_v<float>;
}

} // namespace

TEST_F(PhBouncedLightRender, ACardLightsTheFloorAsMuchAsItWould) {
  Stage stage(true);
  stage.floor();
  stage.card(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  stage.light->setDistance(20.0f);
  const PhImage image = stage.settled();
  ASSERT_TRUE(image.isValid());
  constexpr float scatters = 0.8f;
  for (const float before : {0.3f, 0.6f, 1.0f, 1.6f}) {
    const float seen = lightAt(stage, image, {0.0f, 0.0f, -before}).y();
    const float expected = scatters * shareOfCard(before);
    EXPECT_NEAR(seen, expected, 0.15f * expected + 0.004f);
  }
}

TEST_F(PhBouncedLightRender, ItHasTheColourOfWhatItComesFrom) {
  Stage stage(true);
  stage.floor();
  // Lit, not glowing: by a lamp that shines along it on the floor as well.
  auto red = std::make_shared<PhPbrMaterial3dResource>();
  red->setBaseColor(PhColor(0.9f, 0.05f, 0.05f, 1.0f));
  stage.box({kWide, kTall, 0.5f}, {0.0f, 0.5f * kTall, 0.25f}, red);
  auto sun = std::make_shared<PhLightComponent3d>();
  sun->setIntensity(2.0f);
  auto *node = stage.add("Sun");
  node->addComponent(sun);
  node->transform().setPosition({0.0f, 3.0f, -3.0f});
  node->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
  const PhImage image = stage.settled();
  ASSERT_TRUE(image.isValid());
  const PhVector3f near = lightAt(stage, image, {0.0f, 0.0f, -0.2f});
  const PhVector3f far = lightAt(stage, image, {0.0f, 0.0f, -3.2f});
  EXPECT_GT(near.x() / near.y(), 1.08f);
  EXPECT_NEAR(far.x() / far.y(), 1.0f, 0.03f);
}

// A white card in a white world is as bright as what it hides.
TEST_F(PhBouncedLightRender, NothingGetsBrighterThanWhatIsRound) {
  Stage with(true), without(false);
  for (Stage *stage : {&with, &without}) {
    stage->white();
    stage->floor();
    stage->card(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  }
  const PhImage lit = with.settled(), plain = without.settled(2);
  ASSERT_TRUE(lit.isValid() && plain.isValid());
  EXPECT_LE(difference(lit, plain), 6);
}

TEST_F(PhBouncedLightRender, WhatIsBeforeADarkThingGetsLessFromAllRound) {
  Stage stage(true);
  stage.white();
  stage.floor();
  stage.card(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  const PhImage image = stage.settled();
  ASSERT_TRUE(image.isValid());
  constexpr float open = 0.8f;
  for (const float before : {0.3f, 1.0f}) {
    const float seen = lightAt(stage, image, {0.0f, 0.0f, -before}).y();
    const float expected = open * (1.0f - shareOfCard(before));
    EXPECT_NEAR(seen, expected, 0.05f * open);
  }
}

TEST_F(PhBouncedLightRender, TheFirstPictureIsAsItWas) {
  Stage with(true), without(false);
  for (Stage *stage : {&with, &without}) {
    stage->floor();
    stage->card(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  }
  const PhImage lit = with.drawAt(1.0), plain = without.drawAt(1.0);
  EXPECT_EQ(difference(lit, plain), 0);
  EXPECT_GT(difference(with.drawAt(1.0 + kFrame), plain), 40);
}

TEST_F(PhBouncedLightRender, AMomentIsTheSameHoweverOftenItIsDrawn) {
  Stage stage(true);
  stage.floor();
  stage.card(PhColor(1.0f, 0.6f, 0.2f, 1.0f));
  stage.settled(6);
  const PhImage once = stage.drawAt(1.0 + 6 * kFrame);
  const PhImage twice = stage.drawAt(1.0 + 6 * kFrame);
  EXPECT_EQ(difference(once, twice), 0);
}

// It is of a few rays a pixel, and must not look it.
TEST_F(PhBouncedLightRender, AnEvenFloorIsLitEvenly) {
  Stage stage(true);
  stage.floor();
  stage.card(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const PhImage image = stage.settled();
  const PhImage next = stage.drawAt(1.0 + 40 * kFrame);
  ASSERT_TRUE(image.isValid() && next.isValid());
  double rough = 0.0, many = 0.0;
  for (int y = kSize * 6 / 10; y < kSize * 9 / 10; ++y)
    for (int x = kSize * 3 / 10; x < kSize * 7 / 10; ++x) {
      const int bent = 2 * at(image, x, y)[1] - at(image, x - 2, y)[1] -
                       at(image, x + 2, y)[1];
      rough += bent * bent;
      many += 1.0;
    }
  EXPECT_LT(std::sqrt(rough / many), 2.5);
  EXPECT_LE(difference(image, next), 10);
}

TEST_F(PhBouncedLightRender, WhatIsTooFarGivesNone) {
  Stage stage(true);
  stage.floor();
  stage.card(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  stage.light->setDistance(1.0f);
  const PhImage image = stage.settled();
  ASSERT_TRUE(image.isValid());
  EXPECT_GT(lightAt(stage, image, {0.0f, 0.0f, -0.3f}).y(), 0.05f);
  EXPECT_LT(lightAt(stage, image, {0.0f, 0.0f, -1.6f}).y(), 0.002f);
}

TEST_F(PhBouncedLightRender, ItGoesOnceTheLightDoes) {
  Stage stage(true);
  stage.floor();
  auto glow = std::make_shared<PhUnlitMaterial3dResource>();
  glow->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  stage.box({kWide, kTall, 0.5f}, {0.0f, 0.5f * kTall, 0.25f}, glow);
  PhImage image = stage.settled(20);
  const float before = lightAt(stage, image, {0.0f, 0.0f, -0.5f}).y();
  glow->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  for (int step = 0; step < 12; ++step)
    image = stage.drawAt(1.0 + (20 + step) * kFrame);
  const float after = lightAt(stage, image, {0.0f, 0.0f, -0.5f}).y();
  EXPECT_GT(before, 0.05f);
  EXPECT_LT(after, 0.05f * before);
}

// What it is lit by does not come and go as the camera moves over it.
TEST_F(PhBouncedLightRender, ItStaysAsTheCameraMoves) {
  Stage stage(true);
  stage.floor();
  stage.card(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  PhImage image = stage.settled(30);
  const PhVector3f where(0.3f, 0.0f, -0.7f);
  const float still = lightAt(stage, image, where).y();
  float least = 1e9f, most = 0.0f;
  for (int step = 0; step < 20; ++step) {
    stage.camera->node()->transform().setPosition(
        {0.05f * static_cast<float>(step), 1.6f, -5.0f});
    stage.camera->node()->transform().lookAt(PhVector3f(0.0f, 0.4f, 0.0f));
    image = stage.drawAt(1.0 + (30 + step) * kFrame);
    const float seen = lightAt(stage, image, where).y();
    least = std::min(least, seen);
    most = std::max(most, seen);
  }
  EXPECT_GT(least, 0.88f * still);
  EXPECT_LT(most, 1.12f * still);
}

TEST_F(PhBouncedLightRender, ItGoesWithOcclusionAndReflections) {
  // The floor that scatters, by all that adds to the one texture there is.
  const auto drawn = [](bool bounces, bool occludes, bool mirrors,
                        float metalness) {
    Stage stage(bounces);
    stage.white();
    stage.floor(0.8f, metalness);
    stage.card(PhColor(0.1f, 0.5f, 1.0f, 1.0f));
    if (occludes)
      stage.add("Occlusion")
          ->addComponent(std::make_shared<PhAmbientOcclusionComponent3d>());
    if (mirrors)
      stage.add("Reflections")
          ->addComponent(std::make_shared<PhScreenReflectionsComponent3d>());
    return stage.settled(24);
  };
  const PhImage alone = drawn(true, false, false, 0.0f);
  EXPECT_LE(difference(drawn(true, true, false, 0.0f), alone), 12);
  EXPECT_LE(difference(drawn(true, false, true, 0.0f), alone), 2);
  EXPECT_LE(difference(drawn(true, true, true, 0.0f), alone), 12);
  // Metal scatters nothing, and mirrors as it did.
  EXPECT_LE(difference(drawn(true, false, true, 1.0f),
                       drawn(false, false, true, 1.0f)),
            1);
  EXPECT_LE(
      difference(drawn(true, true, true, 1.0f), drawn(false, true, true, 1.0f)),
      1);
}

TEST_F(PhBouncedLightRender, ItGoesWithTemporalAntialiasingAndSamples) {
  const auto floorIs = [](bool steadies, bool samples) {
    Stage stage(true);
    stage.floor();
    stage.card(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    if (steadies)
      stage.add("Steady")->addComponent(
          std::make_shared<PhTemporalAntialiasComponent3d>());
    if (samples)
      stage.camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::MSAA4x);
    const PhImage image = stage.settled();
    return lightAt(stage, image, {0.0f, 0.0f, -0.5f}).y();
  };
  const float alone = floorIs(false, false);
  EXPECT_NEAR(floorIs(true, false), alone, 0.05f * alone);
  EXPECT_NEAR(floorIs(false, true), alone, 0.05f * alone);
}
