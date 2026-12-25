#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhShadowCatcherMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhFogComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// Lights with a size: the shader has their light in closed form, and here it is
// added up from many small pieces of them.
namespace {

constexpr int kSize = 128;
constexpr float kPi = std::numbers::pi_v<float>;
using Type = PhLightComponent3d::LightType;

class PhAreaLightRender : public ::testing::Test {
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

bool PhAreaLightRender::_engineReady = false;

float toLight(float signal) { return std::pow(signal, 2.2f); }

// White, and matt but for what every surface mirrors at a low angle.
std::shared_ptr<PhPbrMaterial3dResource> matt() {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  material->setBaseMetalness(0.0f);
  material->setSpecularRoughness(1.0f);
  material->setSpecularWeight(0.0f);
  return material;
}

// A floor at y = 0, seen from straight above.
struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhLightComponent3d> light;
  PhNode3d *eye = nullptr;
  PhNode3d *lamp = nullptr;

  explicit Stage(Type type, std::shared_ptr<PhMaterial3dResource> floor) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    eye = add("Camera");
    eye->transform().setPosition({0.0f, 6.0f, 0.0f});
    eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.001f));
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({kSize, kSize});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    scene.setRuntimeCamera(camera.get());
    show(PhPrimitiveMesh3d::makePlaneGeometry(40.0f, 40.0f), std::move(floor));

    lamp = add("Lamp");
    light = std::make_shared<PhLightComponent3d>();
    light->setLightType(type);
    light->setRange(1000.0f);
    lamp->addComponent(light);
  }

  PhNode3d *add(const std::string &name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }

  PhNode3d *show(std::shared_ptr<PhMesh3d> mesh,
                 std::shared_ptr<PhMaterial3dResource> material) {
    auto *node = add("Mesh");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(
        std::make_shared<PhMesh3dResource>(std::move(mesh))));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    node->addComponent(renderer);
    return node;
  }

  void aim(const PhVector3f &from, const PhVector3f &at) {
    lamp->transform().setPosition(from);
    lamp->transform().lookAt(at);
  }

  // What each pixel sends, or how much it covers; nothing where there is no
  // GPU.
  std::function<float(int, int)> render(bool cover = false) {
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(scene.clearColor());
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(scene) || !renderer.image())
      return {};
    auto light = std::make_shared<std::vector<float>>();
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x) {
        const PhColor pixel = renderer.image()->getPixel(x, y);
        light->push_back(cover ? pixel.a : toLight(pixel.g));
      }
    return [light](int x, int y) { return (*light)[y * kSize + x]; };
  }

  // Where on the floor a pixel's middle is.
  PhVector3f floorAt(int x, int y) const {
    const float edge = std::tan(kPi / 6.0f);
    const PhMatrix4f world = eye->worldMatrix();
    const auto axis = [&](int c) {
      return PhVector3f(world(0, c), world(1, c), world(2, c));
    };
    const PhVector3f way = PhVector3f(eye->transform().forward()) +
                           axis(0) * (edge * ((x + 0.5f) / kSize * 2 - 1)) -
                           axis(1) * (edge * ((y + 0.5f) / kSize * 2 - 1));
    const PhVector3f from = axis(3);
    return from + way * (-from.y() / way.y());
  }

  // What a matt, white floor sends from `at`, the light added up piece by
  // piece, of which `reaches` says whether the floor sees it.
  // `shows` how much of the light a place on it has, 1 at its sides.
  float sent(const PhVector3f &at,
             const std::function<bool(const PhVector3f &)> &reaches = {},
             const std::function<float(float, float)> &shows = {}) const {
    PhLightRenderData data;
    if (!light->getLightData(data))
      return 0.0f;
    constexpr int kPieces = 200;
    double sum = 0.0;
    int count = 0;
    for (int i = 0; i < kPieces * kPieces; ++i) {
      const float u = (i % kPieces + 0.5f) / kPieces * 2 - 1;
      const float v = (i / kPieces + 0.5f) / kPieces * 2 - 1;
      if (data.kind == PhLightKind::Disk && u * u + v * v > 1.0f)
        continue;
      ++count;
      const PhVector3f place =
          data.position + data.halfAcross * u + data.halfUp * v;
      const PhVector3f to = place - at;
      const float far = to.norm();
      const float leaves = -to.dot(data.direction) / far;
      if (to.y() <= 0.0f || (leaves <= 0.0f && !data.twoSided) ||
          (reaches && !reaches(place)))
        continue;
      sum += to.y() / far * std::abs(leaves) / (far * far) *
             (shows ? shows(u, v) : 1.0f);
    }
    return static_cast<float>(sum / count) * data.intensity / kPi;
  }
};

