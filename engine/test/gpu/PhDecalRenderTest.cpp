#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhDecalComponent3d.hpp>
#include <scene/3d/components/PhEnvironmentComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Decals: that a surface under one is what it says, and is lit as any that is.
namespace {

constexpr int kSize = 128;
constexpr int kMiddle = kSize / 2;
using Type = PhLightComponent3d::LightType;
using Pbr = PhPbrMaterial3dResource;

class PhDecalRender : public ::testing::Test {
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

bool PhDecalRender::_engineReady = false;

// What is seen as linear light.
struct Seen {
  std::vector<PhColor> pixels;
  const PhColor &operator()(int x, int y) const {
    return pixels.at(static_cast<size_t>(y) * kSize + x);
  }
  const PhColor &middle() const { return (*this)(kMiddle, kMiddle); }
};

// The furthest any of the colours of two is from the other's.
float apart(const PhColor &a, const PhColor &b) {
  return std::max(
      {std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
}
float apart(const Seen &a, const Seen &b) {
  float most = 0.0f;
  for (size_t i = 0; i < a.pixels.size(); ++i)
    most = std::max(most, apart(a.pixels[i], b.pixels.at(i)));
  return most;
}

// A sheet at the origin, whose front is towards an eye that looks along +Z: as
// a decal without a turn does.
struct Stage {
  PhScene3d scene;
  PhNode3d *sheet = nullptr;

  explicit Stage(std::shared_ptr<PhMaterial3dResource> material) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto *eye = add("Camera");
    eye->transform().setPosition({0.0f, 0.0f, -4.0f});
    auto camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({kSize, kSize});
    camera->setPerspective(53.130102f, 0.1f, 100.0f); // 4 m across at the sheet
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    scene.setRuntimeCamera(camera.get());
    sheet = add("Sheet");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(8.0f, 8.0f, 0.02f))));
    sheet->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    sheet->addComponent(renderer);
  }

  PhNode3d *add(const std::string &name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }

  std::shared_ptr<PhLightComponent3d> lamp(Type type, const PhVector3f &from) {
    auto *node = add("Lamp");
    node->transform().setPosition(from);
    node->transform().lookAt(PhVector3f(0.0f, 0.001f, 0.0f));
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(type);
    light->setRange(1000.0f);
    light->setCastShadows(false);
    node->addComponent(light);
    return light;
  }

  std::shared_ptr<PhDecalComponent3d>
  decal(const PhVector3f &size, const PhVector3f &at = {0.0f, 0.0f, 0.0f}) {
    auto *node = add("Decal");
    node->transform().setPosition(at);
    auto made = std::make_shared<PhDecalComponent3d>();
    made->setSize(size);
    node->addComponent(made);
    return made;
  }

  // Bright above and dark below.
  void surround() {
    auto image = std::make_shared<PhImage>(128, 64, PhPixelFormat::RGBA8);
    for (int y = 0; y < 64; ++y)
      for (int x = 0; x < 128; ++x) {
        const float value = y < 32 ? 0.9f : 0.2f;
        image->setPixel(x, y, PhColor(value, value * 0.8f, value, 1.0f));
      }
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(image);
    texture->prepareGpuResources();
    auto around = std::make_shared<PhEnvironmentComponent3d>();
    around->setToneMapping(PhToneMapping::None);
    around->setTexture(PhRef<PhTextureResource>(texture));
    add("Environment")->addComponent(around);
  }

  Seen render() {
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    Seen seen;
    const bool isDrawn = renderer.render(scene) && renderer.image();
    EXPECT_TRUE(isDrawn);
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x) {
        const PhColor c =
            isDrawn ? renderer.image()->getPixel(x, y) : PhColor();
        seen.pixels.emplace_back(std::pow(c.r, 2.2f), std::pow(c.g, 2.2f),
                                 std::pow(c.b, 2.2f), c.a);
      }
    return seen;
  }
};

// The pixel that looks at a place of the sheet.
int across(float x) { return int(std::lround((x / 4.0f + 0.5f) * kSize)); }
int down(float y) { return int(std::lround((0.5f - y / 4.0f) * kSize)); }

PhRef<PhTextureResource>
picture(int width, int height, const std::function<PhColor(int, int)> &color) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x)
      image->setPixel(x, y, color(x, y));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  texture->prepareGpuResources();
  return PhRef<PhTextureResource>(texture);
}

std::shared_ptr<Pbr> matte(const PhColor &color) {
  auto material = std::make_shared<Pbr>();
  material->setBaseColor(color);
  material->setSpecularWeight(0.0f);
  material->setSpecularRoughness(1.0f);
  return material;
}

