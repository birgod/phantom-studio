#include <PhEngine.hpp>
#include <core/PhGaussianSplats.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhGaussianSplatResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhEnvironmentComponent3d.hpp>
#include <scene/3d/components/PhFogComponent3d.hpp>
#include <scene/3d/components/PhGaussianSplatRendererComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhPanoramicCameraComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <numbers>
#include <string>
#include <utility>

#include <gtest/gtest.h>

// Fog: what it hides at a distance and a height is written out here, and the
// ways it gets into a picture -- over the opaque part, and by whatever blends
// -- have to agree on it.
namespace {

constexpr int kSize = 128;
using AntiAliasing = PhCameraComponent3d::AntiAliasing;

class PhFogRender : public ::testing::Test {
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

bool PhFogRender::_engineReady = false;

float toLight(float signal) { return std::pow(signal, 2.2f); }
float toSignal(float light) {
  return std::pow(std::max(light, 0.0f), 1 / 2.2f);
}

// A camera a metre and a half up, looking along +Z.
struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  PhNode3d *eye = nullptr;
  PhNode3d *fogNode = nullptr;
  std::shared_ptr<PhFogComponent3d> fog;

  Stage() {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    eye = add("Camera");
    eye->transform().setPosition({0.0f, 1.5f, 0.0f});
    eye->transform().lookAt(PhVector3f(0.0f, 1.5f, 1.0f));
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({kSize, kSize});
    camera->setPerspective(60.0f, 0.1f, 200.0f);
    camera->setAntiAliasing(AntiAliasing::None);
    scene.setRuntimeCamera(camera.get());
    scene.load();
  }

  PhNode3d *add(const std::string &name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }

  PhFogComponent3d &addFog(float density) {
    fogNode = add("Fog");
    fog = std::make_shared<PhFogComponent3d>();
    fog->setDensity(density);
    fog->setFalloff(0.0f);
    fog->setColor(PhColor(0.6f, 0.7f, 0.8f, 1.0f));
    fogNode->addComponent(fog);
    return *fog;
  }

  PhNode3d *show(std::shared_ptr<PhMesh3dResource> mesh,
                 std::shared_ptr<PhMaterial3dResource> material) {
    auto *node = add("Mesh");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    node->addComponent(renderer);
    return node;
  }

  // Its face is `metres` ahead, and fills the picture.
  PhNode3d *wall(float metres, std::shared_ptr<PhMaterial3dResource> material) {
    auto *node = show(std::make_shared<PhMesh3dResource>(
                          PhPrimitiveMesh3d::makeBoxGeometry(200, 200, 1)),
                      std::move(material));
    node->transform().setPosition({0.0f, 1.5f, metres + 0.5f});
    return node;
  }

