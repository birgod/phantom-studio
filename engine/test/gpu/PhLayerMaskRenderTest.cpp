#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhAmbientOcclusionComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhEnvironmentComponent3d.hpp>
#include <scene/3d/components/PhFogComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhPanoramicCameraComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <scene/3d/components/PhReflectionProbeComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// What a camera shows, a light reaches and a mirror sees, by the layers its
// nodes are in.
namespace {

constexpr int kSize = 128;
constexpr uint32_t kFirst = 1, kSecond = 2, kThird = 4;
const PhColor kBlack(0.0f, 0.0f, 0.0f, 1.0f);
const PhColor kWhite(1.0f, 1.0f, 1.0f, 1.0f);
const PhColor kRed(1.0f, 0.0f, 0.0f, 1.0f);
const PhColor kGreen(0.0f, 1.0f, 0.0f, 1.0f);
const PhColor kBlue(0.0f, 0.0f, 1.0f, 1.0f);

class PhLayerMaskRender : public ::testing::Test {
protected:
  static bool _engineReady;

  PhScene3d scene;
  std::vector<std::shared_ptr<void>> kept;
  PhScene3dRenderer renderer;
  PhCameraComponent3d *camera = nullptr;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  // Above the floor, looking down on it: the right of the picture is +x and
  // its top is +z.
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    renderer.setSize(kSize, kSize);
    if (!renderer.isReady())
      GTEST_SKIP() << "offscreen render unavailable";
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    scene.setAmbientLight(kBlack);
    scene.setClearColor(kBlack);
    auto *eye = add("Camera", {0.0f, 10.0f, 0.0f});
    eye->setEulerAngles({90.0f, 0.0f, 0.0f});
    camera = &give<PhCameraComponent3d>(eye);
    camera->setResolution({kSize, kSize});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    scene.setRuntimeCamera(camera);
  }

  PhNode3d *add(const std::string &name, const PhVector3f &at,
                uint32_t layer = 0, PhNode3d *under = nullptr) {
    auto *node = (under ? under : scene.rootNode())
                     ->addChild(std::make_unique<PhNode3d>(name));
    node->transform().setPosition(at);
    node->setLayer(layer);
    return node;
  }

  template <typename T> static T &give(PhNode3d *node) {
    auto component = std::make_shared<T>();
    T &raw = *component;
    node->addComponent(std::move(component));
    return raw;
  }

  void show(PhNode3d *node, std::shared_ptr<PhMesh3d> shape,
            std::shared_ptr<PhMaterial3dResource> material) {
    auto mesh = std::make_shared<PhMesh3dResource>(std::move(shape));
    kept.push_back(mesh);
    kept.push_back(material);
    give<PhMeshComponent3d>(node).setMesh(PhRef<PhMesh3dResource>(mesh));
    give<PhMeshRendererComponent3d>(node).setMaterialAt(0, material);
  }

  // Of its own colour whatever the light.
  PhNode3d *plate(const PhVector3f &at, const PhColor &color, uint32_t layer,
                  float size = 3.0f, PhNode3d *under = nullptr) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    auto *node = add("Plate", at, layer, under);
    show(node, PhPrimitiveMesh3d::makePlaneGeometry(size, size), material);
    return node;
  }

  static std::shared_ptr<PhPbrMaterial3dResource> chalk() {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(kWhite);
    material->setSpecularRoughness(1.0f);
    material->setSpecularWeight(0.0f);
    return material;
  }

  PhNode3d *floor(const PhVector3f &at, uint32_t layer, float size = 20.0f) {
    auto *node = add("Floor", at, layer);
    show(node, PhPrimitiveMesh3d::makePlaneGeometry(size, size), chalk());
    return node;
  }

  // Straight down on everything.
  PhLightComponent3d &sun(const PhColor &color, uint32_t affects) {
    auto *node = add("Sun", {0.0f, 8.0f, 0.0f});
    node->setEulerAngles({90.0f, 0.0f, 0.0f});
    auto &light = give<PhLightComponent3d>(node);
    light.setLightType(PhLightComponent3d::LightType::Directional);
    light.setColor(color);
    light.setIntensity(3.0f);
    light.setCastShadows(false);
    light.setAffects(affects);
    return light;
  }

  std::shared_ptr<PhImageTextureResource> picture(const PhColor &color) {
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(PhImage::createSolid(64, 32, color));
    texture->prepareGpuResources();
    kept.push_back(texture);
    return texture;
  }

  PhImage draw() {
    scene.load();
    renderer.setClearColor(scene.clearColor());
    EXPECT_TRUE(renderer.render(scene));
    const PhImage *image = renderer.image();
    PhImage copy(kSize, kSize, PhPixelFormat::RGBA8);
    EXPECT_NE(image, nullptr);
    if (image)
      std::memcpy(copy.data(), image->data(), size_t(kSize) * kSize * 4);
    return copy;
  }
};

