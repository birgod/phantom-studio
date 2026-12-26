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
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What a floor mirrors, held against the same things standing upside down
// below where the floor was: a mirror shows just that.
namespace {

constexpr int kSize = 192;
constexpr double kFrame = 1.0 / 60.0;

class PhScreenReflectionsRender : public ::testing::Test {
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

bool PhScreenReflectionsRender::_engineReady = false;

struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;

  explicit Stage(bool mirrors) {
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
    if (mirrors)
      add("Reflections")
          ->addComponent(std::make_shared<PhScreenReflectionsComponent3d>());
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
  // Its top at 0. White metal mirrors all there is.
  std::shared_ptr<PhPbrMaterial3dResource> floor(float roughness) {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    material->setBaseMetalness(1.0f);
    material->setSpecularRoughness(roughness);
    box({30.0f, 1.0f, 30.0f}, {0.0f, -0.5f, 0.0f}, material);
    return material;
  }
  // Two things that glow; `upside` -1 for where a mirror has them. They stand
  // on the floor: from below nothing in the picture shows them.
  void things(float upside) {
    glowing({1.2f, 1.6f, 0.4f}, {-0.9f, 0.8f * upside, 0.5f},
            PhColor(1.0f, 0.5f, 0.2f, 1.0f));
    glowing({1.0f, 1.0f, 0.4f}, {1.0f, 0.5f * upside, 1.5f},
            PhColor(0.2f, 0.6f, 1.0f, 1.0f));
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
  // After a few pictures: the first has none before it to mirror.
  PhImage settled(int pictures = 4) {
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
bool isDark(const uint8_t *pixel) {
  return std::max({pixel[0], pixel[1], pixel[2]}) < 8;
}

} // namespace

TEST_F(PhScreenReflectionsRender, AFloorMirrorsWhatStandsOnIt) {
  Stage mirrored(true), twice(false), once(false);
  mirrored.floor(0.0f);
  mirrored.things(1.0f);
  twice.things(1.0f);
  twice.things(-1.0f);
  once.things(1.0f);
  const PhImage drawn = mirrored.settled();
  const PhImage expected = twice.drawAt(1.0), without = once.drawAt(1.0);
  if (!drawn.isValid() || !expected.isValid() || !without.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  // Of what only a mirror shows, how much is there, and what is there besides.
  int there = 0, right = 0, besides = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      if (!isDark(at(without, x, y)))
        continue;
      if (isDark(at(expected, x, y))) {
        besides += !isDark(at(drawn, x, y));
        continue;
      }
      ++there;
      right += apart(at(drawn, x, y), at(expected, x, y)) < 24;
    }
  RecordProperty("there", there);
  RecordProperty("right", right);
  RecordProperty("besides", besides);
  EXPECT_GT(there, 1500);
  EXPECT_GT(right, there * 85 / 100);
  EXPECT_LT(besides, there * 5 / 100);
}

TEST_F(PhScreenReflectionsRender, TheFirstPictureMirrorsNothingOfItself) {
  Stage plain(false), mirrored(true);
  for (Stage *stage : {&plain, &mirrored}) {
    stage->floor(0.1f);
    stage->things(1.0f);
  }
  const PhImage expected = plain.drawAt(1.0);
  if (!expected.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LE(difference(expected, mirrored.drawAt(1.0)), 1);
  EXPECT_GT(difference(expected, mirrored.drawAt(1.0 + kFrame)), 60);
}

// It is not light on top of the light there is: with white all round and white
// things, white stays white, however rough it is.
TEST_F(PhScreenReflectionsRender, NothingGetsBrighterThanWhatIsRound) {
  for (const float roughness : {0.0f, 0.2f, 0.4f}) {
    Stage plain(false), mirrored(true);
    for (Stage *stage : {&plain, &mirrored}) {
      stage->white();
      stage->floor(roughness);
      stage->glowing({0.8f, 1.2f, 0.4f}, {-0.7f, 0.9f, 0.5f},
                     PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    }
    const PhImage expected = plain.settled(), drawn = mirrored.settled(8);
    if (!expected.isValid() || !drawn.isValid())
      GTEST_SKIP() << "offscreen render unavailable";
    int brighter = 0, darker = 0;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x) {
        const int more = int(at(drawn, x, y)[1]) - at(expected, x, y)[1];
        brighter = std::max(brighter, more);
        darker = std::max(darker, -more);
      }
    EXPECT_LE(brighter, 2) << roughness;
    EXPECT_LE(darker, 8) << roughness;
  }
}

// What is rougher than the setting says is as it was.
TEST_F(PhScreenReflectionsRender, ARoughFloorIsAsItWas) {
  Stage plain(false), mirrored(true);
  for (Stage *stage : {&plain, &mirrored}) {
    stage->floor(0.7f);
    stage->things(1.0f);
  }
  const PhImage expected = plain.settled();
  if (!expected.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LE(difference(expected, mirrored.settled()), 1);
}

// Drawn again for the same moment, for another output, it is the same.
TEST_F(PhScreenReflectionsRender, AMomentIsTheSameHoweverOftenItIsDrawn) {
  Stage once(true), often(true);
  for (Stage *stage : {&once, &often}) {
    stage->floor(0.2f);
    stage->things(1.0f);
  }
  PhImage expected, drawn;
  for (int step = 0; step < 5; ++step) {
    expected = once.drawAt(1.0 + step * kFrame);
    for (int again = 0; again < 3; ++again)
      drawn = often.drawAt(1.0 + step * kFrame);
  }
  if (!expected.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LE(difference(expected, drawn), 1);
}

// The occlusion is in the same texture: neither is in the other's place.
TEST_F(PhScreenReflectionsRender, ItGoesWithAmbientOcclusion) {
  Stage occluded(false), both(true), mirrored(true);
  for (Stage *stage : {&occluded, &both, &mirrored}) {
    stage->white();
    stage->things(1.0f);
    auto rough = std::make_shared<PhPbrMaterial3dResource>();
    rough->setSpecularRoughness(1.0f);
    stage->box({30.0f, 1.0f, 30.0f}, {0.0f, -0.5f, 0.0f}, rough);
    stage->box({1.0f, 1.0f, 1.0f}, {0.0f, 0.5f, -1.5f}, rough);
    if (stage != &mirrored)
      stage->add("Occlusion")
          ->addComponent(std::make_shared<PhAmbientOcclusionComponent3d>());
  }
  const PhImage expected = occluded.settled();
  if (!expected.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LE(difference(expected, both.settled()), 1);
  EXPECT_GT(difference(expected, mirrored.settled()), 10);

  // And what is mirrored is there with it.
  Stage smooth(true), alone(true);
  for (Stage *stage : {&smooth, &alone}) {
    stage->floor(0.0f);
    stage->things(1.0f);
  }
  smooth.add("Occlusion")
      ->addComponent(std::make_shared<PhAmbientOcclusionComponent3d>());
  EXPECT_LE(difference(alone.settled(), smooth.settled()), 2);
}

// Lacquer mirrors, whatever it is on.
TEST_F(PhScreenReflectionsRender, ACoatMirrorsOverARoughFloor) {
  Stage plain(false), mirrored(true);
  for (Stage *stage : {&plain, &mirrored}) {
    auto material = stage->floor(0.9f);
    material->setCoatWeight(1.0f);
    material->setCoatRoughness(0.0f);
    stage->things(1.0f);
  }
  const PhImage expected = plain.settled();
  if (!expected.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(difference(expected, mirrored.settled()), 20);
}

// With the edges smoothed over several pictures it still is where it was.
TEST_F(PhScreenReflectionsRender, ItGoesWithTemporalAntialiasing) {
  Stage alone(true), steadied(true);
  for (Stage *stage : {&alone, &steadied}) {
    stage->floor(0.0f);
    stage->things(1.0f);
  }
  steadied.add("Steady")->addComponent(
      std::make_shared<PhTemporalAntialiasComponent3d>());
  const PhImage expected = alone.settled(), drawn = steadied.settled(24);
  if (!expected.isValid() || !drawn.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  int off = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      off += apart(at(expected, x, y), at(drawn, x, y)) > 40;
  EXPECT_LT(off, kSize * kSize * 2 / 100);
}

// By several samples to a pixel it is the same mirror, but for the edges.
TEST_F(PhScreenReflectionsRender, ItGoesWithSeveralSamples) {
  Stage single(true), several(true);
  for (Stage *stage : {&single, &several}) {
    stage->floor(0.0f);
    stage->things(1.0f);
  }
  several.camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::MSAA4x);
  const PhImage expected = single.settled(), drawn = several.settled();
  if (!expected.isValid() || !drawn.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  int off = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      off += apart(at(expected, x, y), at(drawn, x, y)) > 40;
  EXPECT_LT(off, kSize * kSize * 2 / 100);
}

// What is seen through does not mirror what was found for the floor behind it.
TEST_F(PhScreenReflectionsRender, WhatIsSeenThroughIsAsItWas) {
  Stage bare(true), covered(true);
  for (Stage *stage : {&bare, &covered}) {
    stage->floor(0.0f);
    stage->things(1.0f);
  }
  // Right before the eye. There is nothing for it to mirror, so all behind it
  // is half as bright; with the floor's share on it that would be as it was.
  auto film = std::make_shared<PhPbrMaterial3dResource>();
  film->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 0.5f));
  film->setBaseMetalness(1.0f);
  film->setSpecularRoughness(0.0f);
  film->setTransparent(true);
  covered.box({8.0f, 8.0f, 0.02f}, {0.0f, 1.5f, -3.0f}, film);
  const PhImage expected = bare.settled(), drawn = covered.settled();
  if (!expected.isValid() || !drawn.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  int bright = 0, dimmed = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      const uint8_t *was = at(expected, x, y), *is = at(drawn, x, y);
      const int most = std::max({was[0], was[1], was[2]});
      if (most < 100)
        continue;
      ++bright;
      dimmed += std::max({is[0], is[1], is[2]}) < most - 20;
    }
  EXPECT_GT(bright, 3000);
  EXPECT_GT(dimmed, bright * 98 / 100);
}
