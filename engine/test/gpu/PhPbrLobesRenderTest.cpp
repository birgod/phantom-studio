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
#include <scene/3d/components/PhAmbientOcclusionComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhEnvironmentComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhSpecularAntialiasComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <memory>
#include <numbers>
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
std::shared_ptr<PhPbrMaterial3dResource>
lacquer(float roughness, float anisotropy = 0.0f, float rotation = 0.0f) {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  material->setSpecularWeight(0.0f);
  material->setCoatWeight(1.0f);
  material->setCoatRoughness(roughness);
  material->setCoatRoughnessAnisotropy(anisotropy);
  material->setGeometryCoatTangentRotation(rotation);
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
void expectSame(const Seen &is, const Seen &as, int from, int to,
                float off = 0.01f) {
  float most = 0.0f;
  for (int y = 4; y < kSize; y += 8)
    for (int x = from + 4; x < to; x += 8) {
      const PhColor a = is(x, y);
      const PhColor b = as(x, y);
      EXPECT_NEAR(a.r, b.r, off) << "at " << x << ", " << y;
      EXPECT_NEAR(a.g, b.g, off) << "at " << x << ", " << y;
      EXPECT_NEAR(a.b, b.b, off) << "at " << x << ", " << y;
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
                {"stretched coat", lacquer(0.5f, 0.7f, 35.0f)},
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
  painted->setCoatRoughnessAnisotropy(0.9f);
  const Seen brushed = look(painted);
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
    EXPECT_NEAR(brushed.side(off), round.side(off), around * 0.05f);
    EXPECT_NEAR(felt.side(off), around, around * 0.12f);
    EXPECT_NEAR(thin.side(off), around, around * 0.12f);
  }
}

// The light on it is told by what is round it and by nothing else, however
// rough the metal is and wherever it is seen.
TEST_F(PhPbrLobesRender, WhiteMetalIsAsBrightAsWhatIsRoundIt) {
  for (const float roughness : {0.2f, 0.4f, 0.6f, 0.8f, 1.0f}) {
    SCOPED_TRACE(roughness);
    auto material = metal(roughness, 0.0f);
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    Stage stage(ball(), std::move(material));
    stage.surround(0.8f, 64, 0.8f);
    const Seen seen = stage.render();
    if (!seen)
      GTEST_SKIP() << "offscreen render unavailable";
    const float around = seen(2, 2).g;
    ASSERT_GT(around, 0.4f);
    for (const int off : {0, 15, 30, 36})
      EXPECT_NEAR(seen.side(off) / around, 1.0f, 0.03f) << "at " << off;
  }
}

// Under a light that covers nearly all of the sky, whose light is as much
// whatever sends it back: white metal and white dust.
TEST_F(PhPbrLobesRender, WhiteThingsSendAllOfALampsLightBack) {
  const auto look = [](std::shared_ptr<PhPbrMaterial3dResource> material) {
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    Stage stage(sheet(), std::move(material));
    const auto light = stage.lamp(Type::Rectangle, {0.0f, 8.0f, 0.0f});
    light->setAreaWidth(400.0f);
    light->setAreaHeight(400.0f);
    // Shared out over all of its surface.
    light->setIntensity(80000.0f);
    return stage.render();
  };
  const auto matt = [](float roughness) {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setSpecularWeight(0.0f);
    material->setBaseDiffuseRoughness(roughness);
    return material;
  };
  const Seen plain = look(matt(0.0f));
  if (!plain)
    GTEST_SKIP() << "offscreen render unavailable";
  const float light = plain(kMiddle, kMiddle).g;
  ASSERT_GT(light, 0.05f);
  ASSERT_LT(light, 0.95f);
  for (const float roughness : {0.2f, 0.4f, 0.6f, 0.8f, 1.0f}) {
    SCOPED_TRACE(roughness);
    const Seen seen = look(metal(roughness, 0.0f));
    for (const int off : {0, 40})
      EXPECT_NEAR(seen.side(off) / light, 1.0f, 0.08f) << "at " << off;
  }
  // One light has one direction for what is matt: from there, not from all.
  Stage stage(ball(), matt(1.0f));
  stage.surround(0.8f, 64, 0.8f);
  const Seen dusty = stage.render();
  for (const int off : {0, 15, 30, 36})
    EXPECT_NEAR(dusty.side(off) / dusty(2, 2).g, 1.0f, 0.03f) << "at " << off;
}

// A weight of nothing leaves nothing, at its edges neither; and in between it
// is less there as well, but by less than head on.
TEST_F(PhPbrLobesRender, AWeightFadesAHighlightToNothing) {
  const auto look = [](float weight) {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    material->setSpecularRoughness(0.2f);
    material->setSpecularWeight(weight);
    Stage stage(ball(), std::move(material));
    stage.surround(0.9f, 64, 0.9f);
    stage.lamp(Type::Directional, {10.0f, 1.0f, 0.0f})->setIntensity(3.0f);
    return stage.render();
  };
  const Seen none = look(0.0f);
  if (!none)
    GTEST_SKIP() << "offscreen render unavailable";
  const Seen some = look(0.25f);
  const Seen all = look(1.0f);
  for (const int off : {0, 15, 30, 37})
    EXPECT_LT(none.side(off), 0.002f) << "at " << off;
  EXPECT_GT(all.side(37), 0.05f);
  EXPECT_LT(some.side(0), all.side(0) * 0.5f);
  EXPECT_LT(some.side(37), all.side(37) * 0.95f);
  EXPECT_GT(some.side(37), all.side(37) * 0.5f);
}

// Of metal the colour is that of its edges, and the weight that of all of it.
TEST_F(PhPbrLobesRender, AMetalHasAColourAtItsEdges) {
  const auto look = [](const PhColor &edge, float weight, bool isLamp) {
    auto material = metal(0.2f, 0.0f);
    material->setSpecularColor(edge);
    material->setSpecularWeight(weight);
    Stage stage(ball(), std::move(material));
    if (isLamp)
      stage.lamp(Type::Directional, {10.0f, 1.0f, 0.0f})->setIntensity(0.005f);
    else
      stage.surround(0.8f, 64, 0.8f);
    return stage.render();
  };
  const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);
  const PhColor red(1.0f, 0.3f, 0.3f, 1.0f);
  const Seen plain = look(white, 1.0f, false);
  if (!plain)
    GTEST_SKIP() << "offscreen render unavailable";
  const Seen edged = look(red, 1.0f, false);
  EXPECT_NEAR(edged.side(0), plain.side(0), 0.01f);
  EXPECT_LT(edged.side(38), plain.side(38) * 0.85f);
  EXPECT_NEAR(edged(kMiddle + 38, kMiddle).r, plain(kMiddle + 38, kMiddle).r,
              0.01f);
  EXPECT_NEAR(look(white, 0.5f, false).side(0), plain.side(0) * 0.5f, 0.01f);
  // Light that comes past the edge and is hardly turned aside.
  const auto brightest = [](const Seen &of) {
    PhColor most(0.0f, 0.0f, 0.0f, 1.0f);
    for (int x = kMiddle + 24; x < kSize; ++x)
      if (of(x, kMiddle).r > most.r)
        most = of(x, kMiddle);
    return most;
  };
  const PhColor under = brightest(look(white, 1.0f, true));
  const PhColor over = brightest(look(red, 1.0f, true));
  ASSERT_GT(under.g, 0.02f);
  EXPECT_NEAR(over.r, under.r, 0.01f);
  EXPECT_LT(over.g, over.r);
}