bool PhLayerMaskRender::_engineReady = false;

// Two and a half metres to the left and to the right of the middle.
constexpr int kLeft = kSize / 2 - 28, kRight = kSize / 2 + 28;

#define EXPECT_LOOKS(image, x, y, color)                                       \
  do {                                                                         \
    const PhColor is = (image).getPixel(x, y);                                 \
    EXPECT_NEAR(is.r, (color).r, 0.02f);                                       \
    EXPECT_NEAR(is.g, (color).g, 0.02f);                                       \
    EXPECT_NEAR(is.b, (color).b, 0.02f);                                       \
  } while (false)

int differing(const PhImage &a, const PhImage &b) {
  int count = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      const PhColor p = a.getPixel(x, y), q = b.getPixel(x, y);
      if (std::abs(p.r - q.r) + std::abs(p.g - q.g) + std::abs(p.b - q.b) >
          0.01f)
        ++count;
    }
  return count;
}

TEST_F(PhLayerMaskRender, ACameraShowsWhatIsInItsMask) {
  plate({-2.5f, 0.0f, 0.0f}, kRed, kFirst);
  plate({2.5f, 0.0f, 0.0f}, kGreen, kSecond);
  PhImage image = draw();
  EXPECT_LOOKS(image, kLeft, kSize / 2, kRed);
  EXPECT_LOOKS(image, kRight, kSize / 2, kGreen);

  camera->setCullingMask(kSecond);
  image = draw();
  EXPECT_LOOKS(image, kLeft, kSize / 2, kBlack);
  EXPECT_LOOKS(image, kRight, kSize / 2, kGreen);

  camera->setCullingMask(0);
  image = draw();
  EXPECT_LOOKS(image, kRight, kSize / 2, kBlack);
}

// One without a layer of its own is in those of what it is under, and one with
// its own is not hidden with that.
TEST_F(PhLayerMaskRender, ANodeIsInTheLayersOfWhatItIsUnder) {
  auto *group = add("Group", {}, kSecond);
  auto *follows = plate({-2.5f, 0.0f, 0.0f}, kRed, 0, 3.0f, group);
  auto *own = plate({2.5f, 0.0f, 0.0f}, kGreen, kFirst, 3.0f, group);
  EXPECT_EQ(follows->shownLayers(), kSecond);
  EXPECT_EQ(own->shownLayers(), kFirst);
  EXPECT_EQ(scene.rootNode()->shownLayers(), kFirst);

  camera->setCullingMask(kSecond);
  PhImage image = draw();
  EXPECT_LOOKS(image, kLeft, kSize / 2, kRed);
  EXPECT_LOOKS(image, kRight, kSize / 2, kBlack);

  camera->setCullingMask(kFirst);
  image = draw();
  EXPECT_LOOKS(image, kLeft, kSize / 2, kBlack);
  EXPECT_LOOKS(image, kRight, kSize / 2, kGreen);
}

TEST_F(PhLayerMaskRender, WhatACameraHidesStillCastsItsShadow) {
  floor({}, kFirst);
  plate({0.0f, 2.0f, 0.0f}, kBlue, kSecond, 2.0f);
  sun(kWhite, 0xffffffffu).setCastShadows(true);
  camera->setCullingMask(kFirst);
  const PhImage image = draw();
  EXPECT_LOOKS(image, kSize / 2, kSize / 2, kBlack);
  EXPECT_GT(image.getPixel(kLeft, kSize / 2).r, 0.5f);
}