constexpr std::pair<int, int> kPlaces[] = {{64, 64},  {20, 64}, {64, 110},
                                           {100, 30}, {5, 120}, {80, 70}};

} // namespace

TEST_F(PhAreaLightRender, FallsAsAllItsPiecesTogetherDo) {
  struct Pose {
    std::string name;
    PhVector3f from;
    PhVector3f at;
  };
  const Pose poses[] = {
      {"above", {0.5f, 3.0f, 0.0f}, {0.5f, 0.0f, 0.001f}},
      {"leaning", {-3.0f, 2.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
      // Standing on the floor with its lower half beneath it.
      {"half sunk", {-3.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}},
  };
  for (const Type type : {Type::Rectangle, Type::Disk})
    for (const Pose &pose : poses) {
      Stage stage(type, matt());
      stage.aim(pose.from, pose.at);
      // The node's scale is the light's.
      stage.lamp->transform().setScale(PhVector3f(2.0f, 1.0f, 1.0f));
      stage.light->setAreaWidth(1.5f);
      stage.light->setAreaHeight(1.6f);
      stage.light->setIntensity(8.0f);
      const auto seen = stage.render();
      if (!seen)
        GTEST_SKIP() << "offscreen render unavailable";
      for (const auto &[x, y] : kPlaces) {
        const float sent = std::min(stage.sent(stage.floorAt(x, y)), 1.0f);
        EXPECT_NEAR(seen(x, y), sent, 0.012f + sent * 0.03f)
            << pose.name << (type == Type::Disk ? " disk" : " rectangle")
            << " at " << x << ", " << y;
      }
    }
}

// A picture's light, `shows` of it at a place as Stage::sent has it: seen from
// the front, where a light's right is left.
std::shared_ptr<PhImageTextureResource>
pictureOf(const std::function<float(float, float)> &shows) {
  constexpr int kPixels = 64;
  PhImage image(kPixels, kPixels, PhPixelFormat::RGBA8);
  for (int y = 0; y < kPixels; ++y)
    for (int x = 0; x < kPixels; ++x) {
      const float signal = std::pow(
          shows(1 - (x + 0.5f) / kPixels * 2, 1 - (y + 0.5f) / kPixels * 2),
          1.0f / 2.2f);
      image.setPixel(x, y, PhColor(signal, signal, signal, 1.0f));
    }
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(std::make_shared<PhImage>(std::move(image)));
  texture->prepareGpuResources();
  return texture;
}

// The colours of an LED wall fall on the floor each before its own part.
TEST_F(PhAreaLightRender, APictureFallsAsAllItsPiecesTogetherDo) {
  const std::function<float(float, float)> pictures[] = {
      [](float u, float) { return u < 0.0f ? 1.0f : 0.05f; },
      [](float, float v) { return v < 0.0f ? 1.0f : 0.05f; },
      [](float u, float v) { return u * u + v * v < 0.3f ? 1.0f : 0.1f; }};
  struct Pose {
    std::string name;
    PhVector3f from;
    PhVector3f at;
  };
  const Pose poses[] = {{"above", {0.5f, 2.0f, 0.0f}, {0.5f, 0.0f, 0.001f}},
                        {"wall", {-3.0f, 1.1f, 0.0f}, {0.0f, 1.1f, 0.0f}}};
  for (const Type type : {Type::Rectangle, Type::Disk})
    for (const Pose &pose : poses)
      for (size_t i = 0; i < std::size(pictures); ++i) {
        Stage stage(type, matt());
        stage.aim(pose.from, pose.at);
        stage.light->setAreaWidth(4.0f);
        stage.light->setAreaHeight(2.0f);
        stage.light->setIntensity(10.0f);
        stage.light->setTexture(
            PhRef<PhTextureResource>(pictureOf(pictures[i])));
        const auto seen = stage.render();
        if (!seen)
          GTEST_SKIP() << "offscreen render unavailable";
        for (const auto &[x, y] : kPlaces) {
          const PhVector3f at = stage.floorAt(x, y);
          const float sent = std::min(stage.sent(at, {}, pictures[i]), 1.0f);
          // It reads one blurred part of the picture for the whole.
          EXPECT_NEAR(seen(x, y), sent, 0.02f + sent * 0.2f)
              << pose.name << (type == Type::Disk ? " disk" : " rectangle")
              << " of picture " << i << " at " << x << ", " << y;
        }
      }
}

// A mirror shows the picture itself, the right way round.
TEST_F(PhAreaLightRender, APictureIsSharpInAMirror) {
  auto metal = std::make_shared<PhPbrMaterial3dResource>();
  metal->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  metal->setBaseMetalness(1.0f);
  metal->setSpecularRoughness(0.05f);
  Stage stage(Type::Rectangle, metal);
  stage.aim({0.0f, 6.0f, 0.0f}, {0.0f, 0.0f, 0.001f});
  stage.light->setAreaWidth(4.0f);
  stage.light->setAreaHeight(4.0f);
  stage.light->setIntensity(0.5f * 16.0f);
  // One quarter of it, towards the light's own right and up.
  stage.light->setTexture(PhRef<PhTextureResource>(pictureOf(
      [](float u, float v) { return u > 0.0f && v > 0.0f ? 1.0f : 0.0f; })));
  const auto seen = stage.render();
  if (!seen)
    GTEST_SKIP() << "offscreen render unavailable";
  PhLightRenderData data;
  ASSERT_TRUE(stage.light->getLightData(data));
  // Half as far out in the floor as the light is.
  int lit = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      const PhVector3f at = stage.floorAt(x, y) * 2.0f;
      const float u = at.dot(data.halfAcross) / 4.0f;
      const float v = at.dot(data.halfUp) / 4.0f;
      if (std::abs(u) < 0.2f || std::abs(v) < 0.2f || std::abs(u) > 0.8f ||
          std::abs(v) > 0.8f)
        continue;
      const bool isLit = u > 0.0f && v > 0.0f;
      lit += isLit;
      EXPECT_NEAR(seen(x, y), isLit ? 0.5f : 0.0f, 0.05f) << u << ", " << v;
    }
  EXPECT_GT(lit, 20);
}

// Only what has a surface shows a picture.
TEST_F(PhAreaLightRender, ALampWithoutASizeHasNoPicture) {
  Stage stage(Type::Point, matt());
  stage.aim({0.0f, 3.0f, 0.0f}, {0.0f, 0.0f, 0.001f});
  stage.light->setIntensity(6.0f);
  const auto plain = stage.render();
  if (!plain)
    GTEST_SKIP() << "offscreen render unavailable";
  stage.light->setTexture(
      PhRef<PhTextureResource>(pictureOf([](float, float) { return 0.0f; })));
  EXPECT_NEAR(stage.render()(64, 64), plain(64, 64), 0.004f);
}

// As bright as a lamp without a size from far away, however large it is.
TEST_F(PhAreaLightRender, AddsUpToItsIntensityFromAfar) {
  constexpr float kFar = 20.0f;
  Stage bulb(Type::Point, matt());
  bulb.aim({0.0f, kFar, 0.0f}, {0.0f, 0.0f, 0.001f});
  // What a point light has over the square of the distance.
  bulb.light->setIntensity(600.0f * (kFar * kFar + 1.0f) / (kFar * kFar));
  const auto like = bulb.render();
  if (!like)
    GTEST_SKIP() << "offscreen render unavailable";
  for (const Type type : {Type::Rectangle, Type::Disk})
    for (const float size : {0.1f, 1.0f, 2.0f}) {
      Stage stage(type, matt());
      stage.aim({0.0f, kFar, 0.0f}, {0.0f, 0.0f, 0.001f});
      stage.light->setIntensity(600.0f);
      stage.light->setAreaWidth(size);
      stage.light->setAreaHeight(size);
      EXPECT_NEAR(stage.render()(64, 64), like(64, 64), 0.015f) << size;
    }
}

TEST_F(PhAreaLightRender, ShinesFromItsBackOnlyWhenAsked) {
  Stage stage(Type::Rectangle, matt());
  stage.aim({0.0f, 2.0f, 0.0f}, {0.0f, 9.0f, 0.001f});
  // The camera is above it; it has nothing to show there itself.
  stage.light->setIntensity(6.0f);
  const auto away = stage.render();
  if (!away)
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LT(away(80, 70), 0.002f);
  stage.light->setTwoSided(true);
  const float sent = stage.sent(stage.floorAt(80, 70));
  ASSERT_GT(sent, 0.1f);
  EXPECT_NEAR(stage.render()(80, 70), sent, 0.02f + sent * 0.03f);
}

// A smooth floor shows the light itself: its shape, where a mirror has it.
TEST_F(PhAreaLightRender, IsMirroredInItsOwnShape) {
  for (const Type type : {Type::Rectangle, Type::Disk}) {
    auto metal = std::make_shared<PhPbrMaterial3dResource>();
    metal->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    metal->setBaseMetalness(1.0f);
    metal->setSpecularRoughness(0.08f);
    Stage stage(type, metal);
    // Level with the camera, which has it in the floor half as far off.
    stage.aim({0.0f, 6.0f, 0.0f}, {0.0f, 0.0f, 0.001f});
    stage.light->setAreaWidth(4.0f);
    stage.light->setAreaHeight(2.0f);
    const float area = 8.0f * (type == Type::Disk ? kPi / 4.0f : 1.0f);
    stage.light->setIntensity(0.5f * area);
    const auto seen = stage.render();
    if (!seen)
      GTEST_SKIP() << "offscreen render unavailable";
    // In the floor it is a metre out to the sides and half of one up.
    const float metre = kSize / 2 / (6.0f * std::tan(kPi / 6.0f));
    const auto at = [&](float across, float up) {
      return seen(static_cast<int>(64 + across * metre),
                  static_cast<int>(64 + up * metre));
    };
    EXPECT_NEAR(at(0.0f, 0.0f), 0.5f, 0.03f);
    EXPECT_NEAR(at(0.8f, 0.0f), 0.5f, 0.04f);
    EXPECT_NEAR(at(-0.8f, 0.0f), 0.5f, 0.04f);
    EXPECT_LT(at(1.25f, 0.0f), 0.05f);
    EXPECT_LT(at(0.0f, 0.75f), 0.05f);
    // A corner, which a disk does not have.
    if (type == Type::Disk)
      EXPECT_LT(at(0.85f, 0.42f), 0.12f);
    else
      EXPECT_GT(at(0.85f, 0.42f), 0.35f);
  }
}

// A rough one sends no more than there is, and as much as under a lamp without
// a size where the light looks small.
TEST_F(PhAreaLightRender, HighlightsGoOverIntoAPointLights) {
  for (const float roughness : {0.3f, 0.6f, 1.0f}) {
    const auto look = [&](Type type) {
      auto metal = std::make_shared<PhPbrMaterial3dResource>();
      metal->setBaseColor(PhColor(0.8f, 0.8f, 0.8f, 1.0f));
      metal->setBaseMetalness(1.0f);
      metal->setSpecularRoughness(roughness);
      metal->setCoatWeight(0.5f);
      metal->setCoatRoughness(0.4f);
      Stage stage(type, metal);
      stage.aim({6.0f, 18.0f, 0.0f}, {0.0f, 0.0f, 0.001f});
      stage.light->setAreaWidth(0.3f);
      stage.light->setAreaHeight(0.3f);
      stage.light->setIntensity(type == Type::Point ? 150.0f * 361.0f / 360.0f
                                                    : 150.0f);
      return stage.render();
    };
    const auto point = look(Type::Point);
    if (!point)
      GTEST_SKIP() << "offscreen render unavailable";
    const auto area = look(Type::Rectangle);
    for (const auto &[x, y] : {std::pair{64, 64}, {90, 64}, {40, 80}})
      EXPECT_NEAR(area(x, y), point(x, y), 0.01f + point(x, y) * 0.12f)
          << roughness << " at " << x << ", " << y;
  }
}

// The shadow's edge is as soft as the light is large.
TEST_F(PhAreaLightRender, ShadowsFadeAsMoreOfItIsSeen) {
  for (const Type type : {Type::Rectangle, Type::Disk})
    for (const float size : {0.2f, 2.0f}) {
      Stage stage(type, matt());
      // Aside, so the camera sees the floor beneath the plate.
      stage.eye->transform().setPosition({0.0f, 5.0f, 9.0f});
      stage.eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
      stage.aim({0.0f, 6.0f, 0.0f}, {0.0f, 0.0f, 0.001f});
      stage.light->setAreaWidth(size);
      stage.light->setAreaHeight(size);
      stage.light->setIntensity(60.0f);
      // The map begins at a share of it.
      stage.light->setRange(40.0f);
      stage.light->setCastShadows(true);
      stage.show(PhPrimitiveMesh3d::makeBoxGeometry(2.0f, 0.02f, 2.0f), matt())
          ->transform()
          .setPosition({0.0f, 3.0f, 0.0f});
      const auto seen = stage.render();
      if (!seen)
        GTEST_SKIP() << "offscreen render unavailable";
      double off = 0.0;
      int count = 0;
      for (int y = 70; y < 100; y += 3)
        for (int x = 24; x < 104; x += 2) {
          const PhVector3f at = stage.floorAt(x, y);
          const float all = stage.sent(at);
          const float some = stage.sent(at, [&](const PhVector3f &place) {
            const PhVector3f through =
                at + (place - at) * (3.0f / (place.y() - at.y()));
            return std::max(std::abs(through.x()), std::abs(through.z())) >
                   1.0f;
          });
          const double wrong = std::abs(seen(x, y) - some) / all;
          // Of a small one the edge is hardly wider than a pixel.
          if (size > 1.0f)
            EXPECT_LT(wrong, 0.3) << size << " at " << x << ", " << y;
          off += wrong;
          ++count;
        }
      EXPECT_LT(off / count, 0.03) << size;
    }
}

// Nothing in its way is nothing hidden, whichever way the floor lies to it.
TEST_F(PhAreaLightRender, ALitFloorDoesNotShadeItself) {
  for (const Type type : {Type::Rectangle, Type::Disk})
    for (const PhVector3f &from :
         {PhVector3f(0.0f, 4.0f, 0.0f), PhVector3f(-6.0f, 1.0f, 2.0f)}) {
      Stage stage(type, matt());
      stage.aim(from, {0.0f, 0.0f, 0.001f});
      stage.light->setAreaWidth(1.5f);
      stage.light->setAreaHeight(1.5f);
      stage.light->setRange(40.0f);
      stage.light->setIntensity(10.0f);
      const auto open = stage.render();
      if (!open)
        GTEST_SKIP() << "offscreen render unavailable";
      stage.light->setCastShadows(true);
      const auto shaded = stage.render();
      float worst = 0.0f;
      for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x)
          worst = std::max(worst, std::abs(open(x, y) - shaded(x, y)));
      EXPECT_LT(worst, 0.01f);
    }
}