// What is below a coat borders on the coat and not on air, and is seen through
// how rough that is.
TEST_F(PhPbrLobesRender, ACoatChangesWhatIsBelowIt) {
  const auto look = [](std::shared_ptr<PhPbrMaterial3dResource> material) {
    Stage stage(sheet(), std::move(material));
    stage.surround(0.8f, 8, 0.1f);
    stage.lamp(Type::Directional, {0.0f, 10.0f, 0.0f})->setIntensity(0.3f);
    return stage.render();
  };
  // Without an index of its own it mirrors nothing, but it is rough.
  const auto frosted = metal(0.2f, 0.0f);
  frosted->setCoatWeight(1.0f);
  frosted->setCoatIor(1.0f);
  frosted->setCoatRoughness(0.4f);
  const Seen below = look(frosted);
  if (!below)
    GTEST_SKIP() << "offscreen render unavailable";
  const float both =
      std::pow(2.0f * std::pow(0.4f, 4.0f) + std::pow(0.2f, 4.0f), 0.25f);
  expectSame(below, look(metal(both, 0.0f)), 0, kSize);
  EXPECT_GT(std::abs(below.side(0) - look(metal(0.2f, 0.0f)).side(0)), 0.05f);

  // Of the same index there is no boundary left, and one of glass's is one.
  const auto dark = [](float ior, float weight) {
    auto material = lacquer(0.3f);
    material->setSpecularRoughness(0.3f);
    material->setSpecularIor(ior);
    material->setSpecularWeight(weight);
    return material;
  };
  const Seen alone = look(dark(1.5f, 0.0f));
  expectSame(look(dark(1.5f, 1.0f)), alone, 0, kSize);
  EXPECT_GT(look(dark(2.5f, 1.0f)).side(0), alone.side(0) + 0.02f);
}