// The two halves of the floor are one mesh in one material, which would be
// drawn together.
TEST_F(PhLayerMaskRender, ALightReachesWhatItAffects) {
  const auto shape = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(4.0f, 4.0f));
  const auto material = chalk();
  kept.push_back(shape);
  kept.push_back(material);
  const auto half = [&](float x, uint32_t layer) {
    auto *node = add("Half", {x, 0.0f, 0.0f}, layer);
    give<PhMeshComponent3d>(node).setMesh(PhRef<PhMesh3dResource>(shape));
    give<PhMeshRendererComponent3d>(node).setMaterialAt(0, material);
  };
  half(-2.5f, kFirst);
  half(2.5f, kSecond);
  auto &red = sun(kRed, kFirst);
  sun(kGreen, kSecond);

  PhImage image = draw();
  PhColor left = image.getPixel(kLeft, kSize / 2);
  PhColor right = image.getPixel(kRight, kSize / 2);
  EXPECT_GT(left.r, 0.5f);
  EXPECT_LT(left.g, 0.02f);
  EXPECT_LT(right.r, 0.02f);
  EXPECT_GT(right.g, 0.5f);

  red.setAffects(kFirst | kSecond);
  image = draw();
  right = image.getPixel(kRight, kSize / 2);
  EXPECT_GT(right.r, 0.5f);
  EXPECT_GT(right.g, 0.5f);
}

// The light a scene without a lamp has is not for what its lamps leave out.
TEST_F(PhLayerMaskRender, WhatNoLampReachesIsDark) {
  floor({}, kFirst);
  sun(kWhite, kSecond);
  EXPECT_LOOKS(draw(), kSize / 2, kSize / 2, kBlack);
}

TEST_F(PhLayerMaskRender, WhatALightDoesNotReachIsNotInItsWay) {
  floor({}, kFirst);
  plate({0.0f, 2.0f, 0.0f}, kBlue, kSecond, 2.0f);
  auto &light = sun(kWhite, 0xffffffffu);
  light.setCastShadows(true);
  camera->setCullingMask(kFirst);
  EXPECT_LOOKS(draw(), kSize / 2, kSize / 2, kBlack);
  light.setAffects(kFirst);
  EXPECT_GT(draw().getPixel(kSize / 2, kSize / 2).r, 0.5f);
  light.setAffects(0xffffffffu);
  EXPECT_LOOKS(draw(), kSize / 2, kSize / 2, kBlack);
}

// As a light, and as a picture laid over things.
TEST_F(PhLayerMaskRender, AProjectorReachesWhatItAffects) {
  floor({-2.5f, 0.0f, 0.0f}, kFirst, 4.0f);
  floor({2.5f, 0.0f, 0.0f}, kSecond, 4.0f);
  sun(kWhite, 0); // or it is lit as a scene without a lamp is
  auto *node = add("Projector", {0.0f, 8.0f, 0.0f});
  node->setEulerAngles({90.0f, 0.0f, 0.0f});
  auto &projector = give<PhProjectorComponent3d>(node);
  projector.setPerspective(90.0f, 0.1f, 100.0f);
  projector.setTexture(PhRef<PhTextureResource>(picture(kGreen)));
  for (const auto mode : {PhProjectorComponent3d::ShadingMode::Decal,
                          PhProjectorComponent3d::ShadingMode::Light}) {
    projector.setShadingMode(mode);
    projector.setAffects(0xffffffffu);
    PhImage image = draw();
    const float left = image.getPixel(kLeft, kSize / 2).g;
    EXPECT_GT(left, 0.05f);
    EXPECT_GT(image.getPixel(kRight, kSize / 2).g, 0.05f);

    projector.setAffects(kSecond);
    image = draw();
    EXPECT_LT(image.getPixel(kLeft, kSize / 2).g, left * 0.1f);
    EXPECT_GT(image.getPixel(kRight, kSize / 2).g, 0.05f);
  }
}

// So that it can lie over another picture.
TEST_F(PhLayerMaskRender, TheSkyIsShownWithTheLayersOfItsNode) {
  auto *sky = add("Environment", {}, kSecond);
  auto &environment = give<PhEnvironmentComponent3d>(sky);
  environment.setToneMapping(PhToneMapping::None);
  environment.setTexture(PhRef<PhTextureResource>(picture(kBlue)));
  floor({}, kFirst, 4.0f);

  PhImage image = draw();
  EXPECT_GT(image.getPixel(4, 4).b, 0.5f);
  const float lit = image.getPixel(kSize / 2, kSize / 2).b;
  EXPECT_GT(lit, 0.1f);

  camera->setCullingMask(kFirst);
  image = draw();
  EXPECT_LOOKS(image, 4, 4, kBlack);
  EXPECT_NEAR(image.getPixel(kSize / 2, kSize / 2).b, lit, 0.02f)
      << "it lights all the same";
}

