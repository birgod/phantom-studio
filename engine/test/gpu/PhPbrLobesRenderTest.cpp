#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhEnvironmentComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// The fibres on cloth and the highlights of brushed metal, under every kind of
// light there is: one without a size, one with, and what is all round.
namespace {

constexpr int kSize = 128;
constexpr int kMiddle = kSize / 2;
using Type = PhLightComponent3d::LightType;

class PhPbrLobesRender : public ::testing::Test {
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

bool PhPbrLobesRender::_engineReady = false;

// What is seen as linear light.
struct Seen {
  std::vector<PhColor> pixels;
  explicit operator bool() const { return !pixels.empty(); }
  const PhColor &operator()(int x, int y) const {
    return pixels[static_cast<size_t>(y) * kSize + x];
  }
  // That many pixels off the middle, which is between two: to its sides, or
  // above and below it.
  float side(int off) const {
    return ((*this)(kMiddle + off, kMiddle).g +
            (*this)(kMiddle - 1 - off, kMiddle).g) /
           2.0f;
  }
  float above(int off) const {
    return ((*this)(kMiddle, kMiddle + off).g +
            (*this)(kMiddle, kMiddle - 1 - off).g) /
           2.0f;
  }
};

// Something at the origin, seen from straight above.
struct Stage {
  PhScene3d scene;

  Stage(std::shared_ptr<PhMesh3d> mesh,
        std::shared_ptr<PhMaterial3dResource> material) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto *eye = add("Camera");
    eye->transform().setPosition({0.0f, 6.0f, 0.0f});
    eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.001f));
    auto camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({kSize, kSize});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    scene.setRuntimeCamera(camera.get());

    auto *node = add("Mesh");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(
        std::make_shared<PhMesh3dResource>(std::move(mesh))));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    node->addComponent(renderer);
  }

  PhNode3d *add(const std::string &name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }

  std::shared_ptr<PhLightComponent3d> lamp(Type type, const PhVector3f &from) {
    auto *node = add("Lamp");
    node->transform().setPosition(from);
    node->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.001f));
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(type);
    light->setRange(1000.0f);
    light->setCastShadows(false);
    node->addComponent(light);
    return light;
  }

  // As bright as `bright` for so many of its rows from the zenith down, and as
  // `rest` from there on.
  void surround(float bright, int rows, float rest) {
    auto image = std::make_shared<PhImage>(128, 64, PhPixelFormat::RGBA8);
    for (int y = 0; y < 64; ++y)
      for (int x = 0; x < 128; ++x) {
        const float value = y < rows ? bright : rest;
        image->setPixel(x, y, PhColor(value, value, value, 1.0f));
      }
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(image);
    texture->prepareGpuResources();
    auto around = std::make_shared<PhEnvironmentComponent3d>();
    around->setToneMapping(PhToneMapping::None);
    around->setTexture(PhRef<PhTextureResource>(texture));
    add("Environment")->addComponent(around);
    // Without any light a scene is given one.
    lamp(Type::Directional, {0.0f, 10.0f, 0.0f})->setIntensity(0.0f);
  }

  Seen render() {
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    Seen seen;
    if (!renderer.render(scene) || !renderer.image())
      return seen;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x) {
        const PhColor c = renderer.image()->getPixel(x, y);
        seen.pixels.emplace_back(std::pow(c.r, 2.2f), std::pow(c.g, 2.2f),
                                 std::pow(c.b, 2.2f), c.a);
      }
    return seen;
  }
};

std::shared_ptr<PhMesh3d> sheet() {
  return PhPrimitiveMesh3d::makePlaneGeometry(40.0f, 40.0f);
}
std::shared_ptr<PhMesh3d> ball() {
  return PhPrimitiveMesh3d::makeSphereGeometry(2.0f, 96, 64);
}

std::shared_ptr<PhPbrMaterial3dResource>
metal(float roughness, float anisotropy, float rotation = 0.0f) {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  material->setBaseMetalness(1.0f);
  material->setSpecularRoughness(roughness);
  material->setSpecularRoughnessAnisotropy(anisotropy);
  material->setGeometryTangentRotation(rotation);
  return material;
}

// Black but for its fibres.
std::shared_ptr<PhPbrMaterial3dResource> cloth(float roughness) {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  material->setSpecularRoughness(1.0f);
  material->setSpecularWeight(0.0f);
  material->setFuzzWeight(1.0f);
  material->setFuzzRoughness(roughness);
  return material;
}

} // namespace

// The plane's picture goes to the right along x, which is to the side here.
TEST_F(PhPbrLobesRender, AHighlightIsDrawnOutAlongTheTangent) {
  const auto look = [](float anisotropy, float rotation) {
    Stage stage(sheet(), metal(0.4f, anisotropy, rotation));
    stage.lamp(Type::Directional, {0.0f, 10.0f, 0.0f})->setIntensity(0.3f);
    return stage.render();
  };
  const Seen round = look(0.0f, 0.0f);
  if (!round)
    GTEST_SKIP() << "offscreen render unavailable";
  const int off = 24;
  EXPECT_GT(round.side(off), 0.01f);
  EXPECT_NEAR(round.side(off), round.above(off), 0.01f);

  const Seen along = look(0.8f, 0.0f);
  EXPECT_GT(along.side(off), round.side(off) * 1.3f);
  EXPECT_LT(along.above(off), round.above(off) * 0.5f);
  const Seen turned = look(0.8f, 90.0f);
  EXPECT_NEAR(turned.above(off), along.side(off), 0.01f);
  EXPECT_NEAR(turned.side(off), along.above(off), 0.01f);
  // Half way it lies across, towards the picture's upper right.
  const Seen half = look(0.8f, 45.0f);
  const auto corner = [&](int x, int y) {
    return half(kMiddle + x, kMiddle + y).g;
  };
  const float one = corner(17, 17) + corner(-17, -17);
  const float other = corner(17, -17) + corner(-17, 17);
  EXPECT_GT(std::max(one, other), 3.0f * std::min(one, other));
}