TEST_F(PhAreaLightRender, LightsTheSimplerMaterialToo) {
  auto lit = std::make_shared<PhLitMaterial3dResource>();
  lit->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  lit->setSpecular(0.0f);
  Stage stage(Type::Rectangle, lit);
  stage.aim({0.0f, 3.0f, 0.0f}, {0.0f, 0.0f, 0.001f});
  stage.light->setAreaWidth(2.0f);
  stage.light->setIntensity(3.0f);
  const auto matted = stage.render();
  if (!matted)
    GTEST_SKIP() << "offscreen render unavailable";
  // It has no division by pi.
  const float sent = stage.sent(stage.floorAt(30, 64)) * kPi;
  EXPECT_NEAR(matted(30, 64), sent, 0.02f);
  // With a highlight along the light: where a mirror shows any of it.
  lit->setSpecular(1.0f);
  lit->setShininess(200.0f);
  stage.light->setIntensity(1.0f);
  const auto glossy = stage.render();
  const float metre = kSize / 2 / (6.0f * std::tan(kPi / 6.0f));
  const auto shine = [&](float across, float up) {
    const int x = static_cast<int>(64 + across * metre);
    const int y = static_cast<int>(64 + up * metre);
    return glossy(x, y) - matted(x, y) / 3.0f;
  };
  // A light half as high as the eye: two thirds of its half width.
  EXPECT_GT(shine(0.5f, 0.0f), 0.05f);
  EXPECT_LT(shine(0.0f, 1.4f), shine(0.5f, 0.0f) * 0.5f);
}