TEST_F(PhLayerMaskRender, FogIsShownWithTheLayersOfItsNode) {
  plate({}, kRed, kFirst);
  auto &fog = give<PhFogComponent3d>(add("Fog", {}, kSecond));
  fog.setDensity(1.0f);
  fog.setFalloff(0.0f);
  fog.setColor(kGreen);
  EXPECT_GT(draw().getPixel(kSize / 2, kSize / 2).g, 0.3f);
  camera->setCullingMask(kFirst);
  EXPECT_LOOKS(draw(), kSize / 2, kSize / 2, kRed);
}

TEST_F(PhLayerMaskRender, WhatACameraHidesDarkensNoCorners) {
  sun(kWhite, 0);
  scene.setAmbientLight(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  // One that the ambient light falls on.
  const auto material = std::make_shared<PhLitMaterial3dResource>();
  material->setSpecular(0.0f);
  show(add("Floor", {}, kFirst),
       PhPrimitiveMesh3d::makePlaneGeometry(20.0f, 20.0f), material);
  // Low, or from right above its top hides the corners.
  auto *wall = add("Wall", {0.0f, 0.25f, 0.0f}, kSecond);
  show(wall, PhPrimitiveMesh3d::makeBoxGeometry(2.0f, 0.5f, 2.0f), material);
  auto &corners = give<PhAmbientOcclusionComponent3d>(add("Corners", {}));
  corners.setRadius(1.0f);
  corners.setIntensity(1.0f);
  corners.setDirectLight(1.0f);
  const PhImage all = draw();
  camera->setCullingMask(kFirst);
  const PhImage hidden = draw();
  wall->setActive(false);
  const PhImage gone = draw();
  EXPECT_GT(gone.getPixel(4, 4).r, 0.3f);
  EXPECT_GT(differing(all, gone), 100);
  EXPECT_EQ(differing(hidden, gone), 0);
}

// A mirror on the floor, under a red plate that is all it can show.
TEST_F(PhLayerMaskRender, AMirrorSeesAndReachesByLayers) {
  auto *ball = add("Ball", {}, kFirst);
  auto metal = std::make_shared<PhPbrMaterial3dResource>();
  metal->setBaseColor(kWhite);
  metal->setBaseMetalness(1.0f);
  metal->setSpecularRoughness(0.0f);
  show(ball, PhPrimitiveMesh3d::makePlaneGeometry(4.0f, 4.0f), metal);
  // Behind the camera, facing down.
  auto *over = plate({0.0f, 14.0f, 0.0f}, kRed, kSecond, 60.0f);
  over->setEulerAngles({180.0f, 0.0f, 0.0f});
  auto &probe =
      give<PhReflectionProbeComponent3d>(add("Probe", {0.0f, 1.0f, 0.0f}));
  probe.setFaceSize(64);
  probe.setSize({10.0f, 10.0f, 10.0f});

  const auto red = [&] { return draw().getPixel(kSize / 2, kSize / 2).r; };
  EXPECT_GT(red(), 0.5f);
  probe.setCullingMask(kFirst | kThird);
  EXPECT_LT(red(), 0.1f);
  probe.setCullingMask(0xffffffffu);
  EXPECT_GT(red(), 0.5f);
  probe.setAffects(kSecond);
  EXPECT_LT(red(), 0.1f);
}

TEST_F(PhLayerMaskRender, APanoramicCameraShowsWhatIsInItsMask) {
  plate({0.0f, -2.0f, 0.0f}, kRed, kFirst, 60.0f);
  auto *node = add("All round", {});
  auto &around = give<PhPanoramicCameraComponent3d>(node);
  around.setFaceSize(64);
  const auto below = [&] {
    scene.load();
    EXPECT_TRUE(renderer.render(scene, around));
    const PhImage *image = renderer.image();
    return image ? image->getPixel(image->width() / 2, image->height() - 4).r
                 : -1.0f;
  };
  EXPECT_GT(below(), 0.9f);
  around.setCullingMask(kSecond);
  EXPECT_NEAR(below(), 0.0f, 0.02f);
}

} // namespace