  PhImage render() {
    scene.advanceContent(1.0 / 60.0);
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

  // The line through a pixel's middle.
  PhVector3f way(int x, int y) const {
    const float edge = std::tan(30.0f * std::numbers::pi_v<float> / 180.0f);
    const Eigen::Vector3f right = eye->worldMatrix().toEigen().col(0).head<3>();
    const Eigen::Vector3f up = eye->worldMatrix().toEigen().col(1).head<3>();
    const PhVector3f ahead = eye->transform().forward();
    return PhVector3f((ahead.toEigen() +
                       right * (edge * ((x + 0.5f) / kSize * 2 - 1)) -
                       up * (edge * ((y + 0.5f) / kSize * 2 - 1)))
                          .normalized());
  }
};

std::shared_ptr<PhUnlitMaterial3dResource> unlit(float grey) {
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(PhColor(grey, grey, grey, 1.0f));
  return material;
}

// How much is hidden `far` metres from `from`, added up in small steps.
float cover(const PhFogComponent3d &fog, float top, PhVector3f from,
            PhVector3f way, float far) {
  constexpr int kSteps = 4000;
  double sum = 0.0;
  const double stride = (far - fog.startDistance()) / kSteps;
  for (int i = 0; stride > 0.0 && i < kSteps; ++i) {
    const double y =
        from.y() + way.y() * (fog.startDistance() + (i + 0.5) * stride);
    sum += std::exp(-fog.falloff() * std::max(y - top, 0.0)) * stride;
  }
  return static_cast<float>(1.0 - std::exp(-fog.density() * sum));
}

void expectPixel(const PhImage &image, int x, int y, const PhColor &light,
                 float tolerance, const std::string &what) {
  const PhColor seen = image.getPixel(x, y);
  EXPECT_NEAR(seen.r, toSignal(light.r), tolerance) << what << " red";
  EXPECT_NEAR(seen.g, toSignal(light.g), tolerance) << what << " green";
  EXPECT_NEAR(seen.b, toSignal(light.b), tolerance) << what << " blue";
}

PhColor through(const PhFogComponent3d &fog, float surface, float hidden) {
  const auto mix = [&](float air) {
    return std::lerp(surface, toLight(air) * fog.brightness(), hidden);
  };
  return PhColor(mix(fog.color().r), mix(fog.color().g), mix(fog.color().b),
                 1.0f);
}

int worstDifference(const PhImage &a, const PhImage &b) {
  if (!a.isValid() || !b.isValid() || a.width() != b.width() ||
      a.height() != b.height())
    return 256;
  int worst = 0;
  for (size_t i = 0; i < size_t(a.width()) * a.height() * 4; ++i)
    worst = std::max(worst, std::abs(int(a.data()[i]) - int(b.data()[i])));
  return worst;
}

float brightness(const PhImage &image, int x, int y) {
  const PhColor c = image.getPixel(x, y);
  return toLight(c.r) + toLight(c.g) + toLight(c.b);
}

} // namespace

TEST_F(PhFogRender, HidesByHowFarItIs) {
  for (const float metres : {2.0f, 8.0f, 30.0f}) {
    for (const float start : {0.0f, 5.0f}) {
      Stage stage;
      auto &fog = stage.addFog(0.08f);
      fog.setStartDistance(start);
      stage.wall(metres, unlit(0.9f));
      const PhImage image = stage.render();
      ASSERT_TRUE(image.isValid());
      // The corner is further away than the middle.
      for (const auto &[x, y] : {std::pair{64, 64}, {2, 2}, {125, 90}}) {
        const PhVector3f way = stage.way(x, y);
        const float far = metres / way.z();
        const float hidden =
            1.0f - std::exp(-0.08f * std::max(far - start, 0.0f));
        expectPixel(image, x, y, through(fog, toLight(0.9f), hidden), 0.008f,
                    std::to_string(metres) + " m from " +
                        std::to_string(start) + " at " + std::to_string(x));
      }
    }
  }
}

// Past its end it hides no more, and never more than it may.
TEST_F(PhFogRender, EndsWhereAndHidesAsMuchAsItSays) {
  for (const auto &[end, most] : {std::pair{12.0f, 1.0f}, {0.0f, 0.6f}}) {
    for (const float metres : {6.0f, 60.0f}) {
      Stage stage;
      auto &fog = stage.addFog(0.08f);
      fog.setStartDistance(2.0f);
      fog.setEndDistance(end);
      fog.setMaxOpacity(most);
      stage.wall(metres, unlit(0.9f));
      const PhImage image = stage.render();
      ASSERT_TRUE(image.isValid());
      const float far = end > 0.0f ? std::min(metres, end) : metres;
      const float hidden =
          std::min(1.0f - std::exp(-0.08f * (far - 2.0f)), most);
      expectPixel(image, 64, 64, through(fog, toLight(0.9f), hidden), 0.01f,
                  std::to_string(metres) + " m, to " + std::to_string(end));
    }
  }
}

// Its light is the surroundings': what is far goes over into the sky behind it,
// whichever way the sky is turned.
TEST_F(PhFogRender, HasTheColourOfTheSkyBehindIt) {
  Stage stage;
  auto &fog = stage.addFog(1.0f);
  PhNode3d *const wall = stage.wall(50.0f, unlit(0.1f));
  // Warm on one side and blue on the other, going over between.
  auto sky = std::make_shared<PhImage>(PhImage(64, 32, PhPixelFormat::RGBA8));
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 64; ++x) {
      const float warm = 0.5f + 0.5f * std::cos((x + 0.5f) / 32.0f *
                                                std::numbers::pi_v<float>);
      sky->setPixel(x, y,
                    PhColor(toSignal(0.1f + 0.5f * warm), toSignal(0.3f),
                            toSignal(0.6f - 0.5f * warm), 1.0f));
    }
  auto picture = std::make_shared<PhImageTextureResource>();
  picture->setImage(sky);
  picture->prepareGpuResources();
  auto environment = std::make_shared<PhEnvironmentComponent3d>();
  environment->setTexture(PhRef<PhTextureResource>(picture));
  environment->setToneMapping(PhToneMapping::None);
  stage.add("Sky")->addComponent(environment);