// On a stand-in for a real floor only the shadow is drawn.
TEST_F(PhAreaLightRender, ThrowsItsShadowOnACatcher) {
  Stage stage(Type::Disk,
              std::make_shared<PhShadowCatcherMaterial3dResource>());
  stage.eye->transform().setPosition({0.0f, 5.0f, 9.0f});
  stage.eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
  stage.aim({0.0f, 6.0f, 0.0f}, {0.0f, 0.0f, 0.001f});
  stage.light->setIntensity(60.0f);
  stage.light->setRange(40.0f);
  stage.light->setCastShadows(true);
  stage.show(PhPrimitiveMesh3d::makeBoxGeometry(2.0f, 0.02f, 2.0f), matt())
      ->transform()
      .setPosition({0.0f, 3.0f, 0.0f});
  const auto seen = stage.render(true);
  if (!seen)
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LT(seen(64, 110), 0.02f);
  EXPECT_GT(seen(64, 72), 0.6f);
  // Two metres out half of the light is hidden.
  int x = 64;
  while (x < kSize - 1 && std::abs(stage.floorAt(x, 72).x()) < 2.0f)
    ++x;
  const float edge = seen(x, 72);
  EXPECT_GT(edge, 0.02f);
  EXPECT_LT(edge, seen(64, 72) - 0.05f);
}

TEST_F(PhAreaLightRender, ShowsInFogOnTheSideItShinesTo) {
  Stage stage(Type::Disk, matt());
  auto *air = stage.add("Fog");
  auto fog = std::make_shared<PhFogComponent3d>();
  fog->setDensity(0.05f);
  fog->setFalloff(0.0f);
  fog->setColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  fog->setShafts(1.0f);
  air->addComponent(fog);
  // Across the picture, above a floor it barely reaches.
  stage.aim({0.0f, 3.0f, 0.0f}, {1.0f, 3.0f, 0.0f});
  stage.light->setRange(6.0f);
  stage.light->setIntensity(20.0f);
  stage.light->setCastShadows(true);
  const auto before = stage.render();
  if (!before)
    GTEST_SKIP() << "offscreen render unavailable";
  stage.light->setIntensity(0.0f);
  // Which side of the picture it shines to is the camera's to say.
  const bool right = stage.floorAt(100, 64).x() > 0.0f;
  const float ahead = before(right ? 80 : 48, 64);
  const float behind = before(right ? 48 : 80, 64);
  EXPECT_GT(ahead, 0.02f);
  EXPECT_LT(behind, ahead * 0.2f);
}
