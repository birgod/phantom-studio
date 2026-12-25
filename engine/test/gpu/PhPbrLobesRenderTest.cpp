#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhUvPlacement.hpp>
#include <render/PhPostProcessChain.hpp>
#include <render/PhShadingMode.hpp>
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
#include <iterator>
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

  Seen render(PhShadingMode mode = PhShadingMode::Full) {
    PhScene3dRenderer renderer;
    renderer.setShadingMode(mode);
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

// Black but for its coat.
std::shared_ptr<PhPbrMaterial3dResource> lacquer(float roughness) {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  material->setSpecularWeight(0.0f);
  material->setCoatWeight(1.0f);
  material->setCoatRoughness(roughness);
  return material;
}

// Two colours, the left half's and the right half's; the camera, whose top is
// towards +Z, sees the sheet's the other way round.
PhRef<PhTextureResource> picture(const PhColor &left, const PhColor &right) {
  auto image = std::make_shared<PhImage>(256, 4, PhPixelFormat::RGBA8);
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 256; ++x)
      image->setPixel(x, y, x < 128 ? left : right);
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  texture->prepareGpuResources();
  return PhRef<PhTextureResource>(texture);
}

// Off the seam between the halves, and off the edges the picture is repeated
// at.
void expectSame(const Seen &is, const Seen &as, int from, int to) {
  float most = 0.0f;
  for (int y = 4; y < kSize; y += 8)
    for (int x = from + 4; x < to; x += 8) {
      const PhColor a = is(x, y);
      const PhColor b = as(x, y);
      EXPECT_NEAR(a.r, b.r, 0.01f) << "at " << x << ", " << y;
      EXPECT_NEAR(a.g, b.g, 0.01f) << "at " << x << ", " << y;
      EXPECT_NEAR(a.b, b.b, 0.01f) << "at " << x << ", " << y;
      most = std::max({most, b.r, b.g, b.b});
    }
  EXPECT_GT(most, 0.05f);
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
                {"coated", lacquer(0.5f)},
                {"thin fibres", cloth(0.5f)},
                {"thick fibres", cloth(0.9f)}};
  for (const auto &[name, material] : materials) {
    SCOPED_TRACE(name);
    const float bright = material->coatWeight() > 0.0f      ? 2000.0f
                         : material->fuzzWeight() <= 0.0f   ? 90.0f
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
  const auto painted = metal(0.4f, 0.0f);
  painted->setCoatWeight(1.0f);
  painted->setCoatRoughness(0.2f);
  painted->setCoatIor(2.0f);
  const Seen coated = look(painted);
  const Seen felt = look(cloth(0.8f));
  const auto velvet = cloth(0.3f);
  const Seen thin = look(velvet);
  const float around = round(2, 2).g;
  EXPECT_GT(around, 0.1f);
  EXPECT_LT(around, 0.4f);
  for (const int off : {0, 15, 30, 36}) {
    SCOPED_TRACE(off);
    EXPECT_NEAR(stretched.side(off), round.side(off), 0.02f);
    EXPECT_NEAR(coated.side(off), round.side(off), around * 0.05f);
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

// A map says for each place what the numbers say for all of it.
TEST_F(PhPbrLobesRender, AMapOfTheAnisotropyIsAsItsNumbers) {
  const auto look = [](std::shared_ptr<PhPbrMaterial3dResource> material) {
    Stage stage(sheet(), std::move(material));
    stage.lamp(Type::Directional, {0.0f, 10.0f, 0.0f})->setIntensity(0.3f);
    return stage.render();
  };
  const Seen round = look(metal(0.4f, 0.0f));
  if (!round)
    GTEST_SKIP() << "offscreen render unavailable";
  // Upwards and half as much on the left, none on the right.
  const float half = 128.0f / 255.0f;
  const auto mapped = metal(0.4f, 0.9f, 30.0f);
  mapped->setSpecularRoughnessAnisotropyMap(picture(
      PhColor(half, 1.0f, half, 1.0f), PhColor(half, half, 0.0f, 1.0f)));
  const Seen seen = look(mapped);
  const Seen turned = look(metal(0.4f, 0.9f * half, 120.0f));
  expectSame(seen, turned, kMiddle + 8, kSize);
  expectSame(seen, round, 0, kMiddle - 8);
  // Which are not the same thing.
  EXPECT_GT(std::abs(turned.above(24) - round.above(24)), 0.02f);
}

TEST_F(PhPbrLobesRender, MapsOfTheFibresAreAsTheirNumbers) {
  const auto look = [](std::shared_ptr<PhPbrMaterial3dResource> material) {
    material->setBaseColor(PhColor(0.02f, 0.04f, 0.08f, 1.0f));
    Stage stage(sheet(), std::move(material));
    stage.lamp(Type::Directional, {10.0f, 4.0f, 0.0f})->setIntensity(12.0f);
    return stage.render();
  };
  auto bare = cloth(0.8f);
  bare->setFuzzWeight(0.0f);
  const Seen without = look(bare);
  if (!without)
    GTEST_SKIP() << "offscreen render unavailable";
  const float half = 128.0f / 255.0f;
  const float seventh = 179.0f / 255.0f;
  auto mapped = cloth(0.9f);
  mapped->setFuzzWeight(0.9f);
  mapped->setFuzzColor(PhColor(1.0f, 0.5f, 1.0f, 1.0f));
  const auto both = picture(PhColor(seventh, 1.0f, half, seventh),
                            PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  mapped->setFuzzColorMap(both);
  mapped->setFuzzRoughnessMap(both);
  const Seen seen = look(mapped);

  // Its colours are as seen on a screen, its alpha a number.
  const auto light = [](float shown) { return std::pow(shown, 2.2f); };
  const float brightest = std::max(light(seventh), 0.5f);
  auto told = cloth(0.9f * seventh);
  told->setFuzzWeight(0.9f * brightest);
  told->setFuzzColor(PhColor(light(seventh) / brightest, 0.5f / brightest,
                             light(half) / brightest, 1.0f));
  const Seen numbers = look(told);
  expectSame(seen, numbers, kMiddle + 8, kSize);
  expectSame(seen, without, 0, kMiddle - 8);
  // Each of the two is seen in it.
  const auto at = [](const Seen &of) { return of(kSize - 20, kMiddle).r; };
  EXPECT_GT(std::abs(at(numbers) - at(without)), 0.05f);
  told->setFuzzRoughness(0.9f);
  EXPECT_GT(std::abs(at(numbers) - at(look(told))), 0.02f);
}

TEST_F(PhPbrLobesRender, MapsOfTheCoatAreAsTheirNumbers) {
  const auto look = [](std::shared_ptr<PhPbrMaterial3dResource> material) {
    material->setBaseColor(PhColor(0.02f, 0.04f, 0.08f, 1.0f));
    Stage stage(sheet(), std::move(material));
    stage.surround(1.0f, 20, 0.2f);
    stage.lamp(Type::Directional, {0.0f, 10.0f, 0.0f})->setIntensity(4.0f);
    return stage.render();
  };
  auto bare = lacquer(0.5f);
  bare->setCoatWeight(0.0f);
  const Seen without = look(bare);
  if (!without)
    GTEST_SKIP() << "offscreen render unavailable";
  const float half = 128.0f / 255.0f;
  const float seventh = 179.0f / 255.0f;
  const auto coat = [](float weight, float roughness) {
    auto material = lacquer(roughness);
    material->setCoatWeight(weight);
    material->setCoatIor(2.0f);
    return material;
  };
  // One picture is both, and what else is in it does not matter.
  const auto mapped = coat(0.9f, 0.9f);
  const auto both = picture(PhColor(seventh, half, 0.0f, 0.3f),
                            PhColor(0.0f, 1.0f, 1.0f, 1.0f));
  mapped->setCoatWeightMap(both);
  mapped->setCoatRoughnessMap(both);
  const Seen seen = look(mapped);
  const Seen numbers = look(coat(0.9f * seventh, 0.9f * half));
  expectSame(seen, numbers, kMiddle + 8, kSize);
  expectSame(seen, without, 0, kMiddle - 8);
  // Each of the two is seen in it.
  EXPECT_GT(numbers.side(8), without.side(8) + 0.05f);
  EXPECT_GT(numbers.side(8), look(coat(0.9f * seventh, 0.9f)).side(8) + 0.05f);
}

// A coat fills what is uneven below it, unless it is uneven itself.
TEST_F(PhPbrLobesRender, ACoatFacesItsOwnWay) {
  const auto look = [](std::shared_ptr<PhPbrMaterial3dResource> material) {
    Stage stage(sheet(), std::move(material));
    stage.surround(0.8f, 12, 0.0f);
    stage.lamp(Type::Directional, {0.0f, 10.0f, 0.0f})->setIntensity(4.0f);
    return stage.render();
  };
  // Leant the same way all over.
  const PhColor way(0.5f + 0.5f * 0.2588f, 0.5f, 0.5f + 0.5f * 0.9659f, 1.0f);
  const auto leant = picture(way, way);
  const Seen even = look(lacquer(0.4f));
  if (!even)
    GTEST_SKIP() << "offscreen render unavailable";
  const auto over = lacquer(0.4f);
  over->setNormalMap(leant);
  expectSame(look(over), even, 0, kSize);

  const auto uneven = lacquer(0.4f);
  uneven->setCoatNormalMap(leant);
  const Seen seen = look(uneven);
  // As a surface without a coat that is so uneven and as smooth.
  auto below = lacquer(0.0f);
  below->setCoatWeight(0.0f);
  below->setSpecularWeight(1.0f);
  below->setSpecularRoughness(0.4f);
  below->setNormalMap(leant);
  expectSame(seen, look(below), 0, kSize);
  float most = 0.0f;
  for (size_t i = 0; i < seen.pixels.size(); ++i)
    most = std::max(most, std::abs(seen.pixels[i].g - even.pixels[i].g));
  EXPECT_GT(most, 0.05f);
}

// One map lies as it is told to and no other with it: as it is, its picture is
// seen where it would be with the coordinates of the mesh so changed.
TEST_F(PhPbrLobesRender, EachMapLiesAsItIsPlaced) {
  const PhUvPlacement kLies{{5.0f, 3.0f}, {0.2f, 0.65f}, 35.0f};
  // The same all over from one repetition to the next, and no two ways alike.
  const auto waves = [] {
    auto image = std::make_shared<PhImage>(64, 64, PhPixelFormat::RGBA8);
    const auto wave = [](int at, float phase) {
      return std::sin((at + 0.5f) / 64.0f * 6.2831853f + phase);
    };
    for (int y = 0; y < 64; ++y)
      for (int x = 0; x < 64; ++x)
        image->setPixel(
            x, y,
            PhColor(0.5f + 0.4f * wave(x, 0.0f),
                    0.5f + 0.25f * wave(y, 1.0f) + 0.15f * wave(x, 2.0f),
                    0.75f + 0.2f * wave(x + y, 0.5f),
                    0.6f + 0.3f * wave(y, 0.0f)));
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(image);
    texture->prepareGpuResources();
    return PhRef<PhTextureResource>(texture);
  }();
  using Set = void (PhPbrMaterial3dResource::*)(PhRef<PhTextureResource>);
  const Set sets[] = {
      &PhPbrMaterial3dResource::setBaseColorMap,
      &PhPbrMaterial3dResource::setNormalMap,
      &PhPbrMaterial3dResource::setEmissionColorMap,
      &PhPbrMaterial3dResource::setMetalnessRoughnessMap,
      &PhPbrMaterial3dResource::setGeometryOcclusionMap,
      &PhPbrMaterial3dResource::setSpecularRoughnessAnisotropyMap,
      &PhPbrMaterial3dResource::setFuzzColorMap,
      &PhPbrMaterial3dResource::setFuzzRoughnessMap,
      &PhPbrMaterial3dResource::setCoatWeightMap,
      &PhPbrMaterial3dResource::setCoatRoughnessMap,
      &PhPbrMaterial3dResource::setCoatNormalMap,
  };
  static_assert(std::size(sets) == kPhPbrMaps);
  const auto materialWith = [&](size_t map) {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(0.6f, 0.6f, 0.6f, 1.0f));
    material->setBaseMetalness(0.5f);
    material->setSpecularRoughness(0.7f);
    material->setSpecularRoughnessAnisotropy(
        static_cast<PhPbrMap>(map) == PhPbrMap::SpecularRoughnessAnisotropy
            ? 0.9f
            : 0.0f);
    const auto isOneOf = [&](PhPbrMap first, PhPbrMap last) {
      return map >= static_cast<size_t>(first) &&
             map <= static_cast<size_t>(last);
    };
    material->setFuzzWeight(
        isOneOf(PhPbrMap::FuzzColor, PhPbrMap::FuzzRoughness) ? 0.9f : 0.0f);
    material->setFuzzRoughness(0.9f);
    material->setCoatWeight(
        isOneOf(PhPbrMap::CoatWeight, PhPbrMap::CoatNormal) ? 1.0f : 0.0f);
    material->setCoatRoughness(0.5f);
    material->setCoatIor(3.0f);
    if (static_cast<PhPbrMap>(map) == PhPbrMap::EmissionColor) {
      material->setEmissionColor(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
      material->setEmissionLuminance(1.0f);
    }
    (material.get()->*sets[map])(waves);
    return material;
  };
  const auto look = [](std::shared_ptr<PhMesh3d> mesh,
                       std::shared_ptr<PhPbrMaterial3dResource> material,
                       PhShadingMode mode) {
    Stage stage(std::move(mesh), std::move(material));
    stage.surround(0.6f, 64, 0.0f);
    stage.lamp(Type::Directional, {7.0f, 9.0f, 4.0f})->setIntensity(0.8f);
    return stage.render(mode);
  };
  auto changed = sheet();
  std::vector<PhMesh3d::Vertex> corners(changed->vertices().begin(),
                                        changed->vertices().end());
  for (PhMesh3d::Vertex &corner : corners)
    corner.texCoord = kLies.at(corner.texCoord);
  changed->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(corners.data()),
                  corners.size() * sizeof(corners[0])),
      static_cast<uint32_t>(corners.size()));

  // Its first coordinates are others altogether, and its second the sheet's.
  auto second = sheet();
  std::vector<PhMesh3d::Vertex> elsewhere(second->vertices().begin(),
                                          second->vertices().end());
  std::vector<PhVector2f> own;
  for (PhMesh3d::Vertex &corner : elsewhere) {
    own.push_back(corner.texCoord);
    corner.texCoord = corner.texCoord * 7.0f;
  }
  second->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(elsewhere.data()),
                  elsewhere.size() * sizeof(elsewhere[0])),
      static_cast<uint32_t>(elsewhere.size()));
  second->setSecondTexCoords(own);

  const auto farthest = [](const Seen &a, const Seen &b) {
    float most = 0.0f;
    for (size_t i = 0; i < a.pixels.size(); ++i)
      most = std::max({most, std::abs(a.pixels[i].r - b.pixels[i].r),
                       std::abs(a.pixels[i].g - b.pixels[i].g),
                       std::abs(a.pixels[i].b - b.pixels[i].b)});
    return most;
  };
  for (const PhShadingMode mode : {PhShadingMode::Full, PhShadingMode::Simple})
    for (size_t map = 0; map < kPhPbrMaps; ++map) {
      // The simple one has the first three.
      if (mode == PhShadingMode::Simple && map > 2)
        break;
      SCOPED_TRACE("map " + std::to_string(map) +
                   (mode == PhShadingMode::Simple ? ", simple" : ""));
      auto told = materialWith(map);
      // The way it goes is the mesh's, which is turned with its coordinates.
      const float turn = kLies.rotation / 57.29578f;
      told->setGeometryTangentRotation(
          57.29578f * std::atan2(std::sin(turn) / kLies.scale.y(),
                                 std::cos(turn) / kLies.scale.x()));
      const Seen as = look(changed, told, mode);
      if (!as)
        GTEST_SKIP() << "offscreen render unavailable";

      const auto whole = materialWith(map);
      whole->setUvScale(kLies.scale);
      whole->setUvOffset(kLies.offset);
      whole->setUvRotation(kLies.rotation);
      EXPECT_LT(farthest(look(sheet(), whole, mode), as), 0.02f);

      whole->setUvSet(1);
      EXPECT_LT(farthest(look(second, whole, mode), as), 0.02f);
      // Where the mesh has none, the map is not there.
      const auto without = materialWith(map);
      (without.get()->*sets[map])({});
      EXPECT_EQ(
          farthest(look(sheet(), whole, mode), look(sheet(), without, mode)),
          0.0f);

      // By itself, whatever the others do.
      const auto alone = materialWith(map);
      alone->setUvScale({11.0f, 2.0f});
      alone->setMapPlacements({{static_cast<PhPbrMap>(map), kLies}});
      EXPECT_LT(farthest(look(sheet(), alone, mode), as), 0.02f);
      alone->setMapPlacements(
          {{static_cast<PhPbrMap>((map + 1) % kPhPbrMaps), kLies}});
      EXPECT_GT(farthest(look(sheet(), alone, mode), as), 0.05f);
    }
}