// Light that the coat throws back down is taken up once more below: by OpenPBR,
// (1 - K) / (1 - color K) of it is left. What shines there has to get out, too.
TEST_F(PhPbrLobesRender, ACoatDarkensWhatIsBelowIt) {
  const auto look = [](const PhColor &base, float darkening, bool shines) {
    auto material = lacquer(0.3f);
    material->setBaseColor(base);
    material->setCoatIor(1.6f);
    material->setCoatDarkening(darkening);
    material->setCoatColor(shines ? PhColor(0.5f, 1.0f, 1.0f, 1.0f)
                                  : PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    if (shines) {
      material->setEmissionColor(PhColor(0.6f, 0.6f, 0.6f, 1.0f));
      material->setEmissionLuminance(1.0f);
    }
    Stage stage(sheet(), std::move(material));
    stage.surround(shines ? 0.0f : 0.9f, 64, shines ? 0.0f : 0.9f);
    return stage.render()(kMiddle, kMiddle);
  };
  const PhColor black(0.0f, 0.0f, 0.0f, 1.0f);
  const PhColor base(0.8f, 0.5f, 0.2f, 1.0f);
  const PhColor clear = look(base, 0.0f, false);
  if (clear.g < 0.05f)
    GTEST_SKIP() << "offscreen render unavailable";
  const PhColor coat = look(black, 0.0f, false);
  const PhColor dark = look(base, 1.0f, false);
  const float head = std::pow(0.6f / 2.6f, 2.0f);
  const float back = 1.0f - (1.0f - head) / (1.6f * 1.6f);
  const auto left = [&](float color) {
    return (1.0f - back) / (1.0f - color * back);
  };
  EXPECT_NEAR((dark.r - coat.r) / (clear.r - coat.r), left(0.8f), 0.03f);
  EXPECT_NEAR((dark.g - coat.g) / (clear.g - coat.g), left(0.5f), 0.03f);
  EXPECT_NEAR((dark.b - coat.b) / (clear.b - coat.b), left(0.2f), 0.04f);

  const PhColor lit = look(black, 0.0f, true);
  EXPECT_NEAR(lit.g, 0.6f * (1.0f - head), 0.015f);
  EXPECT_NEAR(lit.r, 0.3f * (1.0f - head), 0.015f);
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

// One with nothing on top has a shader of its own, with fewer maps: the same
// picture as that of all there may be, where there is next to nothing of it.
TEST_F(PhPbrLobesRender, APlainOneIsAsOneWithNextToNothingOnTop) {
  using Set = void (*)(PhPbrMaterial3dResource &, float);
  const auto look = [](Set set, float weight) {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    const PhColor way(0.5f + 0.5f * 0.2588f, 0.5f, 0.5f + 0.5f * 0.9659f, 1.0f);
    material->setBaseColorMap(picture(PhColor(0.9f, 0.5f, 0.3f, 1.0f),
                                      PhColor(0.3f, 0.6f, 0.9f, 1.0f)));
    material->setNormalMap(picture(way, PhColor(0.5f, 0.5f, 1.0f, 1.0f)));
    material->setMetalnessRoughnessMap(picture(
        PhColor(0.0f, 0.5f, 1.0f, 1.0f), PhColor(0.0f, 0.8f, 0.2f, 1.0f)));
    material->setBaseMetalness(1.0f);
    material->setSpecularRoughness(0.8f);
    material->setGeometryOcclusionMap(picture(PhColor(0.4f, 0.4f, 0.4f, 1.0f),
                                              PhColor(1.0f, 1.0f, 1.0f, 1.0f)));
    material->setEmissionColorMap(picture(PhColor(0.3f, 0.0f, 0.1f, 1.0f),
                                          PhColor(0.0f, 0.3f, 0.1f, 1.0f)));
    material->setEmissionColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    material->setEmissionLuminance(1.0f);
    material->setCoatDarkening(1.0f);
    material->setSubsurfaceColor(PhColor(0.1f, 0.9f, 0.1f, 1.0f));
    if (set)
      set(*material, weight);
    Stage stage(ball(), std::move(material));
    stage.surround(0.6f, 40, 0.2f);
    stage.lamp(Type::Directional, {4.0f, 6.0f, 3.0f})->setCastShadows(true);
    const auto area = stage.lamp(Type::Rectangle, {-3.0f, 5.0f, -2.0f});
    area->setCastShadows(true);
    area->setIntensity(3.0f);
    return stage.render();
  };
  const Seen plain = look(nullptr, 0.0f);
  if (!plain)
    GTEST_SKIP() << "offscreen render unavailable";
  const std::pair<const char *, Set> layers[] = {
      {"coat", [](auto &m, float v) { m.setCoatWeight(v); }},
      {"film", [](auto &m, float v) { m.setThinFilmWeight(v); }},
      {"fuzz", [](auto &m, float v) { m.setFuzzWeight(v); }},
      {"brushing",
       [](auto &m, float v) { m.setSpecularRoughnessAnisotropy(v); }},
      {"retroreflection",
       [](auto &m, float v) { m.setSpecularRetroreflection(v); }},
      {"sheet", [](auto &m, float v) {
         m.setGeometryThinWalled(true);
         m.setSubsurfaceWeight(v);
       }}};
  for (const auto &[name, set] : layers) {
    SCOPED_TRACE(name);
    expectSame(look(set, 1e-5f), plain, 0, kSize);
    // And all of it is not left out.
    const Seen whole = look(set, 1.0f);
    float most = 0.0f;
    for (size_t i = 0; i < whole.pixels.size(); ++i)
      most = std::max(most, std::abs(whole.pixels[i].g - plain.pixels[i].g));
    EXPECT_GT(most, 0.03f);
  }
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

// As a surface without a coat that is so rough each way, whatever the lamp; and
// not along the tangent of what is below it.
TEST_F(PhPbrLobesRender, ACoatIsDrawnOutAlongItsOwnTangent) {
  const auto look = [](std::shared_ptr<PhPbrMaterial3dResource> material) {
    Stage stage(sheet(), std::move(material));
    stage.surround(0.8f, 12, 0.0f);
    stage.lamp(Type::Directional, {0.0f, 10.0f, 0.0f})->setIntensity(4.0f);
    return stage.render();
  };
  const auto coat = lacquer(0.4f, 0.8f, 35.0f);
  coat->setSpecularRoughnessAnisotropy(0.5f);
  coat->setGeometryTangentRotation(90.0f);
  const Seen seen = look(coat);
  if (!seen)
    GTEST_SKIP() << "offscreen render unavailable";
  const auto below = lacquer(0.0f);
  below->setCoatWeight(0.0f);
  below->setSpecularWeight(1.0f);
  below->setSpecularRoughness(0.4f);
  below->setSpecularRoughnessAnisotropy(0.8f);
  below->setGeometryTangentRotation(35.0f);
  // The two are not worked out alike: up to two steps of the picture apart.
  expectSame(seen, look(below), 0, kSize, 0.02f);
  const Seen round = look(lacquer(0.4f));
  float most = 0.0f;
  for (size_t i = 0; i < seen.pixels.size(); ++i)
    most = std::max(most, std::abs(seen.pixels[i].g - round.pixels[i].g));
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
        isOneOf(PhPbrMap::FuzzColor, PhPbrMap::FuzzRoughness) ? 1.0f : 0.0f);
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

namespace {

// What a film `thickness` nanometres thick makes of white light on something
// that mirrors F0 of it head on, wave by wave as the eye takes them in: linear
// red, green and blue. (The bells are Wyman, Sloan and Shirley's, "Simple
// Analytic Approximations to the CIE XYZ Color Matching Functions".)
PhVector3f filmOf(float F0, float thickness, float ior) {
  const auto bell = [](double x, double at, double below, double above) {
    const double t = (x - at) * (x < at ? below : above);
    return std::exp(-0.5 * t * t);
  };
  const double root = std::sqrt(F0), under = (1.0 + root) / (1.0 - root);
  const double r1 = (1.0 - ior) / (1.0 + ior);
  const double r2 = (ior - under) / (ior + under);
  const double a = r1 * r1, b = r2 * r2;
  const double mean = a + (1.0 - a) * (1.0 - a) * b / (1.0 - a * b);
  double seen[3] = {}, white[3] = {};
  for (int wave = 380; wave <= 780; ++wave) {
    const double both = 2.0 * r1 * r2 *
                        std::cos(4.0 * std::numbers::pi * ior * thickness /
                                 static_cast<double>(wave));
    const double mirrored = (a + b + both) / (1.0 + a * b + both);
    const double eye[3] = {0.362 * bell(wave, 442.0, 0.0624, 0.0374) +
                               1.056 * bell(wave, 599.8, 0.0264, 0.0323) -
                               0.065 * bell(wave, 501.1, 0.0490, 0.0382),
                           0.821 * bell(wave, 568.8, 0.0213, 0.0247) +
                               0.286 * bell(wave, 530.9, 0.0613, 0.0322),
                           1.217 * bell(wave, 437.0, 0.0845, 0.0278) +
                               0.681 * bell(wave, 459.0, 0.0385, 0.0725)};
    for (int i = 0; i < 3; ++i) {
      seen[i] += eye[i] * (mirrored - mean);
      white[i] += eye[i];
    }
  }
  const double x = seen[0] / white[0], y = seen[1] / white[1],
               z = seen[2] / white[2];
  const auto part = [&](double red, double green, double blue) {
    return static_cast<float>(
        std::clamp(mean + red * x + green * y + blue * z, 0.0, 1.0));
  };
  return {part(3.2404542, -1.5371385, -0.4985314),
          part(-0.9692660, 1.8760108, 0.0415560),
          part(0.0556434, -0.2040259, 1.0572252)};
}

} // namespace

// The colours of a thin film are those its thickness gives them.
TEST_F(PhPbrLobesRender, AFilmHasTheColoursOfItsThickness) {
  const auto look = [](float F0, float weight, float thickness, float ior) {
    auto material = metal(0.03f, 0.0f);
    material->setBaseColor(PhColor(F0, F0, F0, 1.0f));
    material->setThinFilmWeight(weight);
    material->setThinFilmThickness(thickness / 1000.0f);
    material->setThinFilmIor(ior);
    Stage stage(sheet(), std::move(material));
    stage.surround(0.7f, 64, 0.7f);
    return stage.render();
  };
  const Seen white = look(1.0f, 0.0f, 0.0f, 1.0f);
  if (!white)
    GTEST_SKIP() << "offscreen render unavailable";
  const float light = white(kMiddle, kMiddle).g;
  ASSERT_GT(light, 0.2f);
  float colourful = 0.0f;
  for (const float F0 : {0.04f, 0.3f, 0.6f})
    for (const float ior : {1.3f, 1.8f})
      for (const float thickness : {150.0f, 250.0f, 400.0f}) {
        SCOPED_TRACE(std::to_string(F0) + " under " + std::to_string(ior) +
                     ", " + std::to_string(thickness));
        const PhVector3f want = filmOf(F0, thickness, ior);
        const PhColor is = look(F0, 1.0f, thickness, ior)(kMiddle, kMiddle);
        EXPECT_NEAR(is.r / light, want.x(), 0.045f);
        EXPECT_NEAR(is.g / light, want.y(), 0.045f);
        EXPECT_NEAR(is.b / light, want.z(), 0.045f);
        colourful = std::max(colourful, want.maxCoeff() - want.minCoeff());
      }
  EXPECT_GT(colourful, 0.2f);

  // Half of it covers half, and one without a thickness is none.
  const PhColor bare = look(0.3f, 0.0f, 400.0f, 1.8f)(kMiddle, kMiddle);
  const PhColor all = look(0.3f, 1.0f, 400.0f, 1.8f)(kMiddle, kMiddle);
  const PhColor half = look(0.3f, 0.5f, 400.0f, 1.8f)(kMiddle, kMiddle);
  EXPECT_NEAR(half.r, (bare.r + all.r) / 2.0f, 0.01f);
  EXPECT_NEAR(half.b, (bare.b + all.b) / 2.0f, 0.01f);
  EXPECT_NEAR(look(0.3f, 1.0f, 0.0f, 1.8f)(kMiddle, kMiddle).g, bare.g, 0.01f);
}

// A lamp's highlight has them, too, and they change with the angle.
TEST_F(PhPbrLobesRender, AFilmIsAnotherColourAtASlant) {
  const auto look = [](float weight) {
    auto material = metal(0.5f, 0.0f);
    material->setBaseColor(PhColor(0.3f, 0.3f, 0.3f, 1.0f));
    material->setThinFilmWeight(weight);
    material->setThinFilmThickness(0.4f);
    material->setThinFilmIor(1.8f);
    Stage stage(ball(), std::move(material));
    stage.surround(0.7f, 64, 0.7f);
    return stage.render();
  };
  const Seen bare = look(0.0f);
  if (!bare)
    GTEST_SKIP() << "offscreen render unavailable";
  const Seen filmed = look(1.0f);
  const auto tint = [](const PhColor &of) {
    const float sum = of.r + of.g + of.b;
    return PhVector3f(of.r / sum, of.g / sum, of.b / sum);
  };
  // As far out as the ball is seen leaning.
  int edge = kMiddle;
  while (edge + 1 < kSize && bare(edge + 1, kMiddle).g > 0.02f)
    ++edge;
  ASSERT_GT(edge, kMiddle + 8);
  const int out = kMiddle + (edge - kMiddle) * 8 / 10;
  EXPECT_LT((tint(bare(out, kMiddle)) - tint(bare(kMiddle, kMiddle))).norm(),
            0.02f);
  EXPECT_GT(
      (tint(filmed(out, kMiddle)) - tint(filmed(kMiddle, kMiddle))).norm(),
      0.05f);

  const auto lit = [](float weight) {
    auto material = metal(0.4f, 0.0f);
    material->setBaseColor(PhColor(0.3f, 0.3f, 0.3f, 1.0f));
    material->setThinFilmWeight(weight);
    material->setThinFilmThickness(0.4f);
    material->setThinFilmIor(1.8f);
    Stage stage(sheet(), std::move(material));
    stage.lamp(Type::Directional, {0.0f, 10.0f, 0.0f})->setIntensity(1.0f);
    return stage.render()(kMiddle, kMiddle);
  };
  const PhVector3f want = filmOf(0.3f, 400.0f, 1.8f);
  const PhColor under = lit(0.0f), over = lit(1.0f);
  ASSERT_GT(under.g, 0.05f);
  EXPECT_NEAR(over.g / under.g, want.y() / 0.3f, 0.15f);
  EXPECT_NEAR(over.b / under.b, want.z() / 0.3f, 0.15f);
  EXPECT_LT(over.r, over.g * 0.6f);
}

// What is seen through a tinted coat has its colour, more so the longer the
// way through it is; what the coat mirrors has not.
TEST_F(PhPbrLobesRender, ACoatTintsWhatIsBelowIt) {
  const PhColor tint(0.8f, 0.5f, 0.2f, 1.0f);
  const PhColor clear(1.0f, 1.0f, 1.0f, 1.0f);
  const auto look = [](const PhColor &coat, float weight, float ior,
                       const PhColor &base,
                       const std::function<void(Stage &)> &light) {
    auto material = lacquer(0.5f);
    material->setBaseColor(base);
    material->setCoatWeight(weight);
    material->setCoatIor(ior);
    material->setCoatColor(coat);
    Stage stage(sheet(), std::move(material));
    light(stage);
    return stage.render();
  };
  // Light that a coat which does not bend it lets in at 0 and at 60 degrees.
  for (const float slant : {0.0f, 60.0f}) {
    SCOPED_TRACE(slant);
    const float turn = slant * std::numbers::pi_v<float> / 180.0f;
    const auto lamp = [&](Stage &stage) {
      stage
          .lamp(Type::Directional,
                {10.0f * std::sin(turn), 10.0f * std::cos(turn), 0.0f})
          ->setIntensity(2.0f);
    };
    const Seen without = look(clear, 1.0f, 1.0f, clear, lamp);
    if (!without)
      GTEST_SKIP() << "offscreen render unavailable";
    const PhColor from = without(kMiddle, kMiddle);
    ASSERT_GT(from.g, 0.1f);
    const float ways = 0.5f * (1.0f + 1.0f / std::cos(turn));
    const PhColor all = look(tint, 1.0f, 1.0f, clear, lamp)(kMiddle, kMiddle);
    EXPECT_NEAR(all.r / from.r, std::pow(tint.r, ways), 0.02f);
    EXPECT_NEAR(all.g / from.g, std::pow(tint.g, ways), 0.02f);
    EXPECT_NEAR(all.b / from.b, std::pow(tint.b, ways), 0.02f);
    const PhColor half = look(tint, 0.5f, 1.0f, clear, lamp)(kMiddle, kMiddle);
    EXPECT_NEAR(half.b / from.b, 0.5f + 0.5f * std::pow(tint.b, ways), 0.02f);
  }
  // Light from all round, and what the coat mirrors of it.
  const auto around = [](Stage &stage) { stage.surround(0.8f, 64, 0.8f); };
  const PhColor black(0.0f, 0.0f, 0.0f, 1.0f);
  const PhColor shine =
      look(clear, 1.0f, 1.5f, black, around)(kMiddle, kMiddle);
  const PhColor tinted =
      look(tint, 1.0f, 1.5f, black, around)(kMiddle, kMiddle);
  EXPECT_GT(shine.g, 0.01f);
  EXPECT_NEAR(tinted.g, shine.g, 0.01f);
  EXPECT_NEAR(tinted.b, shine.b, 0.01f);
  const PhColor over = look(clear, 1.0f, 1.5f, clear, around)(kMiddle, kMiddle);
  const PhColor below = look(tint, 1.0f, 1.5f, clear, around)(kMiddle, kMiddle);
  // The mean of 1 / cos in the coat over all that comes in, and 1 out.
  const float ways = 0.5f * (1.1459f + 1.0f);
  EXPECT_NEAR((below.b - shine.b) / (over.b - shine.b), std::pow(tint.b, ways),
              0.03f);
}

// Something small and smooth, in a lamp's light that moves: its highlight falls
// between the pixels and is there again, unless it is steadied. What is flat is
// as it was.
TEST_F(PhPbrLobesRender, ASmallHighlightDoesNotComeAndGo) {
  const auto spread = [](bool steady) {
    float most = 0.0f, least = 1e9f;
    for (int step = 0; step < 12; ++step) {
      Stage stage(PhPrimitiveMesh3d::makeSphereGeometry(0.25f, 96, 64),
                  metal(0.12f, 0.0f));
      const float turn = 0.5f + 0.02f * static_cast<float>(step);
      stage
          .lamp(Type::Directional,
                {10.0f * std::sin(turn), 10.0f * std::cos(turn), 0.0f})
          ->setIntensity(0.05f);
      if (steady)
        stage.add("Steady")->addComponent(
            std::make_shared<PhSpecularAntialiasComponent3d>());
      const Seen seen = stage.render();
      if (!seen)
        return -1.0f;
      float bright = 0.0f;
      for (const PhColor &pixel : seen.pixels)
        bright = std::max(bright, pixel.g);
      most = std::max(most, bright);
      least = std::min(least, bright);
    }
    EXPECT_GT(least, 0.0f);
    return most / std::max(least, 1e-4f);
  };
  const float loose = spread(false);
  if (loose < 0.0f)
    GTEST_SKIP() << "offscreen render unavailable";
  const float steady = spread(true);
  EXPECT_GT(loose, 1.5f);
  EXPECT_LT(steady, 1.0f + (loose - 1.0f) * 0.5f);

  const auto flat = [](bool isSteadied) {
    Stage stage(sheet(), metal(0.2f, 0.0f));
    stage.lamp(Type::Directional, {0.0f, 10.0f, 0.0f})->setIntensity(0.05f);
    if (isSteadied)
      stage.add("Steady")->addComponent(
          std::make_shared<PhSpecularAntialiasComponent3d>());
    return stage.render();
  };
  expectSame(flat(true), flat(false), 0, kSize);
}

// Where half of the light from all round gets in: what is mirrored goes by how
// smooth the surface is and what is scattered by its colour, once that is asked
// for.
TEST_F(PhPbrLobesRender, OcclusionGoesByTheMaterial) {
  constexpr float kOpen = 0.5f;
  const auto share = [](std::shared_ptr<PhPbrMaterial3dResource> material,
                        bool byMaterial) {
    const auto look = [&](float open) {
      material->setGeometryOcclusion(open);
      Stage stage(sheet(), material);
      stage.surround(0.6f, 64, 0.6f);
      auto occlusion = std::make_shared<PhAmbientOcclusionComponent3d>();
      occlusion->setByMaterial(byMaterial);
      stage.add("Occlusion")->addComponent(occlusion);
      const Seen seen = stage.render();
      return seen ? seen(kMiddle, kMiddle).g : -1.0f;
    };
    const float whole = look(1.0f);
    return whole < 0.0f ? -1.0f : look(kOpen) / std::max(whole, 1e-4f);
  };
  // Jimenez's, and Lagarde's seen head on.
  const auto lighter = [](float open, float color) {
    const float a = 2.0404f * color - 0.3324f;
    const float b = -4.7951f * color + 0.6417f;
    const float c = 2.7552f * color + 0.6903f;
    return std::max(open, ((open * a + b) * open + c) * open);
  };
  const auto mirrored = [](float open, float roughness) {
    return std::pow(1.0f + open,
                    std::exp2(-16.0f * roughness * roughness - 1.0f)) -
           1.0f + open;
  };
  const auto matt = [](float color) {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(color, color, color, 1.0f));
    material->setSpecularWeight(0.0f);
    return material;
  };
  if (share(matt(0.8f), false) < 0.0f)
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_NEAR(share(matt(0.8f), false), kOpen, 0.01f);
  EXPECT_NEAR(share(matt(0.8f), true), lighter(kOpen, 0.8f), 0.02f);
  EXPECT_NEAR(share(matt(0.1f), true), lighter(kOpen, 0.1f), 0.02f);
  // Rough metal sends a little less back than it does head on.
  for (const float roughness : {0.1f, 0.4f, 0.9f}) {
    EXPECT_NEAR(share(metal(roughness, 0.0f), false), kOpen, 0.01f);
    EXPECT_NEAR(share(metal(roughness, 0.0f), true),
                lighter(mirrored(kOpen, roughness), 0.8f), 0.04f)
        << roughness;
  }

  // At a slant into a deep crease it is dark, and not black.
  const auto edge = [](float open) {
    auto material = metal(0.1f, 0.0f);
    material->setGeometryOcclusion(open);
    Stage stage(ball(), material);
    stage.surround(0.6f, 64, 0.6f);
    auto occlusion = std::make_shared<PhAmbientOcclusionComponent3d>();
    occlusion->setByMaterial(true);
    stage.add("Occlusion")->addComponent(occlusion);
    const Seen seen = stage.render();
    // It ends 39 pixels from the middle.
    return seen.side(38);
  };
  const float whole = edge(1.0f);
  EXPECT_GT(edge(0.3f), 0.05f * whole);
  EXPECT_LT(edge(0.3f), 0.5f * whole);
}

// The far side of a pane mirrors as this one does, back and forth, and what
// goes through it twice has its colour twice.
TEST_F(PhPbrLobesRender, APaneMirrorsOnBothSides) {
  const auto look = [](bool thin, float leaves, float weight) {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    material->setSpecularRoughness(0.4f);
    material->setSpecularIor(2.5f);
    material->setTransmissionWeight(weight);
    material->setTransmissionColor(PhColor(leaves, leaves, leaves, 1.0f));
    material->setGeometryThickness(0.0f);
    material->setGeometryThinWalled(thin);
    Stage stage(sheet(), std::move(material));
    // What it mirrors of a lamp, with nothing behind it.
    stage.lamp(Type::Directional, {0.0f, 10.0f, 0.0f})->setIntensity(0.5f);
    return stage.render();
  };
  const Seen one = look(false, 1.0f, 1.0f);
  if (!one)
    GTEST_SKIP() << "offscreen render unavailable";
  const double mirrors = std::pow(1.5 / 3.5, 2.0);
  const float is = one(kMiddle, kMiddle).g;
  ASSERT_GT(is, 0.05f);
  ASSERT_LT(is, 0.5f);

  for (const double leaves : {1.0, 0.6, 0.0}) {
    SCOPED_TRACE(leaves);
    // Every way back and forth, one after the other.
    double both = mirrors;
    double goes = (1.0 - mirrors) * (1.0 - mirrors) * leaves * leaves * mirrors;
    for (int k = 0; k < 20; ++k, goes *= mirrors * mirrors * leaves * leaves)
      both += goes;
    EXPECT_NEAR(
        look(true, static_cast<float>(leaves), 1.0f)(kMiddle, kMiddle).g / is,
        both / mirrors, 0.03);
  }
  // Nothing comes back from the far side of what lets nothing through.
  EXPECT_NEAR(look(true, 1.0f, 0.0f)(kMiddle, kMiddle).g, is, 0.005f);
}

// To an eye at the lamp it shines wherever it is, as bright as a mirror that is
// turned to both; to one elsewhere it is dark.
TEST_F(PhPbrLobesRender, LightGoesBackToWhereItCameFrom) {
  const auto look = [](float back, Type type, const PhVector3f &from,
                       float anisotropy) {
    auto material = metal(0.35f, anisotropy);
    material->setSpecularRetroreflection(back);
    Stage stage(sheet(), std::move(material));
    const auto light = stage.lamp(type, from);
    light->setAreaWidth(0.3f);
    light->setAreaHeight(0.3f);
    light->setIntensity(4.0f);
    return stage.render();
  };
  const PhVector3f eye(0.0f, 6.0f, 0.0f);
  for (const Type type : {Type::Point, Type::Rectangle})
    for (const float anisotropy : {0.0f, 0.6f}) {
      SCOPED_TRACE(testing::Message() << int(type) << ", " << anisotropy);
      const Seen plain = look(0.0f, type, eye, anisotropy);
      if (!plain)
        GTEST_SKIP() << "offscreen render unavailable";
      const Seen all = look(1.0f, type, eye, anisotropy);
      const Seen half = look(0.5f, type, eye, anisotropy);
      const float middle = plain.side(0);
      ASSERT_GT(middle, 0.05f);
      ASSERT_LT(middle, 0.95f);
      EXPECT_NEAR(all.side(0), middle, middle * 0.05f) << "head on it is alike";
      EXPECT_GT(all.side(50), 0.25f * middle);
      EXPECT_LT(plain.side(50), 0.1f * all.side(50));
      EXPECT_NEAR(half.side(50), 0.5f * (all.side(50) + plain.side(50)), 0.01f);
      // From aside, where a mirror would not show it either.
      const Seen aside = look(1.0f, type, {12.0f, 6.0f, 0.0f}, anisotropy);
      EXPECT_LT(aside.side(0), 0.05f * middle);
    }
  // And neither makes light nor loses it.
  auto white = metal(0.4f, 0.0f);
  white->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  white->setSpecularRetroreflection(0.7f);
  Stage stage(ball(), std::move(white));
  stage.surround(0.8f, 64, 0.8f);
  const Seen seen = stage.render();
  for (const int off : {0, 15, 30, 36})
    EXPECT_NEAR(seen.side(off) / seen(2, 2).g, 1.0f, 0.03f) << "at " << off;
}