const PhColor kBlack(0.0f, 0.0f, 0.0f, 1.0f), kWhite(1.0f, 1.0f, 1.0f, 1.0f);
const PhColor kRed(1.0f, 0.0f, 0.0f, 1.0f), kGreen(0.0f, 1.0f, 0.0f, 1.0f);
const PhColor kBlue(0.0f, 0.0f, 1.0f, 1.0f);

} // namespace

// The right way round, where its box is and nowhere else, and see-through where
// it is.
TEST_F(PhDecalRender, ItsPictureLiesOnTheSurface) {
  Stage stage(matte(kBlack));
  stage.lamp(Type::Directional, {0.0f, 0.0f, -10.0f});
  auto decal = stage.decal({2.0f, 1.0f, 0.5f}, {0.5f, 0.5f, 0.0f});
  decal->setSurfaceWeight(0.0f);
  decal->setBaseColorMap(picture(64, 64, [](int x, int y) {
    return y < 32 ? (x < 32 ? kRed : kGreen)
                  : (x < 32 ? kBlue : PhColor(1.0f, 1.0f, 1.0f, 0.0f));
  }));
  const Seen seen = stage.render();
  const auto at = [&](float x, float y) { return seen(across(x), down(y)); };
  const float lit = at(0.0f, 0.75f).r;
  EXPECT_GT(lit, 0.2f);
  EXPECT_LT(apart(at(0.0f, 0.75f), PhColor(lit, 0.0f, 0.0f)), 0.01f);
  EXPECT_LT(apart(at(1.0f, 0.75f), PhColor(0.0f, lit, 0.0f)), 0.01f);
  EXPECT_LT(apart(at(0.0f, 0.25f), PhColor(0.0f, 0.0f, lit)), 0.01f);
  EXPECT_LT(apart(at(1.0f, 0.25f), kBlack), 0.01f) << "nothing is there";
  for (const auto &[x, y] :
       {std::pair(-0.6f, 0.5f), {1.6f, 0.5f}, {0.0f, 1.1f}, {0.0f, -0.1f}})
    EXPECT_LT(apart(at(x, y), kBlack), 0.01f) << x << ", " << y;
}

// One that covers it all makes it the surface it describes, under every light
// there is, whatever it was: metal, lacquered, cloth.
TEST_F(PhDecalRender, ASurfaceUnderOneIsLitAsSuch) {
  const auto wanted = [] {
    auto material = std::make_shared<Pbr>();
    material->setBaseColor(PhColor(0.7f, 0.4f, 0.1f, 1.0f));
    material->setBaseMetalness(0.6f);
    material->setSpecularRoughness(0.35f);
    return material;
  };
  const auto coated = [] {
    auto material = matte(PhColor(0.1f, 0.2f, 0.8f, 1.0f));
    material->setSpecularWeight(1.0f);
    material->setSpecularRoughness(0.8f);
    material->setCoatWeight(1.0f);
    material->setFuzzWeight(0.5f);
    return material;
  };
  const auto brushed = [] {
    auto material = matte(PhColor(0.9f, 0.9f, 0.9f, 1.0f));
    material->setSpecularWeight(1.0f);
    material->setBaseMetalness(1.0f);
    material->setSpecularRoughness(0.5f);
    material->setSpecularRoughnessAnisotropy(0.8f);
    material->setEmissionColor(kRed);
    material->setEmissionLuminance(0.3f);
    return material;
  };
  const auto skin = [] {
    auto material = std::make_shared<Pbr>();
    material->setBaseColor(PhColor(0.9f, 0.6f, 0.5f, 1.0f));
    material->setSubsurfaceWeight(0.8f);
    return material;
  };
  const std::vector<std::pair<std::string, std::function<void(Stage &)>>>
      lights = {
          {"point",
           [](Stage &stage) {
             stage.lamp(Type::Point, {1.0f, 1.0f, -2.0f})->setIntensity(4.0f);
           }},
          {"area",
           [](Stage &stage) {
             stage.lamp(Type::Rectangle, {-1.0f, 0.5f, -2.0f})
                 ->setIntensity(4.0f);
           }},
          {"environment", [](Stage &stage) {
             stage.surround();
             stage.lamp(Type::Directional, {0.0f, 1.0f, -9.0f})
                 ->setIntensity(0.0f);
           }}};
  for (const auto &[name, light] : lights) {
    SCOPED_TRACE(name);
    Stage plain(wanted());
    light(plain);
    const Seen as = plain.render();
    float brightest = 0.0f;
    for (const PhColor &pixel : as.pixels)
      brightest = std::max(brightest, pixel.r);
    EXPECT_GT(brightest, 0.05f);
    int which = 0;
    for (const auto &from : {coated(), brushed(), skin()}) {
      SCOPED_TRACE(which++);
      Stage stage(from);
      light(stage);
      EXPECT_GT(apart(stage.render(), as), 0.03f) << "nothing to change";
      auto decal = stage.decal({20.0f, 20.0f, 0.5f});
      decal->setBaseColor(PhColor(0.7f, 0.4f, 0.1f, 1.0f));
      decal->setBaseMetalness(0.6f);
      decal->setSpecularRoughness(0.35f);
      EXPECT_LT(apart(stage.render(), as), 0.012f);
    }
  }
}