  const PhImage own = stage.render();
  ASSERT_TRUE(own.isValid());
  EXPECT_NEAR(own.getPixel(64, 64).b, 0.8f, 0.01f) << "its colour, unasked";

  fog.setEnvironment(1.0f);
  const auto at = [&](float degrees) {
    environment->setRotation(degrees);
    const PhColor seen = stage.render().getPixel(64, 64);
    return PhColor(toLight(seen.r), toLight(seen.g), toLight(seen.b));
  };
  const PhColor one = at(0.0f), other = at(180.0f), aside = at(90.0f);
  EXPECT_NEAR(one.g, 0.3f, 0.02f);
  EXPECT_NEAR(other.g, 0.3f, 0.02f);
  // As blurred as light on a matt surface: two thirds of what the sky has.
  EXPECT_NEAR(std::abs(one.r - other.r), 0.5f * 2.0f / 3.0f, 0.09f);
  EXPECT_GT((one.r - other.r) * (other.b - one.b), 0.04f);
  EXPECT_NEAR(aside.r, 0.35f, 0.04f);
  // The same side of the sky is behind it, without the wall and the fog.
  wall->setActive(false);
  fog.setDensity(0.0f);
  const PhColor behind = at(0.0f);
  EXPECT_GT((behind.r - 0.35f) * (one.r - 0.35f), 0.0f);
}

TEST_F(PhFogRender, ThinsOutAboveItsHeight) {
  // Level, up and down; within it and from above.
  for (const float eyeHeight : {0.5f, 6.0f}) {
    for (const float rise : {0.0f, 0.4f, -0.3f}) {
      Stage stage;
      stage.eye->transform().setPosition({0.0f, eyeHeight, 0.0f});
      stage.eye->transform().lookAt(PhVector3f(0.0f, eyeHeight + rise, 1.0f));
      auto &fog = stage.addFog(0.15f);
      fog.setFalloff(0.5f);
      fog.setHeight(0.4f);
      // Its height is over its node's.
      stage.fogNode->transform().setPosition({3.0f, 0.8f, 0.0f});
      stage.wall(12.0f, unlit(0.2f));
      const PhImage image = stage.render();
      ASSERT_TRUE(image.isValid());
      for (const int y : {4, 40, 64, 100, 124}) {
        const PhVector3f way = stage.way(64, y);
        const float hidden = cover(fog, 1.2f, PhVector3f(0.0f, eyeHeight, 0.0f),
                                   way, 12.0f / way.z());
        expectPixel(image, 64, y, through(fog, toLight(0.2f), hidden), 0.008f,
                    "from " + std::to_string(eyeHeight) + " rising " +
                        std::to_string(rise) + " row " + std::to_string(y));
      }
    }
  }
}

TEST_F(PhFogRender, OneThatBlendsIsAsFarAwayAsOneThatCovers) {
  const auto seen = [](std::shared_ptr<PhSurfaceMaterial3dResource> material,
                       bool blends) {
    Stage stage;
    auto &fog = stage.addFog(0.1f);
    fog.setFalloff(0.3f);
    fog.setHeight(1.0f);
    auto *sun = stage.add("Sun");
    sun->transform().lookAt(PhVector3f(0.2f, -0.3f, 1.0f));
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Directional);
    sun->addComponent(light);
    material->setTransparent(blends);
    stage.wall(9.0f, std::move(material));
    return stage.render();
  };
  EXPECT_LE(worstDifference(seen(unlit(0.4f), false), seen(unlit(0.4f), true)),
            1);
  const auto pbr = [] {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(0.8f, 0.3f, 0.2f, 1.0f));
    return material;
  };
  EXPECT_LE(worstDifference(seen(pbr(), false), seen(pbr(), true)), 1);
}