// A light with an area is worked out otherwise; a small one comes to the same
// as a lamp without a size.
TEST_F(PhPbrLobesRender, ASmallAreaLightIsAsALampWithoutASize) {
  const std::vector<
      std::pair<std::string, std::shared_ptr<PhPbrMaterial3dResource>>>
      materials{{"round", metal(0.5f, 0.0f)},
                {"stretched", metal(0.5f, 0.7f)},
                {"turned", metal(0.5f, 0.7f, 35.0f)},
                {"thin fibres", cloth(0.5f)},
                {"thick fibres", cloth(0.9f)}};
  for (const auto &[name, material] : materials) {
    SCOPED_TRACE(name);
    const float bright = material->fuzzWeight() <= 0.0f     ? 90.0f
                         : material->fuzzRoughness() < 0.7f ? 8000.0f
                                                            : 1500.0f;
    const auto look = [&](Type type) {
      Stage stage(sheet(), material);
      const auto light = stage.lamp(type, {6.0f, 18.0f, 3.0f});
      light->setAreaWidth(0.3f);
      light->setAreaHeight(0.3f);
      // What a point's light loses to being kept from growing without end.
      light->setIntensity(bright *
                          (type == Type::Point ? 370.0f / 369.0f : 1.0f));
      return stage.render();
    };
    const Seen point = look(Type::Point);
    if (!point)
      GTEST_SKIP() << "offscreen render unavailable";
    const Seen area = look(Type::Rectangle);
    float most = 0.0f;
    for (const PhColor &pixel : point.pixels)
      most = std::max(most, pixel.g);
    EXPECT_GT(most, 0.1f);
    EXPECT_LT(most, 1.0f);
    for (int y = 8; y < kSize; y += 16)
      for (int x = 8; x < kSize; x += 16)
        EXPECT_NEAR(area(x, y).g, point(x, y).g,
                    most * 0.05f + point(x, y).g * 0.1f)
            << "at " << x << ", " << y << ", of " << most;
  }
}

// A bright place straight above, in a floor that mirrors it.
TEST_F(PhPbrLobesRender, WhatIsAllRoundIsDrawnOutToo) {
  const auto look = [](float anisotropy, float rotation) {
    Stage stage(sheet(), metal(0.4f, anisotropy, rotation));
    stage.surround(1.0f, 4, 0.0f);
    return stage.render();
  };
  const Seen round = look(0.0f, 0.0f);
  if (!round)
    GTEST_SKIP() << "offscreen render unavailable";
  const int off = 40;
  EXPECT_GT(round.side(off), 0.01f);
  EXPECT_NEAR(round.side(off), round.above(off), 0.02f);
  const Seen along = look(0.8f, 0.0f);
  EXPECT_GT(along.side(off), 2.0f * along.above(off));
  const Seen turned = look(0.8f, 90.0f);
  EXPECT_GT(turned.above(off), 2.0f * turned.side(off));
}

// In light that is the same all round a surface that keeps none of it is not to
// be told from it, whatever it is made of.
TEST_F(PhPbrLobesRender, NeitherMakesLightNorLosesIt) {
  const auto look = [](std::shared_ptr<PhPbrMaterial3dResource> material) {
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    Stage stage(ball(), std::move(material));
    stage.surround(0.5f, 64, 0.5f);
    return stage.render();
  };
  const Seen round = look(metal(0.4f, 0.0f));
  if (!round)
    GTEST_SKIP() << "offscreen render unavailable";
  const Seen stretched = look(metal(0.4f, 0.9f));
  const Seen felt = look(cloth(0.8f));
  const auto velvet = cloth(0.3f);
  const Seen thin = look(velvet);
  const float around = round(2, 2).g;
  EXPECT_GT(around, 0.1f);
  EXPECT_LT(around, 0.4f);
  for (const int off : {0, 15, 30, 36}) {
    SCOPED_TRACE(off);
    EXPECT_NEAR(stretched.side(off), round.side(off), 0.02f);
    EXPECT_NEAR(felt.side(off), around, around * 0.12f);
    EXPECT_NEAR(thin.side(off), around, around * 0.12f);
  }
}

// Seen most where the surface turns away; and what the fibres send does not
// come from below them.
TEST_F(PhPbrLobesRender, FibresShowAtTheEdges) {
  const auto look = [](float weight, float roughness) {
    auto material = cloth(roughness);
    material->setBaseColor(PhColor(0.0f, 0.0f, 0.5f, 1.0f));
    material->setFuzzColor(PhColor(1.0f, 0.5f, 0.0f, 1.0f));
    material->setFuzzWeight(weight);
    Stage stage(ball(), material);
    stage.surround(0.8f, 64, 0.8f);
    return stage.render();
  };
  const Seen bare = look(0.0f, 0.5f);
  if (!bare)
    GTEST_SKIP() << "offscreen render unavailable";
  const Seen worn = look(1.0f, 0.5f);
  const PhColor middle = worn(kMiddle, kMiddle);
  const PhColor edge = worn(kMiddle + 36, kMiddle);
  const PhColor before = bare(kMiddle + 36, kMiddle);
  EXPECT_GT(edge.r, middle.r + 0.1f);
  EXPECT_LT(edge.b, before.b * 0.8f);
  EXPECT_GT(edge.r - before.r, 1.5f * (edge.g - before.g));
  // Felt has them further in.
  EXPECT_GT(look(1.0f, 1.0f)(kMiddle, kMiddle).r, middle.r + 0.05f);
}