// Bumps, along the ways of the picture: a lamp from the right lights what leans
// to the right.
TEST_F(PhDecalRender, ItsNormalMapLeansTheSurface) {
  const float lean = 0.5f, height = std::sqrt(0.75f);
  for (const bool isUp : {false, true}) {
    SCOPED_TRACE(isUp);
    Stage stage(matte(kWhite));
    stage
        .lamp(Type::Directional, isUp ? PhVector3f(0.0f, 5.0f, -5.0f)
                                      : PhVector3f(5.0f, 0.0f, -5.0f))
        ->setIntensity(1.0f);
    const float flat = stage.render().middle().g;
    auto decal = stage.decal({1.0f, 1.0f, 0.5f});
    decal->setColorWeight(0.0f);
    decal->setSurfaceWeight(0.0f);
    for (const float way : {1.0f, -1.0f}) {
      decal->setNormalMap(picture(8, 8, [&](int, int) {
        const float along = 0.5f + 0.5f * lean * way;
        return PhColor(isUp ? 0.5f : along, isUp ? along : 0.5f,
                       0.5f + 0.5f * height, 1.0f);
      }));
      const Seen seen = stage.render();
      EXPECT_NEAR(seen.middle().g / flat, height + lean * way, 0.03f) << way;
      EXPECT_NEAR(seen(across(1.0f), kMiddle).g, flat, 0.01f);
    }
    // Twice as steep.
    decal->setNormalScale(2.0f);
    EXPECT_NEAR(stage.render().middle().g / flat,
                (height - 2.0f * lean) / std::hypot(height, 2.0f * lean) < 0.0f
                    ? 0.0f
                    : 1.0f,
                0.03f);
  }
}

// Which one is on top, how much of it there is, and what it leaves alone.
TEST_F(PhDecalRender, OneLiesOnAnother) {
  Stage stage(matte(kBlack));
  stage.lamp(Type::Directional, {0.0f, 0.0f, -10.0f});
  auto red = stage.decal({2.0f, 2.0f, 0.5f});
  red->setBaseColor(kRed);
  red->setSurfaceWeight(0.0f);
  auto green = stage.decal({1.0f, 1.0f, 0.5f});
  green->setBaseColor(kGreen);
  green->setSurfaceWeight(0.0f);
  const float lit = stage.render().middle().g;
  EXPECT_GT(lit, 0.2f);
  EXPECT_LT(stage.render().middle().r, 0.01f) << "the later one is on top";
  green->setOpacity(0.25f);
  EXPECT_NEAR(stage.render().middle().g, lit * 0.25f, 0.01f);
  EXPECT_NEAR(stage.render().middle().r, lit * 0.75f, 0.01f);
  green->setOpacity(1.0f);
  red->setSortingOrder(1);
  EXPECT_LT(stage.render().middle().g, 0.01f);
  EXPECT_NEAR(stage.render().middle().r, lit, 0.01f);
  // Of the layers it does not reach.
  red->setAffects(2);
  EXPECT_NEAR(stage.render().middle().g, lit, 0.01f);
  EXPECT_LT(stage.render().middle().r, 0.01f);
  // It shines where nothing lights it.
  green->setEmissionColor(kBlue);
  green->setEmissionLuminance(0.5f);
  green->setBaseColor(kWhite);
  green->setOpacity(0.5f);
  EXPECT_NEAR(stage.render().middle().b, 0.25f + lit * 0.5f, 0.01f);
}