TEST_F(PhFogRender, AParticleIsHiddenAsAWallIs) {
  for (const auto blend : {PhParticleBlend::Alpha, PhParticleBlend::Additive}) {
    Stage stage;
    auto &fog = stage.addFog(0.12f);
    auto asset = std::make_shared<PhParticleResource>();
    PhParticleSettings settings;
    settings.rate = 0.0f;
    settings.burst = 1;
    settings.lifetime = PhVector2f(100.0f, 100.0f);
    settings.shape = PhParticleShape::Point;
    settings.speed = PhVector2f(0.0f, 0.0f);
    // Small: its fog is worked out at its corners.
    settings.size = PhVector2f(1.5f, 1.5f);
    settings.color = PhColor(0.9f, 0.9f, 0.9f, 1.0f);
    settings.colorTo = settings.color;
    settings.colorOverLife = PhGradient();
    settings.blend = blend;
    asset->setSettings(settings);
    auto emitter = std::make_shared<PhParticleComponent3d>();
    emitter->setParticles(PhRef<PhParticleResource>(asset));
    auto *node = stage.add("Emitter");
    node->transform().setPosition({0.0f, 1.5f, 6.0f});
    node->addComponent(emitter);
    emitter->seek(0.5);
    const PhImage image = stage.render();
    ASSERT_TRUE(image.isValid());
    const float hidden = 1.0f - std::exp(-0.12f * 6.0f);
    // The sky behind is all fog: one that covers it stands before that, and
    // one that adds only adds what gets through.
    PhColor light = through(fog, toLight(0.9f), hidden);
    if (blend == PhParticleBlend::Additive) {
      const float own = toLight(0.9f) * (1.0f - hidden);
      light = PhColor(toLight(0.6f) + own, toLight(0.7f) + own,
                      toLight(0.8f) + own, 1.0f);
    }
    expectPixel(image, 64, 64, light, 0.01f,
                blend == PhParticleBlend::Alpha ? "covering" : "adding");
  }
}

TEST_F(PhFogRender, ASplatIsHiddenAsAWallIs) {
  Stage stage;
  auto &fog = stage.addFog(0.12f);
  PhGaussianSplats splats;
  PhGaussianSplat splat;
  splat.position = PhVector3f(0.0f, 0.0f, 0.0f);
  splat.scale = PhVector3f(1.0f, 1.0f, 0.01f);
  splat.color = PhColor(0.9f, 0.9f, 0.9f, 1.0f);
  splats.splats.push_back(splat);
  auto resource = std::make_shared<PhGaussianSplatResource>();
  resource->setSplats(std::move(splats));
  auto renderer = std::make_shared<PhGaussianSplatRendererComponent3d>();
  renderer->setSplats(PhRef<PhGaussianSplatResource>(resource));
  auto *node = stage.add("Splats");
  // Off the origin: how far away it is is measured in the world.
  node->transform().setPosition({0.0f, 1.5f, 6.0f});
  node->addComponent(renderer);
  renderer->loadNode();
  renderer->updateNodeContent();
  renderer->lateUpdateContent();
  const PhImage image = stage.render();
  renderer->unloadNode();
  ASSERT_TRUE(image.isValid());
  expectPixel(image, 64, 64,
              through(fog, toLight(0.9f), 1.0f - std::exp(-0.12f * 6.0f)),
              0.015f, "splat");
}

TEST_F(PhFogRender, CoversTheBackgroundAsMuchAsItSays) {
  Stage stage;
  stage.scene.setClearColor(PhColor(0.2f, 0.1f, 0.1f, 1.0f));
  const PhImage clear = stage.render();
  auto &fog = stage.addFog(0.05f);
  fog.setSky(0.0f);
  EXPECT_EQ(worstDifference(clear, stage.render()), 0);
  fog.setSky(1.0f);
  expectPixel(stage.render(), 64, 64, through(fog, 0.0f, 1.0f), 0.008f, "all");
  fog.setSky(0.5f);
  const float half = stage.render().getPixel(64, 64).b;
  EXPECT_GT(half, clear.getPixel(64, 64).b + 0.05f);
  EXPECT_LT(half, 0.75f);
}

TEST_F(PhFogRender, NoneLeavesThePictureAsItWas) {
  Stage stage;
  stage.wall(9.0f, unlit(0.4f));
  auto glass = unlit(0.8f);
  glass->setBaseColor(PhColor(0.2f, 0.8f, 0.4f, 0.5f));
  glass->setTransparent(true);
  stage.wall(4.0f, glass);
  const PhImage before = stage.render();
  auto &fog = stage.addFog(0.0f);
  EXPECT_EQ(worstDifference(before, stage.render()), 0);
  fog.setDensity(0.1f);
  EXPECT_GT(worstDifference(before, stage.render()), 20);
  fog.setEnabled(false);
  EXPECT_EQ(worstDifference(before, stage.render()), 0);
}