// Beyond its box, or turned away from it, a surface has none.
TEST_F(PhDecalRender, ItReachesNoFurtherThanItsBox) {
  Stage stage(matte(kBlack));
  stage.lamp(Type::Directional, {0.0f, 0.0f, -10.0f});
  auto decal = stage.decal({1.0f, 1.0f, 0.5f});
  decal->setSurfaceWeight(0.0f);
  const float lit = stage.render().middle().g;
  EXPECT_GT(lit, 0.2f);
  decal->node()->transform().setPosition({0.0f, 0.0f, -0.3f});
  EXPECT_LT(stage.render().middle().g, 0.01f);
  // Before the surface or behind it, it is no light that shines on it.
  for (const float z : {-0.24f, -0.1f, 0.0f, 0.1f, 0.2f}) {
    decal->node()->transform().setPosition({0.0f, 0.0f, z});
    EXPECT_NEAR(stage.render().middle().g, lit, 0.01f) << z;
  }
  // Half way to its front, which is where it begins to fade, and half of that.
  decal->setDepthFade(0.5f);
  decal->node()->transform().setPosition({0.0f, 0.0f, -0.01f});
  EXPECT_NEAR(stage.render().middle().g, lit, 0.01f);
  decal->node()->transform().setPosition({0.0f, 0.0f, -0.1975f});
  EXPECT_NEAR(stage.render().middle().g, lit * 0.5f, 0.03f);
  decal->setDepthFade(0.0f);
  decal->node()->transform().setPosition({0.0f, 0.0f, 0.0f});
  decal->setSize({4.0f, 4.0f, 4.0f});
  stage.sheet->setEulerAngles({0.0f, 50.0f, 0.0f});
  EXPECT_GT(stage.render().middle().g, 0.1f);
  decal->setAngleLimit(45.0f);
  EXPECT_LT(stage.render().middle().g, 0.01f);
}

// It is no light: a scene with nothing else is lit as one without any.
TEST_F(PhDecalRender, ItIsNoLight) {
  Stage stage(matte(kWhite));
  const Seen before = stage.render();
  EXPECT_GT(before.middle().g, 0.1f);
  auto decal = stage.decal({1.0f, 1.0f, 0.5f});
  decal->setBaseColor(kRed);
  decal->setSurfaceWeight(0.0f);
  const Seen after = stage.render();
  EXPECT_NEAR(after.middle().r, before.middle().r, 0.01f);
  EXPECT_LT(after.middle().g, 0.01f);
  EXPECT_LT(apart(after(4, 4), before(4, 4)), 0.01f);
}

// More than there is room for, and before the lamp in the tree.
TEST_F(PhDecalRender, TooManyLeaveTheLightsAlone) {
  Stage stage(matte(kWhite));
  for (int i = 0; i < 300; ++i)
    stage.decal({0.1f, 0.1f, 0.5f}, {1.5f, 1.5f, 0.0f})->setSortingOrder(-1);
  auto light = stage.lamp(Type::Directional, {0.0f, 0.0f, -10.0f});
  light->setColor(kRed);
  const Seen seen = stage.render();
  EXPECT_GT(seen.middle().r, 0.2f);
  EXPECT_LT(seen.middle().g, 0.01f);
}

TEST_F(PhDecalRender, ALitMaterialTakesItAndAnUnlitOneDoesNot) {
  auto lit = std::make_shared<PhLitMaterial3dResource>();
  lit->setBaseColor(kWhite);
  auto unlit = std::make_shared<PhUnlitMaterial3dResource>();
  unlit->setBaseColor(kWhite);
  for (const bool isLit : {true, false}) {
    SCOPED_TRACE(isLit);
    Stage stage(isLit ? std::shared_ptr<PhMaterial3dResource>(lit) : unlit);
    stage.lamp(Type::Directional, {0.0f, 3.0f, -5.0f});
    const PhColor before = stage.render().middle();
    stage.decal({1.0f, 1.0f, 0.5f})->setBaseColor(kRed);
    const PhColor after = stage.render().middle();
    EXPECT_GT(before.g, 0.2f);
    if (isLit)
      EXPECT_LT(after.g, before.g * 0.3f);
    else
      EXPECT_NEAR(after.g, before.g, 0.01f);
  }
}

// Seen small, a fine pattern is the grey it comes to and does not flicker.
TEST_F(PhDecalRender, AFinePatternSeenSmallIsSmooth) {
  Stage stage(matte(kBlack));
  stage.lamp(Type::Directional, {0.0f, 0.0f, -10.0f});
  auto decal = stage.decal({1.0f, 1.0f, 0.5f});
  decal->setSurfaceWeight(0.0f);
  const float lit = stage.render().middle().g;
  decal->setBaseColorMap(picture(1024, 1024, [](int x, int y) {
    return (x / 4 + y / 4) % 2 ? kWhite : PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  }));
  const Seen seen = stage.render();
  float least = 1.0f, most = 0.0f;
  for (int y = across(-0.4f); y < across(0.4f); ++y)
    for (int x = across(-0.4f); x < across(0.4f); ++x) {
      least = std::min(least, seen(x, y).g);
      most = std::max(most, seen(x, y).g);
    }
  EXPECT_GT(least, lit * 0.1f);
  EXPECT_LT(most - least, lit * 0.05f);
}