TEST_F(PhFogRender, IsTheSameBySeveralSamplesAPixel) {
  Stage stage;
  auto &fog = stage.addFog(0.1f);
  fog.setFalloff(0.3f);
  stage.wall(9.0f, unlit(0.4f));
  const PhImage one = stage.render();
  stage.camera->setAntiAliasing(AntiAliasing::MSAA4x);
  EXPECT_LE(worstDifference(one, stage.render()), 1);
}

// A panorama's faces are parts of one target: were a face's fog worked out
// for another's lines, a ball around the camera would show it.
TEST_F(PhFogRender, IsEvenAllAroundAPanorama) {
  Stage stage;
  auto &fog = stage.addFog(0.1f);
  auto inside = unlit(0.9f);
  inside->setDoubleSided(true);
  stage
      .show(std::make_shared<PhMesh3dResource>(
                PhPrimitiveMesh3d::makeSphereGeometry(10.0f, 64, 48)),
            inside)
      ->transform()
      .setPosition({0.0f, 1.5f, 0.0f});
  auto target = std::make_shared<PhRenderTextureResource>();
  target->setSize(256, 128);
  auto around = std::make_shared<PhPanoramicCameraComponent3d>();
  around->setFaceSize(128);
  around->setTargetTexture(PhRef<PhRenderTextureResource>(target));
  auto *node = stage.add("Panorama");
  node->transform().setPosition({0.0f, 1.5f, 0.0f});
  node->addComponent(around);
  ASSERT_TRUE(stage.render().isValid());
  const auto image = target->acquireImage();
  ASSERT_TRUE(image && image->isValid());
  float least = 1.0f, most = 0.0f;
  for (int y = 0; y < image->height(); ++y)
    for (int x = 0; x < image->width(); ++x) {
      const float seen = image->getPixel(x, y).r;
      least = std::min(least, seen);
      most = std::max(most, seen);
    }
  EXPECT_LT(most - least, 0.012f);
  // It is hidden at all.
  const PhColor middle = image->getPixel(128, 64);
  EXPECT_GT(middle.b, middle.r + 0.05f);
}

// A lamp shining across the picture, with a plate in the way of its lower
// half.
TEST_F(PhFogRender, ALampShowsInItWithTheShadowsOfWhatIsInTheWay) {
  for (const auto samples : {AntiAliasing::None, AntiAliasing::MSAA4x}) {
    Stage stage;
    stage.camera->setAntiAliasing(samples);
    auto &fog = stage.addFog(0.02f);
    fog.setColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto *lamp = stage.add("Lamp");
    lamp->transform().setPosition({-6.0f, 1.5f, 6.0f});
    lamp->transform().lookAt(PhVector3f(0.0f, 1.5f, 6.0f));
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Spot);
    light->setIntensity(60.0f);
    light->setRange(20.0f);
    light->setSpotAngle(20.0f);
    light->setCastShadows(true);
    lamp->addComponent(light);
    stage
        .show(std::make_shared<PhMesh3dResource>(
                  PhPrimitiveMesh3d::makeBoxGeometry(0.1f, 2.0f, 4.0f)),
              unlit(0.0f))
        ->transform()
        .setPosition({-3.0f, 0.5f, 6.0f});

    const PhImage none = stage.render();
    EXPECT_LT(brightness(none, 80, 56), 0.001f);
    fog.setShafts(1.0f);
    const PhImage image = stage.render();
    ASSERT_TRUE(image.isValid());
    const float lit = brightness(image, 80, 56);
    EXPECT_GT(lit, 0.01f) << "above the plate's edge";
    EXPECT_LT(brightness(image, 80, 72), lit * 0.1f) << "in its shadow";
    EXPECT_LT(brightness(image, 80, 8), lit * 0.1f) << "outside the cone";
    // Before a wall the light is gathered only up to it.
    stage.wall(3.0f, unlit(0.0f));
    EXPECT_LT(brightness(stage.render(), 80, 56), lit * 0.1f);
    // One without shadows is not looked for.
    light->setCastShadows(false);
    EXPECT_LT(brightness(stage.render(), 80, 56), 0.001f);
  }
}
