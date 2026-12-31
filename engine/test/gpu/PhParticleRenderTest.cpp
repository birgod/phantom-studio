#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPointCloud.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhTransport.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhParticleSystem.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPointCloudResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhPanoramicCameraComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhParticleLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// Particles read back from the GPU they live on, and from the picture they
// make: which of them are alive is worked out on the CPU, and only the buffer
// tells whether the shader agrees.
namespace {

using Particle = PhParticleSystem::Particle;

constexpr int kSize = 128;

class PhParticleRender : public ::testing::Test {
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

bool PhParticleRender::_engineReady = false;

// Everything that moves them at once, so that agreeing is not by chance.
PhParticleSettings busy() {
  PhParticleSettings s;
  s.rate = 500.0f;
  s.burst = 40;
  s.lifetime = PhVector2f(0.4f, 1.0f);
  s.shape = PhParticleShape::Sphere;
  s.gravity = PhVector3f(0.0f, -9.81f, 0.0f);
  s.drag = 0.5f;
  s.wind = PhVector3f(1.0f, 0.0f, 0.0f);
  s.turbulence = 3.0f;
  s.vortex = 2.0f;
  s.attraction = 1.0f;
  return s;
}

void use(PhParticleSystem &system, const PhParticleSettings &settings) {
  system.setSettings(std::make_shared<const PhParticleSettings>(settings));
}

void runTo(PhParticleSystem &system, double seconds,
           const PhParticleSystem::Emitter &emitter) {
  system.moveTo(seconds, emitter);
  do
    ASSERT_TRUE(system.prepare());
  while (system.isBehind());
}

void play(PhParticleSystem &system, double seconds, double frame,
          const PhParticleSystem::Emitter &emitter) {
  for (int i = 1; i * frame < seconds; ++i)
    runTo(system, i * frame, emitter);
  runTo(system, seconds, emitter);
}

bool same(const std::vector<Particle> &a, const std::vector<Particle> &b) {
  return a.size() == b.size() &&
         (a.empty() ||
          std::memcmp(a.data(), b.data(), a.size() * sizeof(Particle)) == 0);
}

} // namespace

TEST_F(PhParticleRender, OneSeedIsTheSameParticlesAtAnyFrameRate) {
  PhParticleSystem::Emitter emitter;
  emitter.duration = 0.7;
  PhParticleSystem at60, at24, at144, other;
  for (auto *system : {&at60, &at24, &at144, &other})
    use(*system, busy());
  play(at60, 2.5, 1.0 / 60.0, emitter);
  play(at24, 2.5, 1.0 / 24.0, emitter);
  play(at144, 2.5, 1.0 / 144.0, emitter);
  const auto expected = at60.read();
  ASSERT_GT(expected.size(), 200u);
  EXPECT_TRUE(same(expected, at24.read()));
  EXPECT_TRUE(same(expected, at144.read()));

  emitter.seed = 1;
  play(other, 2.5, 1.0 / 60.0, emitter);
  EXPECT_FALSE(same(expected, other.read()));
}

TEST_F(PhParticleRender, AMomentSoughtIsTheMomentPlayedTo) {
  for (const bool loop : {true, false}) {
    PhParticleSystem::Emitter emitter;
    emitter.duration = 1.7;
    emitter.loop = loop;
    PhParticleSystem played, sought;
    use(played, busy());
    use(sought, busy());
    play(played, 2.1, 1.0 / 60.0, emitter);
    const auto expected = played.read();
    ASSERT_GT(expected.size(), 50u) << loop;
    runTo(sought, 2.1, emitter);
    EXPECT_TRUE(same(expected, sought.read())) << loop;
    // From later, and from a little before.
    runTo(sought, 9.0, emitter);
    runTo(sought, 2.1, emitter);
    EXPECT_TRUE(same(expected, sought.read())) << loop;
    runTo(sought, 1.9, emitter);
    runTo(sought, 2.1, emitter);
    EXPECT_TRUE(same(expected, sought.read())) << loop;
  }
}

TEST_F(PhParticleRender, AsManyAsTheRateSaysHoweverOftenTheRingGoesRound) {
  PhParticleSettings s;
  s.rate = 600.0f;
  s.lifetime = PhVector2f(0.5f, 0.5f);
  s.maxParticles = 340;
  PhParticleSystem system;
  use(system, s);
  const PhParticleSystem::Emitter emitter;
  // Some 6000 born into 340 places.
  play(system, 10.0, 1.0 / 60.0, emitter);
  const auto alive = system.read();
  EXPECT_NEAR(double(alive.size()), 300.0, 1.0);
  EXPECT_FALSE(system.isOverflowing());
  for (size_t i = 1; i < alive.size(); ++i) {
    EXPECT_EQ(alive[i].number, alive[i - 1].number + 1);
    EXPECT_LT(alive[i].age, alive[i - 1].age);
  }
}

TEST_F(PhParticleRender, TheyAreBornInBetweenTheSteps) {
  PhParticleSettings s;
  s.rate = 6000.0f; // a hundred a step
  s.lifetime = PhVector2f(1.0f, 1.0f);
  s.shape = PhParticleShape::Point;
  s.spread = 0.0f;
  s.speed = PhVector2f(6.0f, 6.0f);
  PhParticleSystem system;
  use(system, s);
  play(system, 0.5, 1.0 / 60.0, {});
  const auto alive = system.read();
  ASSERT_NEAR(double(alive.size()), 3000.0, 1.0);
  // An even stream: no bunch a step.
  for (size_t i = 1; i < alive.size(); ++i)
    ASSERT_NEAR(alive[i - 1].position[1] - alive[i].position[1], 0.001f, 2e-4f);
}

TEST_F(PhParticleRender, AFallIsAFall) {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = 10;
  s.lifetime = PhVector2f(5.0f, 5.0f);
  s.shape = PhParticleShape::Point;
  s.speed = PhVector2f(0.0f, 0.0f);
  s.gravity = PhVector3f(0.0f, -10.0f, 0.0f);
  PhParticleSystem system;
  use(system, s);
  PhParticleSystem::Emitter emitter;
  emitter.matrix(0, 3) = 3.0f;
  play(system, 1.0, 1.0 / 60.0, emitter);
  const auto alive = system.read();
  ASSERT_EQ(alive.size(), 10u);
  EXPECT_NEAR(alive[0].position[0], 3.0f, 1e-4f);
  // Steps of 1/60 fall half a step's worth further than 5 m.
  EXPECT_NEAR(alive[0].position[1], -5.083f, 1e-2f);
  EXPECT_NEAR(alive[0].velocity[1], -10.0f, 1e-3f);
}

TEST_F(PhParticleRender, MoreThanThereIsRoomForIsSaidAndTheOldestGo) {
  PhParticleSettings s;
  s.rate = 6000.0f;
  s.lifetime = PhVector2f(1.0f, 1.0f);
  s.maxParticles = 1000;
  PhParticleSystem system;
  use(system, s);
  play(system, 1.0, 1.0 / 60.0, {});
  EXPECT_TRUE(system.isOverflowing());
  const auto alive = system.read();
  ASSERT_EQ(alive.size(), 1000u);
  EXPECT_NEAR(double(alive.back().number), 5999.0, 1.0);

  // More at once than fit: the last of them.
  s.rate = 0.0f;
  s.burst = 5000;
  use(system, s);
  system.clear();
  runTo(system, 0.1, {});
  const auto burst = system.read();
  ASSERT_EQ(burst.size(), 1000u);
  EXPECT_EQ(burst.back().number, 4999u);
}

TEST_F(PhParticleRender, ARateThatChangesKeepsThoseAlive) {
  PhParticleSettings s;
  s.rate = 100.0f;
  s.lifetime = PhVector2f(2.0f, 2.0f);
  PhParticleSystem system;
  use(system, s);
  PhParticleSystem::Emitter emitter;
  play(system, 1.0, 1.0 / 60.0, emitter);
  EXPECT_NEAR(double(system.read().size()), 100.0, 1.0);
  emitter.rateScale = 0.0f;
  runTo(system, 1.5, emitter);
  EXPECT_NEAR(double(system.read().size()), 100.0, 1.0);
  emitter.rateScale = 3.0f;
  runTo(system, 1.8, emitter);
  EXPECT_NEAR(double(system.read().size()), 190.0, 1.0);
}

TEST_F(PhParticleRender, EveryShapeKeepsToItself) {
  for (const auto shape : {PhParticleShape::Point, PhParticleShape::Sphere,
                           PhParticleShape::Box, PhParticleShape::Cone,
                           PhParticleShape::Circle, PhParticleShape::Line}) {
    for (const bool surface : {false, true}) {
      PhParticleSettings s;
      s.rate = 0.0f;
      s.burst = 4000;
      s.lifetime = PhVector2f(5.0f, 5.0f);
      s.speed = PhVector2f(0.0f, 0.0f);
      s.shape = shape;
      s.shapeSize = PhVector3f(1.0f, 2.0f, 3.0f);
      s.surfaceOnly = surface;
      PhParticleSystem system;
      use(system, s);
      runTo(system, 0.05, {});
      const auto alive = system.read();
      ASSERT_EQ(alive.size(), 4000u);
      PhVector3f sum(0.0f, 0.0f, 0.0f);
      for (const Particle &p : alive) {
        const PhVector3f at(p.position[0], p.position[1], p.position[2]);
        sum = sum + at;
        const float radius = at.norm();
        switch (shape) {
        case PhParticleShape::Point:
          ASSERT_NEAR(radius, 0.0f, 1e-5f);
          break;
        case PhParticleShape::Sphere:
        case PhParticleShape::Cone:
        case PhParticleShape::Circle:
          ASSERT_LE(radius, 1.0f + 1e-4f);
          if (surface) {
            ASSERT_NEAR(radius, 1.0f, 1e-4f);
          }
          if (shape != PhParticleShape::Sphere) {
            ASSERT_NEAR(at.y(), 0.0f, 1e-5f);
          }
          break;
        case PhParticleShape::Box: {
          const float x = std::abs(at.x()) / 0.5f;
          const float y = std::abs(at.y()) / 1.0f;
          const float z = std::abs(at.z()) / 1.5f;
          const float most = std::max({x, y, z});
          ASSERT_LE(most, 1.0f + 1e-4f);
          if (surface) {
            ASSERT_NEAR(most, 1.0f, 1e-4f);
          }
          break;
        }
        case PhParticleShape::Line:
          ASSERT_LE(std::abs(at.x()), 0.5f + 1e-4f);
          ASSERT_NEAR(at.y() * at.y() + at.z() * at.z(), 0.0f, 1e-8f);
          break;
        }
      }
      // Spread evenly round the middle.
      EXPECT_LT(sum.norm() / 4000.0f, 0.08f) << int(shape) << surface;
    }
  }
}

namespace {

struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhParticleResource> asset;
  std::shared_ptr<PhParticleComponent3d> emitter;
  PhNode3d *node = nullptr;

  explicit Stage(const PhParticleSettings &settings) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto *eye =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({kSize, kSize});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
    node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Emitter"));
    node->transform().setPosition({0.0f, 0.0f, 5.0f});
    asset = std::make_shared<PhParticleResource>();
    asset->setSettings(settings);
    emitter = std::make_shared<PhParticleComponent3d>();
    emitter->setParticles(PhRef<PhParticleResource>(asset));
    node->addComponent(emitter);
    scene.load();
  }

  PhImage render() {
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
};

const uint8_t *pixel(const PhImage &image, int x, int y) {
  return image.data() + (size_t(y) * image.width() + x) * 4;
}

// One still particle at the emitter, two metres across.
PhParticleSettings still(const PhColor &color) {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = 1;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Point;
  s.speed = PhVector2f(0.0f, 0.0f);
  s.size = PhVector2f(2.0f, 2.0f);
  s.color = s.colorTo = color;
  s.colorOverLife = PhGradient();
  return s;
}

} // namespace

TEST_F(PhParticleRender, AreSeenWhereTheyAreInTheColourTheyWereGiven) {
  Stage stage(still(PhColor(1.0f, 0.5f, 0.0f, 1.0f)));
  stage.emitter->seek(0.5);
  stage.scene.advanceContent(100.0);
  const PhImage image = stage.render();
  ASSERT_EQ(image.width(), kSize);
  const uint8_t *middle = pixel(image, kSize / 2, kSize / 2);
  EXPECT_NEAR(middle[0], 255, 3);
  EXPECT_NEAR(middle[1], 128, 4);
  EXPECT_NEAR(middle[2], 0, 1);
  // A metre at five is about 22 of 128 pixels.
  EXPECT_GT(pixel(image, kSize / 2 + 15, kSize / 2)[0], 20);
  EXPECT_EQ(pixel(image, kSize / 2 + 26, kSize / 2)[0], 0);
  EXPECT_EQ(pixel(image, 2, 2)[0], 0);
}

TEST_F(PhParticleRender, ATextureStandsUprightInItsColours) {
  PhImage picture(2, 2, PhPixelFormat::RGBA8);
  const uint8_t colours[16] = {255, 0, 0,   255, 0,   255, 0, 255,
                               0,   0, 255, 255, 255, 255, 0, 255};
  std::memcpy(picture.data(), colours, sizeof(colours));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(std::make_shared<PhImage>(std::move(picture)));
  texture->prepareGpuResources();
  texture->setMinFilter(PhTextureFilter::Nearest);
  texture->setMagFilter(PhTextureFilter::Nearest);
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.blend = PhParticleBlend::Alpha;
  Stage stage(s);
  stage.asset->setTexture(PhRef<PhTextureResource>(texture));
  stage.emitter->seek(0.5);
  stage.scene.advanceContent(100.0);
  const PhImage image = stage.render();
  constexpr int kMiddle = kSize / 2;
  const auto expect = [&](int x, int y, int r, int g, int b) {
    const uint8_t *p = pixel(image, x, y);
    EXPECT_NEAR(p[0], r, 2) << x << "," << y;
    EXPECT_NEAR(p[1], g, 2) << x << "," << y;
    EXPECT_NEAR(p[2], b, 2) << x << "," << y;
  };
  expect(kMiddle - 10, kMiddle - 10, 255, 0, 0);
  expect(kMiddle + 10, kMiddle - 10, 0, 255, 0);
  expect(kMiddle - 10, kMiddle + 10, 0, 0, 255);
  expect(kMiddle + 10, kMiddle + 10, 255, 255, 0);
}

TEST_F(PhParticleRender, PlaysByItselfWhileTheSceneIsStopped) {
  PhParticleSettings s;
  s.rate = 100.0f;
  s.lifetime = PhVector2f(5.0f, 5.0f);
  Stage stage(s);
  stage.scene.advanceContent(50.0);
  EXPECT_EQ(stage.emitter->liveCount(), 0);
  EXPECT_FALSE(stage.emitter->hasLiveContent());
  stage.emitter->play();
  EXPECT_TRUE(stage.emitter->hasLiveContent());
  for (int i = 1; i <= 60; ++i)
    stage.scene.advanceContent(50.0 + i / 60.0);
  EXPECT_NEAR(stage.emitter->liveCount(), 100, 2);
  EXPECT_NEAR(stage.emitter->position(), 1.0, 1e-6);
  EXPECT_EQ(stage.emitter->status().severity, PhSeverity::Ok);

  stage.emitter->pause();
  stage.scene.advanceContent(60.0);
  EXPECT_NEAR(stage.emitter->position(), 1.0, 1e-6);
  EXPECT_NEAR(stage.emitter->liveCount(), 100, 2);

  // Held still, an edit is seen at once.
  s.rate = 200.0f;
  stage.asset->setSettings(s);
  stage.scene.advanceContent(60.1);
  EXPECT_NEAR(stage.emitter->liveCount(), 200, 2);

  stage.emitter->stop();
  stage.scene.advanceContent(60.2);
  EXPECT_EQ(stage.emitter->liveCount(), 0);
}

TEST_F(PhParticleRender, OneThatDoesNotLoopEndsWhenTheLastHasDied) {
  PhParticleSettings s;
  s.rate = 100.0f;
  s.lifetime = PhVector2f(0.5f, 0.5f);
  Stage stage(s);
  stage.emitter->setLoop(false);
  stage.emitter->setEmitDuration(1.0);
  stage.emitter->play();
  stage.scene.advanceContent(0.0);
  for (int i = 1; i <= 80; ++i)
    stage.scene.advanceContent(i / 60.0);
  EXPECT_TRUE(stage.emitter->isPlaying());
  EXPECT_GT(stage.emitter->liveCount(), 0);
  EXPECT_LT(stage.emitter->liveCount(), 40);
  for (int i = 81; i <= 100; ++i)
    stage.scene.advanceContent(i / 60.0);
  EXPECT_EQ(stage.emitter->transport()->playbackState(),
            PhPlaybackState::Ended);
  EXPECT_FALSE(stage.emitter->hasLiveContent());
  EXPECT_NEAR(stage.emitter->transport()->duration(), 1.5, 1e-9);
}

TEST_F(PhParticleRender, AMovingEmitterLeavesThemBehindOrTakesThemAlong) {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.size = PhVector2f(0.5f, 0.5f);
  for (const auto space : {PhParticleSpace::World, PhParticleSpace::Local}) {
    Stage stage(s);
    stage.emitter->setSpace(space);
    stage.emitter->play();
    for (int i = 0; i <= 6; ++i)
      stage.scene.advanceContent(i / 60.0);
    stage.node->transform().setPosition({1.0f, 0.0f, 5.0f});
    for (int i = 7; i <= 12; ++i)
      stage.scene.advanceContent(i / 60.0);
    const PhImage image = stage.render();
    // A metre to the right at five is 22 of 128 pixels.
    const int left = pixel(image, kSize / 2, kSize / 2)[0];
    const int moved = pixel(image, kSize / 2 + 22, kSize / 2)[0];
    const bool world = space == PhParticleSpace::World;
    EXPECT_GT(world ? left : moved, 200) << world;
    EXPECT_EQ(world ? moved : left, 0) << world;
  }
}

TEST_F(PhParticleRender, AreDrawnBySeveralSamplesAsByOne) {
  Stage stage(still(PhColor(1.0f, 0.5f, 0.0f, 1.0f)));
  auto target = std::make_shared<PhRenderTextureResource>();
  target->setSize(kSize, kSize);
  auto camera = std::make_shared<PhCameraComponent3d>();
  camera->setResolution({kSize, kSize});
  camera->setPerspective(60.0f, 0.1f, 100.0f);
  camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));
  auto *node =
      stage.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Second"));
  node->addComponent(camera);
  stage.emitter->seek(0.5);
  stage.scene.advanceContent(1.0);
  const auto middle = [&](PhCameraComponent3d::AntiAliasing antiAliasing) {
    camera->setAntiAliasing(antiAliasing);
    stage.render();
    const auto image = target->acquireImage();
    return image && image->isValid() ? image->getPixel(kSize / 2, kSize / 2)
                                     : PhColor(0.0f, 0.0f, 0.0f, 0.0f);
  };
  const PhColor one = middle(PhCameraComponent3d::AntiAliasing::None);
  const PhColor several = middle(PhCameraComponent3d::AntiAliasing::MSAA4x);
  EXPECT_GT(one.r, 0.8f);
  EXPECT_NEAR(several.r, one.r, 0.02f);
  EXPECT_NEAR(several.g, one.g, 0.02f);
}

namespace {

// An emitter in the middle of a canvas, a metre of it 16 pixels.
struct CanvasStage {
  PhSceneComposite scene;
  std::shared_ptr<PhCanvasLayerComponent> canvas;
  std::shared_ptr<PhParticleResource> asset;
  std::shared_ptr<PhParticleLayerComponent> emitter;
  PhLayer *canvasLayer = nullptr;
  PhLayer *layer = nullptr;
  double now = 100.0;

  explicit CanvasStage(const PhParticleSettings &settings,
                       PhSceneColorMode mode = PhSceneColorMode::Sdr) {
    scene.setColorMode(mode);
    canvasLayer =
        scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvasLayer->setSize({float(kSize), float(kSize)});
    canvas = std::make_shared<PhCanvasLayerComponent>();
    canvas->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvasLayer->addComponent(canvas);
    layer = canvasLayer->addChild(std::make_unique<PhLayer>("Emitter"));
    asset = std::make_shared<PhParticleResource>();
    asset->setSettings(settings);
    emitter = std::make_shared<PhParticleLayerComponent>();
    emitter->setParticles(PhRef<PhParticleResource>(asset));
    emitter->setPixelsPerUnit(16.0f);
    layer->addComponent(emitter);
    scene.load();
    scene.advanceContent(now);
  }

  // The canvas after `seconds` more, its values as the texture holds them.
  std::vector<PhColor> render(double seconds = 0.0) {
    scene.advanceContent(now += seconds);
    scene.beginRenderEpoch();
    int width = 0, height = 0;
    const auto texture = canvas->renderToTexture(width, height);
    auto &gpu = PhEngine::instance().getSubsystem<PhGpuServer>();
    auto commands = gpu.device()->acquireCommandBuffer();
    if (!texture || width != kSize || height != kSize || !commands)
      return {};
    std::vector<PhColor> pixels(size_t(kSize) * kSize);
    if (texture->format() == PhGpuTextureFormat::RGBA16F) {
      std::vector<Eigen::half> halves(pixels.size() * 4);
      if (!texture->download(*commands, halves.data()))
        return {};
      commands->submit(true);
      for (size_t i = 0; i < pixels.size(); ++i)
        pixels[i] = PhColor(float(halves[i * 4]), float(halves[i * 4 + 1]),
                            float(halves[i * 4 + 2]), float(halves[i * 4 + 3]));
    } else {
      std::vector<uint8_t> bytes(pixels.size() * 4);
      if (!phDownload8Bits(*commands, *texture, bytes.data()))
        return {};
      commands->submit(true);
      for (size_t i = 0; i < pixels.size(); ++i)
        pixels[i] =
            PhColor(bytes[i * 4] / 255.0f, bytes[i * 4 + 1] / 255.0f,
                    bytes[i * 4 + 2] / 255.0f, bytes[i * 4 + 3] / 255.0f);
    }
    return pixels;
  }
};

// So far from the middle, up and to the right.
PhColor at(const std::vector<PhColor> &pixels, int right, int up) {
  const int x = kSize / 2 + right, y = kSize / 2 - up;
  return pixels.empty() ? PhColor(-1.0f, -1.0f, -1.0f, -1.0f)
                        : pixels[size_t(y) * kSize + x];
}

float light(float signal) { return std::pow(signal, 2.2f); }

} // namespace

TEST_F(PhParticleRender, ACanvasShowsTheColourTheyWereGivenInEitherMode) {
  for (const auto blend : {PhParticleBlend::Alpha, PhParticleBlend::Additive}) {
    PhParticleSettings s = still(PhColor(1.0f, 0.5f, 0.0f, 1.0f));
    s.blend = blend;
    CanvasStage sdr(s), hdr(s, PhSceneColorMode::Hdr);
    for (auto *stage : {&sdr, &hdr})
      stage->emitter->seek(0.5);
    const auto signal = sdr.render(), linear = hdr.render();
    EXPECT_NEAR(at(signal, 0, 0).r, 1.0f, 0.02f);
    EXPECT_NEAR(at(signal, 0, 0).g, 0.5f, 0.02f);
    EXPECT_NEAR(at(signal, 0, 0).b, 0.0f, 0.01f);
    EXPECT_NEAR(at(linear, 0, 0).r, 1.0f, 0.02f);
    EXPECT_NEAR(at(linear, 0, 0).g, light(0.5f), 0.02f);
    // Two metres across are 32 pixels.
    for (const auto *pixels : {&signal, &linear}) {
      EXPECT_GT(at(*pixels, 11, 0).r, 0.05f);
      EXPECT_GT(at(*pixels, 0, -11).r, 0.05f);
      EXPECT_EQ(at(*pixels, 18, 0).r, 0.0f);
      EXPECT_EQ(at(*pixels, 0, 18).r, 0.0f);
    }
  }
}

TEST_F(PhParticleRender, BrighterThanWhiteIsLightOnlyAnHdrCanvasKeeps) {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 0.5f));
  s.brightness = 4.0f;
  s.blend = PhParticleBlend::Alpha;
  CanvasStage sdr(s), hdr(s, PhSceneColorMode::Hdr);
  for (auto *stage : {&sdr, &hdr})
    stage->emitter->seek(0.5);
  EXPECT_NEAR(at(sdr.render(), 0, 0).r, 0.5f, 0.02f);
  EXPECT_NEAR(at(hdr.render(), 0, 0).r, 2.0f, 0.05f);
}

TEST_F(PhParticleRender, ALayerFadesScalesAndTintsThem) {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.blend = PhParticleBlend::Alpha;
  CanvasStage stage(s);
  stage.emitter->setSpace(PhParticleSpace::Local);
  stage.emitter->seek(0.5);
  stage.layer->setOpacity(0.5f);
  stage.emitter->setTint(PhColor(1.0f, 0.0f, 1.0f, 1.0f));
  auto pixels = stage.render();
  EXPECT_NEAR(at(pixels, 0, 0).r, 0.5f, 0.02f);
  EXPECT_NEAR(at(pixels, 0, 0).g, 0.0f, 0.01f);
  EXPECT_EQ(at(pixels, 18, 0).r, 0.0f);
  // Twice as large with the layer, and not with the canvas, whose pixels it
  // is drawn in.
  stage.layer->setScale({2.0f, 2.0f});
  EXPECT_GT(at(stage.render(), 22, 0).r, 0.02f);
  EXPECT_EQ(at(stage.render(), 34, 0).r, 0.0f);
  stage.canvasLayer->setScale({0.25f, 0.25f});
  EXPECT_GT(at(stage.render(), 22, 0).r, 0.02f);
  EXPECT_EQ(at(stage.render(), 34, 0).r, 0.0f);
}

TEST_F(PhParticleRender, TheWorldOfALayerIsItsCanvas) {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.size = PhVector2f(0.5f, 0.5f);
  for (const auto space : {PhParticleSpace::World, PhParticleSpace::Local}) {
    CanvasStage stage(s);
    stage.emitter->setSpace(space);
    stage.emitter->play();
    stage.render();
    stage.render(0.1);
    stage.layer->setPosition({32.0f, 16.0f});
    // Where the canvas lies in the scene is nothing to what is on it.
    stage.canvasLayer->setPosition({300.0f, -200.0f});
    stage.canvasLayer->setRotation(30.0f);
    const auto pixels = stage.render(0.1);
    const bool world = space == PhParticleSpace::World;
    EXPECT_GT(world ? at(pixels, 0, 0).r : at(pixels, 32, 16).r, 0.8f) << world;
    EXPECT_EQ(world ? at(pixels, 32, 16).r : at(pixels, 0, 0).r, 0.0f) << world;
  }
}

TEST_F(PhParticleRender, OnACanvasTheyFallByMetresToo) {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.size = PhVector2f(0.5f, 0.5f);
  s.gravity = PhVector3f(0.0f, -4.0f, 0.0f);
  CanvasStage stage(s);
  stage.emitter->seek(1.0);
  // Two metres down in a second.
  EXPECT_GT(at(stage.render(), 0, -32).r, 0.8f);
}

TEST_F(PhParticleRender, NoTimePassesForALayerNobodySees) {
  PhParticleSettings s;
  s.rate = 100.0f;
  s.lifetime = PhVector2f(5.0f, 5.0f);
  CanvasStage stage(s);
  stage.emitter->play();
  stage.render(1.0);
  EXPECT_NEAR(stage.emitter->liveCount(), 100, 2);
  EXPECT_EQ(stage.emitter->status().severity, PhSeverity::Ok);
  stage.layer->setActive(false);
  stage.render(3.0);
  EXPECT_NEAR(stage.emitter->position(), 1.0, 1e-6);
  stage.layer->setActive(true);
  stage.render(0.0);
  stage.render(1.0);
  EXPECT_NEAR(stage.emitter->position(), 2.0, 1e-6);
  EXPECT_NEAR(stage.emitter->liveCount(), 200, 2);

  stage.emitter->onRewind();
  EXPECT_TRUE(stage.emitter->isPlaying());
  stage.render(0.5);
  EXPECT_NEAR(stage.emitter->liveCount(), 50, 2);
}

namespace {

// Many still particles, to see where they are born.
PhParticleSettings born(int count) {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.burst = s.maxParticles = count;
  s.spread = 0.0f;
  return s;
}

// Two triangles in the plane y = 0, facing up, the right one's area three
// times the left's: red on the left and green on the right.
std::shared_ptr<PhMesh3d> twoTriangles() {
  const PhVector3f up = PhVector3f::UnitY();
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), green(0.0f, 1.0f, 0.0f, 1.0f);
  const PhVector2f uv(0.0f, 0.0f);
  const PhMesh3d::Vertex vertices[] = {
      {{-1.0f, 0.0f, 0.0f}, up, red, uv},  {{-1.0f, 0.0f, 1.0f}, up, red, uv},
      {{0.0f, 0.0f, 0.0f}, up, red, uv},   {{0.0f, 0.0f, 0.0f}, up, green, uv},
      {{0.0f, 0.0f, 1.0f}, up, green, uv}, {{3.0f, 0.0f, 0.0f}, up, green, uv}};
  const uint32_t indices[] = {0, 1, 2, 3, 4, 5};
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(PhByteArray(reinterpret_cast<const uint8_t *>(vertices),
                                  sizeof(vertices)),
                      6);
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices), sizeof(indices)),
      6);
  return mesh;
}

// An Eigen::half is a number on ARM and its bits elsewhere: either way its bits
// are these.
float half(uint32_t bits) {
  return float(Eigen::numext::bit_cast<Eigen::half>(
      static_cast<uint16_t>(bits & 0xffff)));
}

std::shared_ptr<PhImageTextureResource> textureOf(PhImage image) {
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(std::make_shared<PhImage>(std::move(image)));
  texture->prepareGpuResources();
  texture->setMinFilter(PhTextureFilter::Nearest);
  texture->setMagFilter(PhTextureFilter::Nearest);
  return texture;
}

} // namespace

TEST_F(PhParticleRender, TheyAreBornAllOverAMeshAlongItsNormals) {
  PhParticleSettings s = born(4000);
  s.speed = PhVector2f(1.0f, 1.0f);
  Stage stage(s);
  auto *source =
      stage.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Mesh"));
  // On its side: up is the world's -x, its x the world's y.
  source->transform().setPosition({10.0f, 0.0f, 0.0f});
  source->transform().setRotation(
      PhQuaternionf(Eigen::Quaternionf(Eigen::AngleAxisf(
          std::numbers::pi_v<float> / 2.0f, Eigen::Vector3f::UnitZ()))));
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(
      std::make_shared<PhMesh3dResource>(twoTriangles())));
  source->addComponent(mesh);
  for (const auto space : {PhParticleSpace::World, PhParticleSpace::Local}) {
    stage.emitter->setSpace(space);
    stage.emitter->setSource(PhRef<PhNode3d>(source));
    stage.emitter->seek(0.5);
    stage.scene.updateContent();
    EXPECT_EQ(stage.emitter->status().severity, PhSeverity::Info)
        << stage.emitter->status().message;
    const PhVector3f shift = space == PhParticleSpace::World
                                 ? PhVector3f(0.0f, 0.0f, 0.0f)
                                 : PhVector3f(0.0f, 0.0f, 5.0f);
    const auto alive = stage.emitter->system().read();
    ASSERT_EQ(alive.size(), 4000u);
    int large = 0;
    for (const Particle &p : alive) {
      // Half a second along the normal, at a metre a second.
      ASSERT_NEAR(p.position[0] + shift.x(), 9.5f, 1e-3f);
      const float x = p.position[1], z = p.position[2] + shift.z();
      ASSERT_GE(z, -1e-4f);
      ASSERT_LE(z, x < 0.0f ? -x + 1e-4f : 1.0f - x / 3.0f + 1e-4f);
      ASSERT_NEAR(p.velocity[0], -1.0f, 1e-4f);
      large += x > 0.0f ? 1 : 0;
      ASSERT_NEAR(half(p.color[0]), x > 0.0f ? 0.0f : 1.0f, 1e-3f);
      ASSERT_NEAR(half(p.color[0] >> 16), x > 0.0f ? 1.0f : 0.0f, 1e-3f);
    }
    EXPECT_NEAR(large, 3000, 120);
  }
  stage.emitter->setSourceColor(false);
  stage.scene.updateContent();
  EXPECT_NEAR(half(stage.emitter->system().read().front().color[0] >> 16), 1.0f,
              1e-3f);
  EXPECT_NEAR(half(stage.emitter->system().read().front().color[0]), 1.0f,
              1e-3f);
}

TEST_F(PhParticleRender, TheyAreBornOnThePointsOfACloud) {
  Stage stage(born(3000));
  auto *source =
      stage.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Cloud"));
  source->transform().setPosition({0.0f, 7.0f, 0.0f});
  auto resource = std::make_shared<PhPointCloudResource>();
  auto cloud = std::make_shared<PhPointCloudRendererComponent3d>();
  cloud->setPointCloud(PhRef<PhPointCloudResource>(resource));
  source->addComponent(cloud);
  stage.emitter->setSource(PhRef<PhNode3d>(source));
  stage.emitter->seek(0.5);
  stage.scene.updateContent();
  // Nothing there yet, and nothing is made up.
  EXPECT_TRUE(stage.emitter->system().read().empty());
  EXPECT_EQ(stage.emitter->status().severity, PhSeverity::Warning);

  // Held still, they are there as soon as the points are.
  PhPointCloud points;
  points.setPoints(
      {{{1.0f, 0.0f, 0.0f}, PhColor(1.0f, 0.0f, 0.0f, 1.0f), 0.0f},
       {{2.0f, 0.0f, 0.0f}, PhColor(0.0f, 1.0f, 0.0f, 1.0f), 0.0f},
       {{3.0f, 0.0f, 0.0f}, PhColor(0.0f, 0.0f, 1.0f, 1.0f), 0.0f}});
  resource->setPointCloud(std::move(points));
  stage.scene.updateContent();
  const auto alive = stage.emitter->system().read();
  ASSERT_EQ(alive.size(), 3000u);
  int at[4] = {};
  for (const Particle &p : alive) {
    const int which = static_cast<int>(std::lround(p.position[0]));
    ASSERT_TRUE(which >= 1 && which <= 3);
    EXPECT_NEAR(p.position[1], 7.0f, 1e-4f);
    EXPECT_NEAR(half(p.color[1]), which == 3 ? 1.0f : 0.0f, 1e-3f);
    ++at[which];
  }
  for (int which = 1; which <= 3; ++which)
    EXPECT_NEAR(at[which], 1000, 120);
}

TEST_F(PhParticleRender, TheyAreBornWhereAPictureIsAndInItsColours) {
  // Clear, dark, bright and bright green.
  PhImage image(4, 1, PhPixelFormat::RGBA8);
  const uint8_t texels[16] = {255, 255, 255, 0,   64, 64,  64, 255,
                              255, 255, 255, 255, 0,  255, 0,  255};
  std::memcpy(image.data(), texels, sizeof(texels));
  Stage stage(born(4000));
  stage.emitter->setSourceTexture(
      PhRef<PhTextureResource>(textureOf(std::move(image))));
  stage.emitter->seek(0.5);
  const auto count = [&] {
    stage.scene.updateContent();
    std::array<int, 4> at{};
    for (const Particle &p : stage.emitter->system().read()) {
      // Four wide and one high, upright about the emitter.
      EXPECT_NEAR(p.position[1], 0.0f, 0.5f);
      EXPECT_NEAR(p.position[2], 5.0f, 1e-4f);
      const int column = std::clamp(int(p.position[0] + 2.0f), 0, 3);
      const float red = half(p.color[0]), green = half(p.color[0] >> 16);
      EXPECT_NEAR(red, column == 1 ? 0.25f : column == 2 ? 1.0f : 0.0f, 0.01f);
      EXPECT_NEAR(green, column == 1 ? 0.25f : 1.0f, 0.01f);
      ++at[size_t(column)];
    }
    return at;
  };
  auto at = count();
  EXPECT_EQ(at[0], 0);
  for (int column = 1; column < 4; ++column)
    EXPECT_NEAR(at[size_t(column)], 1333, 140);
  stage.emitter->setSourceArea(PhParticleSourceArea::Bright);
  at = count();
  EXPECT_EQ(at[0], 0);
  EXPECT_LT(at[1], 150);
  EXPECT_NEAR(float(at[3]) / float(at[2]), 0.715f, 0.08f);
}

TEST_F(PhParticleRender, ALayersPictureIsWhereTheyAreBorn) {
  for (const auto mode : {PhSceneColorMode::Sdr, PhSceneColorMode::Hdr})
    for (const bool shown : {true, false}) {
      PhParticleSettings s = born(3000);
      s.size = PhVector2f(0.25f, 0.25f);
      s.blend = PhParticleBlend::Alpha;
      CanvasStage stage(s, mode);
      auto *source =
          stage.canvasLayer->addChild(std::make_unique<PhLayer>("Source"));
      source->setSize({32.0f, 16.0f});
      source->setPosition({-30.0f, 20.0f});
      auto renderer = std::make_shared<PhRendererLayerComponent>();
      renderer->setTint(PhColor(1.0f, 0.5f, 0.0f, 1.0f));
      source->addComponent(renderer);
      source->setActive(shown);
      // The emitter is below it, and holds nothing of itself in the picture.
      stage.emitter->setSource(PhRef<PhLayer>(source));
      stage.emitter->seek(0.5);
      stage.render();
      const auto alive = stage.emitter->system().read();
      ASSERT_EQ(alive.size(), 3000u) << shown;
      for (const Particle &p : alive) {
        // 16 pixels a metre.
        ASSERT_NEAR(p.position[0] * 16.0f, -30.0f, 16.01f);
        ASSERT_NEAR(p.position[1] * 16.0f, 20.0f, 8.01f);
        ASSERT_NEAR(half(p.color[0] >> 16), 0.5f, 0.02f);
      }
      EXPECT_NEAR(at(stage.render(), -30, 20).r, 1.0f, 0.05f);
    }
}

TEST_F(PhParticleRender, ALayerMayGiveOffWhatItShowsItself) {
  CanvasStage stage(born(500));
  stage.layer->setSize({32.0f, 32.0f});
  stage.layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  stage.emitter->setSource(PhRef<PhLayer>(stage.layer));
  stage.emitter->seek(0.5);
  stage.render();
  EXPECT_EQ(stage.emitter->system().read().size(), 500u);
}

namespace {

// An unlit wall across the view, its near side `z` from the origin.
void addWall(Stage &stage, float z, const PhColor &color) {
  auto *node =
      stage.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Wall"));
  node->transform().setPosition({0.0f, 0.0f, z + 0.05f});
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(3.0f, 3.0f, 0.1f))));
  node->addComponent(mesh);
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(color);
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  renderer->setMaterialAt(0, material);
  node->addComponent(renderer);
}

float toLight(float shown) { return std::pow(shown, 2.2f); }

// What a target texture of the scene shows after a frame.
std::shared_ptr<const PhImage>
targetOf(Stage &stage, const std::shared_ptr<PhRenderTextureResource> &target) {
  stage.scene.beginRenderEpoch();
  stage.render();
  return target->acquireImage();
}

std::shared_ptr<PhRenderTextureResource> newTarget(int width, int height) {
  auto target = std::make_shared<PhRenderTextureResource>();
  target->setSize(width, height);
  target->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  target->postProcessChain().setToneMapping(PhToneMapping::None);
  return target;
}

} // namespace

// A particle half a metre in front of a wall, fading over the last metre, is
// half there: whichever way the view is drawn.
TEST_F(PhParticleRender, ASoftOneFadesIntoWhatIsBehindIt) {
  const auto soft = [](float softness) {
    PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    s.softness = softness;
    return s;
  };
  constexpr int kMiddle = kSize / 2;
  Stage stage(soft(0.0f));
  addWall(stage, 5.5f, PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  stage.emitter->seek(0.5);
  stage.scene.advanceContent(1.0);
  const auto set = [&](const PhParticleSettings &settings) {
    stage.asset->setSettings(settings);
    stage.scene.advanceContent(1.0);
  };
  const auto middle = [&] {
    return toLight(stage.render().getPixel(kMiddle, kMiddle).r);
  };
  EXPECT_GT(middle(), 0.95f);
  set(soft(1.0f));
  EXPECT_NEAR(middle(), 0.5f, 0.03f);
  set(soft(2.0f));
  EXPECT_NEAR(middle(), 0.25f, 0.03f);
  // Textured, and covering.
  PhParticleSettings covering = soft(1.0f);
  covering.blend = PhParticleBlend::Alpha;
  set(covering);
  EXPECT_NEAR(middle(), 0.5f, 0.03f);
  PhImage white(4, 4, PhPixelFormat::RGBA8);
  std::memset(white.data(), 255, 4 * 4 * 4);
  stage.asset->setTexture(
      PhRef<PhTextureResource>(textureOf(std::move(white))));
  EXPECT_NEAR(middle(), 0.5f, 0.03f);
  stage.asset->setTexture({});
  set(soft(1.0f));

  // Without perspective.
  stage.camera->setOrthographic(-2.0f, 2.0f, -2.0f, 2.0f, 0.1f, 100.0f);
  EXPECT_NEAR(middle(), 0.5f, 0.03f);
  stage.camera->setPerspective(60.0f, 0.1f, 100.0f);

  // Into a texture: by one sample, by several, and through a lens that bends.
  auto target = newTarget(kSize, kSize);
  auto second = std::make_shared<PhCameraComponent3d>();
  second->setResolution({kSize, kSize});
  second->setPerspective(60.0f, 0.1f, 100.0f);
  second->setTargetTexture(PhRef<PhRenderTextureResource>(target));
  stage.scene.rootNode()
      ->addChild(std::make_unique<PhNode3d>("Second"))
      ->addComponent(second);
  const auto inTarget = [&] {
    const auto image = targetOf(stage, target);
    return image && image->isValid()
               ? toLight(image->getPixel(kMiddle, kMiddle).r)
               : -1.0f;
  };
  using AntiAliasing = PhCameraComponent3d::AntiAliasing;
  for (const bool bent : {false, true}) {
    if (bent) {
      PhCameraIntrinsics lens;
      lens.width = lens.height = kSize;
      lens.fx = lens.fy = 110.0f;
      lens.cx = lens.cy = kSize / 2.0f;
      lens.distortion = PhLensDistortion::BrownConrady;
      lens.coeffs = {-0.2f, 0.0f, 0.0f, 0.0f, 0.0f};
      second->setIntrinsics(lens);
      ASSERT_TRUE(second->bendsPicture());
    }
    for (const auto samples : {AntiAliasing::None, AntiAliasing::MSAA4x}) {
      second->setAntiAliasing(samples);
      EXPECT_NEAR(inTarget(), 0.5f, 0.03f) << bent << int(samples);
    }
  }

  // All the way round: +Z is where a panorama's ends meet.
  auto around = newTarget(256, 128);
  auto panorama = std::make_shared<PhPanoramicCameraComponent3d>();
  panorama->setLayout(PhEnvironmentLayout::Equirectangular);
  panorama->setFaceSize(128);
  panorama->setTargetTexture(PhRef<PhRenderTextureResource>(around));
  stage.scene.rootNode()
      ->addChild(std::make_unique<PhNode3d>("Around"))
      ->addComponent(panorama);
  const auto image = targetOf(stage, around);
  ASSERT_TRUE(image && image->isValid());
  EXPECT_NEAR(toLight(image->getPixel(0, 64).r), 0.5f, 0.04f);
}

// One is as bright as a white wall that faces the lights would be, whichever
// way they come from, and the shadows of things are on it.
TEST_F(PhParticleRender, TheyAreLitByTheScene) {
  constexpr int kMiddle = kSize / 2;
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.blend = PhParticleBlend::Alpha;
  Stage stage(s);
  stage.emitter->seek(0.5);
  auto *node = stage.scene.rootNode()->createChild("Lamp");
  node->transform().setPosition({0.0f, 4.0f, 5.0f});
  // Down.
  node->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitX(), std::numbers::pi_v<float> / 2.0f));
  auto lamp = std::make_shared<PhLightComponent3d>();
  lamp->setLightType(PhLightComponent3d::LightType::Directional);
  lamp->setColor(PhColor(1.0f, 0.5f, 0.0f, 1.0f));
  lamp->setIntensity(0.5f * std::numbers::pi_v<float>);
  lamp->setCastShadows(true);
  node->addComponent(lamp);
  const auto expect = [&](float lighting, float r, float g, float b,
                          const char *what) {
    s.lighting = lighting;
    stage.asset->setSettings(s);
    stage.scene.advanceContent(1.0);
    const PhColor shown = stage.render().getPixel(kMiddle, kMiddle);
    EXPECT_NEAR(toLight(shown.r), r, 0.02f) << what;
    EXPECT_NEAR(toLight(shown.g), g, 0.02f) << what;
    EXPECT_NEAR(toLight(shown.b), b, 0.02f) << what;
  };
  expect(0.0f, 1.0f, 1.0f, 1.0f, "by itself");
  expect(1.0f, 0.5f, 0.25f, 0.0f, "by the lamp");
  expect(0.5f, 0.75f, 0.625f, 0.5f, "half and half");
  stage.scene.setAmbientLight(PhColor(0.1f, 0.1f, 0.2f, 1.0f));
  expect(1.0f, 0.6f, 0.35f, 0.2f, "and from all round");
  s.softness = 0.1f;
  expect(1.0f, 0.6f, 0.35f, 0.2f, "a soft one");
  s.softness = 0.0f;
  s.blend = PhParticleBlend::Additive;
  expect(1.0f, 0.6f, 0.35f, 0.2f, "added");
  s.blend = PhParticleBlend::Alpha;
  PhImage white(4, 4, PhPixelFormat::RGBA8);
  std::memset(white.data(), 255, 4 * 4 * 4);
  stage.asset->setTexture(
      PhRef<PhTextureResource>(textureOf(std::move(white))));
  expect(1.0f, 0.6f, 0.35f, 0.2f, "with a picture");
  stage.asset->setTexture({});

  // Something over it, then beside it.
  auto *roof = stage.scene.rootNode()->createChild("Roof");
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(3.0f, 0.1f, 3.0f))));
  roof->addComponent(mesh);
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  renderer->setMaterialAt(0, std::make_shared<PhUnlitMaterial3dResource>());
  roof->addComponent(renderer);
  roof->transform().setPosition({0.0f, 3.5f, 5.0f});
  expect(1.0f, 0.1f, 0.1f, 0.2f, "in the shadow");
  // The half of it that is under.
  roof->transform().setPosition({1.5f, 3.5f, 5.0f});
  expect(1.0f, 0.35f, 0.225f, 0.2f, "half in the shadow");
  lamp->setCastShadows(false);
  expect(1.0f, 0.6f, 0.35f, 0.2f, "it casts none");
}

// Of a ball half as much light as faces a lamp gets to its rim, and none to the
// other side.
TEST_F(PhParticleRender, RoundOnesAreBrighterOnTheSideOfTheLight) {
  constexpr int kMiddle = kSize / 2;
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.blend = PhParticleBlend::Alpha;
  s.lighting = 1.0f;
  Stage stage(s);
  stage.emitter->seek(0.5);
  // Seen square, one is 64 pixels large.
  stage.camera->setOrthographic(-2.0f, 2.0f, -2.0f, 2.0f, 0.1f, 100.0f);
  auto lamp = std::make_shared<PhLightComponent3d>();
  lamp->setLightType(PhLightComponent3d::LightType::Directional);
  lamp->setIntensity(0.8f * std::numbers::pi_v<float>);
  auto *node = stage.scene.rootNode()->createChild("Lamp");
  node->addComponent(lamp);
  const auto show = [&](float roundness) {
    s.roundness = roundness;
    stage.asset->setSettings(s);
    stage.scene.advanceContent(1.0);
    return stage.render();
  };
  // How much of what it was at so many pixels from the middle.
  const auto part = [&](const PhImage &round, const PhImage &flat, int x,
                        int y) {
    const float was = toLight(flat.getPixel(kMiddle + x, kMiddle + y).g);
    EXPECT_GT(was, 0.1f);
    return toLight(round.getPixel(kMiddle + x, kMiddle + y).g) / was;
  };
  const auto expect = [&](const char *what) {
    // From above.
    node->transform().setRotation(
        PhQuaternionf(PhVector3f::UnitX(), std::numbers::pi_v<float> / 2.0f));
    const PhImage flat = show(0.0f);
    const PhImage round = show(1.0f);
    EXPECT_NEAR(part(round, flat, 0, 0), 0.5f, 0.03f) << what;
    EXPECT_NEAR(part(round, flat, 0, -16), 0.75f, 0.03f) << what;
    EXPECT_NEAR(part(round, flat, 0, 16), 0.25f, 0.03f) << what;
    EXPECT_NEAR(part(round, flat, 16, 0), 0.5f, 0.03f) << what;
    const PhImage half = show(0.5f);
    EXPECT_NEAR(part(half, flat, 0, 16), 0.625f, 0.03f) << what;
    // From behind the camera, and from the other side.
    node->transform().setRotation(PhQuaternionf::Identity());
    const PhImage before = show(1.0f);
    EXPECT_NEAR(part(before, flat, 0, 0), 1.0f, 0.03f) << what;
    EXPECT_NEAR(part(before, flat, 0, 16), 0.5f + 0.5f * std::sqrt(0.75f),
                0.03f)
        << what;
    node->transform().setRotation(
        PhQuaternionf(PhVector3f::UnitY(), std::numbers::pi_v<float>));
    EXPECT_NEAR(part(show(1.0f), flat, 0, 0), 0.0f, 0.03f) << what;
  };
  expect("as they are");
  // Whichever way it is turned.
  s.rotation = PhVector2f(70.0f, 70.0f);
  expect("turned");
  s.rotation = PhVector2f(0.0f, 0.0f);
  s.softness = 0.1f;
  expect("a soft one");
}

// Their trails and the band through them as they are themselves.
TEST_F(PhParticleRender, TheirBandsAreLitToo) {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.blend = PhParticleBlend::Alpha;
  s.speed = PhVector2f(4.0f, 4.0f);
  s.spread = 0.0f;
  s.size = PhVector2f(0.5f, 0.5f);
  s.burst = 0;
  s.rate = 20.0f;
  const auto brightest = [](const PhImage &image) {
    int most = 0;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x)
        most = std::max(most, int(pixel(image, x, y)[1]));
    return most / 255.0f;
  };
  for (const bool ribbon : {false, true}) {
    if (ribbon) {
      s.facing = PhParticleFacing::Ribbon;
    } else {
      s.trail = 0.3f;
      s.trailWidth = 1.0f;
    }
    Stage stage(s);
    stage.node->transform().setPosition({0.0f, -1.0f, 5.0f});
    auto lamp = std::make_shared<PhLightComponent3d>();
    lamp->setLightType(PhLightComponent3d::LightType::Directional);
    lamp->setIntensity(0.25f * std::numbers::pi_v<float>);
    stage.scene.rootNode()->createChild("Lamp")->addComponent(lamp);
    const auto show = [&](float lighting) {
      s.lighting = lighting;
      stage.asset->setSettings(s);
      stage.emitter->seek(0.4);
      stage.scene.advanceContent(1.0);
      return brightest(stage.render());
    };
    EXPECT_GT(show(0.0f), 0.95f) << ribbon;
    EXPECT_NEAR(toLight(show(1.0f)), 0.25f, 0.02f) << ribbon;
  }
}

// What takes the depth breaks the pass in two, or draws the scene twice:
// nothing else in the picture may change for it.
TEST_F(PhParticleRender, ASoftOneLeavesTheRestOfThePictureAsItWas) {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.size = PhVector2f(0.5f, 0.5f);
  Stage stage(s);
  // Aslant, for edges that several samples smooth.
  addWall(stage, 6.0f, PhColor(0.2f, 0.6f, 0.9f, 1.0f));
  stage.scene.rootNode()->findChild("Wall")->transform().setRotation(
      PhQuaternionf(PhVector3f(0.0f, 0.0f, 1.0f), 0.3f));
  auto target = newTarget(kSize, kSize);
  auto second = std::make_shared<PhCameraComponent3d>();
  second->setResolution({kSize, kSize});
  second->setPerspective(60.0f, 0.1f, 100.0f);
  second->setTargetTexture(PhRef<PhRenderTextureResource>(target));
  stage.scene.rootNode()
      ->addChild(std::make_unique<PhNode3d>("Second"))
      ->addComponent(second);
  stage.emitter->seek(0.5);
  using AntiAliasing = PhCameraComponent3d::AntiAliasing;
  for (const auto samples : {AntiAliasing::None, AntiAliasing::MSAA4x}) {
    second->setAntiAliasing(samples);
    // Too thin a softness to be seen a metre off.
    s.softness = 0.0f;
    stage.asset->setSettings(s);
    stage.scene.advanceContent(1.0);
    const auto hard = targetOf(stage, target);
    s.softness = 0.01f;
    stage.asset->setSettings(s);
    stage.scene.advanceContent(1.0);
    const auto soft = targetOf(stage, target);
    ASSERT_TRUE(hard && soft && hard->isValid() && soft->isValid());
    EXPECT_GT(hard->getPixel(45, 64).b, 0.5f);
    EXPECT_EQ(
        std::memcmp(hard->data(), soft->data(), size_t(kSize) * kSize * 4), 0)
        << int(samples);
  }
}

// Opaque in their middles, so there the nearest is all that is seen -- from
// either side, in one frame.
TEST_F(PhParticleRender, TheNearCoverTheFarFromWhereverTheyAreSeen) {
  PhParticleSettings s = still(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  s.colorTo = PhColor(0.0f, 1.0f, 0.0f, 1.0f);
  s.blend = PhParticleBlend::Alpha;
  s.shape = PhParticleShape::Box;
  s.shapeSize = PhVector3f(0.0f, 0.0f, 4.0f);
  s.burst = s.maxParticles = 700; // more than a sorted block
  Stage stage(s);
  auto target = newTarget(kSize, kSize);
  auto opposite = std::make_shared<PhCameraComponent3d>();
  opposite->setResolution({kSize, kSize});
  opposite->setPerspective(60.0f, 0.1f, 100.0f);
  opposite->setTargetTexture(PhRef<PhRenderTextureResource>(target));
  auto *eye =
      stage.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Opposite"));
  eye->transform().setPosition({0.0f, 0.0f, 10.0f});
  eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
  eye->addComponent(opposite);
  stage.emitter->seek(0.5);
  for (int seed = 0; seed < 4; ++seed) {
    stage.emitter->setSeed(seed);
    stage.scene.advanceContent(1.0);
    const auto alive = stage.emitter->system().read();
    ASSERT_EQ(alive.size(), 700u);
    const auto [near, far] = std::ranges::minmax_element(
        alive, {}, [](const Particle &p) { return p.position[2]; });
    const auto from = [&](const PhColor &seen, const Particle &particle) {
      EXPECT_NEAR(seen.r, half(particle.color[0]), 0.03f) << seed;
      EXPECT_NEAR(seen.g, half(particle.color[0] >> 16), 0.03f) << seed;
    };
    const auto behind = targetOf(stage, target);
    ASSERT_TRUE(behind && behind->isValid());
    from(behind->getPixel(kSize / 2, kSize / 2), *far);
    from(stage.render().getPixel(kSize / 2, kSize / 2), *near);
    stage.camera->setOrthographic(-2.0f, 2.0f, -2.0f, 2.0f, 0.1f, 100.0f);
    from(stage.render().getPixel(kSize / 2, kSize / 2), *near);
    stage.camera->setPerspective(60.0f, 0.1f, 100.0f);
  }
}

namespace {

// Straight up at two metres a second from a metre below the middle, three
// tenths of one wide.
PhParticleSettings rising() {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.speed = PhVector2f(2.0f, 2.0f);
  s.spread = 0.0f;
  s.size = PhVector2f(0.3f, 0.3f);
  s.trailWidth = 1.0f;
  return s;
}

struct Rise : Stage {
  explicit Rise(const PhParticleSettings &settings) : Stage(settings) {
    node->transform().setPosition({0.0f, -1.0f, 5.0f});
  }
  PhImage at(double seconds) {
    emitter->seek(seconds);
    scene.advanceContent(1.0);
    return render();
  }
};

// The light where one that set off `seconds` before would be.
float lightAt(const PhImage &image, float seconds) {
  const float metres = -1.0f + 2.0f * seconds;
  const float pixels =
      metres * (kSize / 2) / (5.0f * std::numbers::inv_sqrt3_v<float>);
  const int row = int(std::floor(kSize / 2 - pixels));
  float most = 0.0f;
  for (int x = kSize / 2 - 1; x <= kSize / 2; ++x)
    most = std::max(most, toLight(image.getPixel(x, row).r));
  return most;
}

} // namespace

TEST_F(PhParticleRender, ATrailIsTheWayItCameAndFadesOut) {
  PhParticleSettings s = rising();
  s.trail = 0.4f;
  Rise stage(s);
  const PhImage image = stage.at(0.81);
  EXPECT_GT(lightAt(image, 0.79f), 0.8f);
  float last = 1.1f;
  for (const float seconds : {0.72f, 0.65f, 0.58f, 0.51f}) {
    const float light = lightAt(image, seconds);
    EXPECT_LT(light, last) << seconds;
    EXPECT_GT(light, 0.02f) << seconds;
    last = light;
  }
  EXPECT_EQ(lightAt(image, 0.36f), 0.0f);

  // Young, it has come no further than from where it was born.
  const PhImage young = stage.at(0.1);
  EXPECT_GT(lightAt(young, 0.05f), 0.3f);
  EXPECT_EQ(lightAt(young, -0.06f), 0.0f);
}

// Seen from afar at a slant, it passes between the middles of the pixels again
// and again: each row has to get its share of the light all the same.
TEST_F(PhParticleRender, ATrailThinnerThanAPixelIsInOnePiece) {
  PhParticleSettings s = rising();
  // A pixel is 0.045 m there.
  s.size = PhVector2f(0.03f, 0.03f);
  s.trail = 5.0f;
  Rise stage(s);
  stage.node->transform().setRotation(PhQuaternionf(
      Eigen::Quaternionf(Eigen::AngleAxisf(0.17f, Eigen::Vector3f::UnitZ()))));
  const PhImage image = stage.at(1.0);
  ASSERT_TRUE(image.isValid());
  float least = 1e9f, most = 0.0f;
  for (int y = kSize / 2 - 16; y <= kSize / 2 + 16; ++y) {
    float light = 0.0f;
    for (int x = 0; x < kSize; ++x)
      light += toLight(image.getPixel(x, y).r);
    least = std::min(least, light);
    most = std::max(most, light);
  }
  EXPECT_GT(least, 0.05f);
  EXPECT_LT(most, least * 1.6f);
}

TEST_F(PhParticleRender, ATrailIsStillSeenWhenTheParticleHasDied) {
  PhParticleSettings s = rising();
  s.trail = 0.4f;
  s.lifetime = PhVector2f(0.5f, 0.5f);
  Rise stage(s);
  stage.emitter->setLoop(false);
  stage.emitter->setEmitDuration(0.1);
  const PhImage image = stage.at(0.65);
  EXPECT_TRUE(stage.emitter->system().read().empty());
  EXPECT_GT(lightAt(image, 0.45f), 0.1f);
  EXPECT_LT(lightAt(image, 0.35f), lightAt(image, 0.45f));
  EXPECT_EQ(lightAt(image, 0.2f), 0.0f);
  EXPECT_EQ(lightAt(image, 0.56f), 0.0f);
  const PhImage after = stage.at(0.95);
  for (float seconds = 0.0f; seconds < 0.6f; seconds += 0.02f)
    EXPECT_EQ(lightAt(after, seconds), 0.0f) << seconds;
}

// One that swirls, so that its trail bends: played to in steps or at once.
TEST_F(PhParticleRender, ATrailSoughtIsTheTrailPlayedTo) {
  PhParticleSettings s = busy();
  s.rate = 60.0f;
  s.size = PhVector2f(0.05f, 0.05f);
  s.trail = 0.7f;
  Stage played(s), sought(s);
  for (int i = 1; i <= 37; ++i) {
    played.emitter->seek(i * 0.0637);
    played.scene.advanceContent(1.0);
  }
  sought.emitter->seek(37 * 0.0637);
  sought.scene.advanceContent(1.0);
  const PhImage a = played.render(), b = sought.render();
  ASSERT_TRUE(a.isValid() && b.isValid());
  EXPECT_EQ(std::memcmp(a.data(), b.data(), size_t(kSize) * kSize * 4), 0);
  s.trail = 0.0f;
  sought.asset->setSettings(s);
  sought.scene.advanceContent(1.0);
  EXPECT_NE(
      std::memcmp(a.data(), sought.render().data(), size_t(kSize) * kSize * 4),
      0);
}

TEST_F(PhParticleRender, ARibbonGoesFromEachToTheNext) {
  // One every four tenths of a metre.
  PhParticleSettings s = rising();
  s.burst = 0;
  s.rate = 5.0f;
  Rise stage(s);
  const auto gap = [&] { return lightAt(stage.at(0.9), 0.6f); };
  EXPECT_EQ(gap(), 0.0f);
  s.facing = PhParticleFacing::Ribbon;
  stage.asset->setSettings(s);
  EXPECT_GT(gap(), 0.8f);
  // And no further than what rounds its ends.
  const PhImage image = stage.at(0.9);
  EXPECT_EQ(lightAt(image, 0.02f), 0.0f);
  EXPECT_GT(lightAt(image, 0.85f), 0.8f);
  EXPECT_EQ(lightAt(image, 1.0f), 0.0f);

  // Its picture goes along it once.
  PhImage picture(1, 2, PhPixelFormat::RGBA8);
  const uint8_t colours[8] = {255, 0, 0, 255, 0, 255, 0, 255};
  std::memcpy(picture.data(), colours, sizeof(colours));
  s.lifetime = PhVector2f(0.9f, 0.9f);
  stage.asset->setSettings(s);
  stage.asset->setTexture(
      PhRef<PhTextureResource>(textureOf(std::move(picture))));
  const PhImage pictured = stage.at(3.05);
  const auto middle = [&](float seconds) {
    const float pixels = (-1.0f + 2.0f * seconds) * 64.0f /
                         (5.0f * std::numbers::inv_sqrt3_v<float>);
    return pictured.getPixel(kSize / 2, int(std::floor(64.0f - pixels)));
  };
  EXPECT_GT(middle(0.15f).r, 0.9f);
  EXPECT_LT(middle(0.15f).g, 0.3f);
  EXPECT_GT(middle(0.75f).g, 0.9f);
  EXPECT_LT(middle(0.75f).r, 0.3f);
}

// Several are born in one place while an emitter is held, as one that a slow
// sensor moves is: the band is not to break there.
TEST_F(PhParticleRender, ARibbonIsWholeWhereItsEmitterWasHeld) {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.burst = 0;
  s.rate = 120.0f;
  s.lifetime = PhVector2f(1.0f, 1.0f);
  s.size = PhVector2f(1.0f, 1.0f);
  s.blend = PhParticleBlend::Alpha;
  s.facing = PhParticleFacing::Ribbon;
  Stage stage(s);
  stage.emitter->play();
  const auto place = [](float turn, float radius) {
    return PhVector3f(radius * std::cos(turn), radius * std::sin(turn), 5.0f);
  };
  constexpr int kHeld = 4;
  constexpr float kTurn = 0.05f; // a frame
  double now = 1.0;
  for (int i = 0; i <= 80; ++i) {
    stage.node->transform().setPosition(
        place(float(i / kHeld * kHeld) * kTurn, 1.2f));
    stage.scene.advanceContent(now += 1.0 / 60.0);
  }
  const PhImage image = stage.render();
  for (float turn = 30 * kTurn; turn < 74 * kTurn; turn += 0.01f) {
    const PhVector3f edge = place(turn, 1.5f);
    const float scale =
        float(kSize / 2) / (5.0f * std::numbers::inv_sqrt3_v<float>);
    const int x = int(std::floor(kSize / 2 + edge.x() * scale));
    const int y = int(std::floor(kSize / 2 - edge.y() * scale));
    ASSERT_GT(toLight(image.getPixel(x, y).r), 0.2f) << turn;
  }
}

// Few and far between on a circle: the band is one, not a polygon.
TEST_F(PhParticleRender, ARibbonBendsBetweenItsParticles) {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.burst = 0;
  s.rate = 10.0f;
  s.lifetime = PhVector2f(2.0f, 2.0f);
  s.size = PhVector2f(0.3f, 0.3f);
  s.blend = PhParticleBlend::Alpha;
  s.facing = PhParticleFacing::Ribbon;
  Stage stage(s);
  stage.emitter->play();
  constexpr float kTurn = 0.13f; // a frame, 45 degrees from each to the next
  constexpr float kRadius = 2.0f;
  double now = 1.0;
  for (int i = 0; i <= 70; ++i) {
    const float turn = float(i) * kTurn;
    stage.node->transform().setPosition(
        PhVector3f(kRadius * std::cos(turn), kRadius * std::sin(turn), 5.0f));
    stage.scene.advanceContent(now += 1.0 / 60.0);
  }
  const PhImage image = stage.render();
  const float scale =
      float(kSize / 2) / (5.0f * std::numbers::inv_sqrt3_v<float>);
  // Where the middle of the band is, by its light: a straight one is 0.15 m
  // further in halfway.
  for (float turn = 0.0f; turn < 6.28f; turn += 0.05f) {
    float light = 0.0f, moment = 0.0f;
    for (float radius = 1.5f; radius < 2.5f; radius += 0.02f) {
      const float x = kSize / 2 + radius * std::cos(turn) * scale;
      const float y = kSize / 2 - radius * std::sin(turn) * scale;
      const float here =
          toLight(image.getPixel(int(std::floor(x)), int(std::floor(y))).r);
      light += here;
      moment += here * radius;
    }
    ASSERT_GT(light, 1.0f) << turn;
    EXPECT_NEAR(moment / light, kRadius, 0.08f) << turn;
  }
}

TEST_F(PhParticleRender, ARibbonEndsInARoundOne) {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.burst = 0;
  s.rate = 10.0f;
  s.lifetime = PhVector2f(9.0f, 9.0f);
  s.size = PhVector2f(1.0f, 1.0f);
  s.blend = PhParticleBlend::Alpha;
  s.facing = PhParticleFacing::Ribbon;
  Stage stage(s);
  stage.emitter->play();
  double now = 1.0;
  for (int i = 0; i <= 60; ++i) {
    stage.node->transform().setPosition(
        PhVector3f(-1.0f + float(std::min(i, 48)) / 24.0f, 0.0f, 5.0f));
    stage.scene.advanceContent(now += 1.0 / 60.0);
  }
  const PhImage image = stage.render();
  const float scale =
      float(kSize / 2) / (5.0f * std::numbers::inv_sqrt3_v<float>);
  const auto lightAt = [&](float x, float y) {
    return toLight(image
                       .getPixel(int(std::floor(kSize / 2 + x * scale)),
                                 int(std::floor(kSize / 2 - y * scale)))
                       .r);
  };
  // As far on from its end as to its sides, and as much less there.
  EXPECT_GT(lightAt(1.0f, 0.0f), 0.8f);
  EXPECT_NEAR(lightAt(1.25f, 0.0f), lightAt(0.0f, 0.25f), 0.12f);
  EXPECT_GT(lightAt(1.25f, 0.0f), 0.3f);
  EXPECT_LT(lightAt(1.38f, 0.38f), 0.02f) << "no corner";
  EXPECT_EQ(lightAt(1.56f, 0.0f), 0.0f);
}

TEST_F(PhParticleRender, OnACanvasTheyHaveTrailsAndRibbonsToo) {
  PhParticleSettings s = still(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  s.blend = PhParticleBlend::Alpha;
  s.speed = PhVector2f(2.0f, 2.0f);
  s.spread = 0.0f;
  s.size = PhVector2f(0.5f, 0.5f);
  s.trailWidth = 1.0f;
  // Thirty-two pixels up by now, and sixteen a half second.
  CanvasStage stage(s);
  stage.emitter->seek(1.0);
  EXPECT_EQ(at(stage.render(), 0, 22).r, 0.0f);
  s.trail = 0.5f;
  stage.asset->setSettings(s);
  const auto trailing = stage.render();
  EXPECT_GT(at(trailing, 0, 31).r, 0.9f);
  EXPECT_GT(at(trailing, 0, 22).r, 0.2f);
  EXPECT_EQ(at(trailing, 0, 14).r, 0.0f);

  s.trail = 0.0f;
  s.burst = 0;
  s.rate = 2.0f;
  s.facing = PhParticleFacing::Ribbon;
  stage.asset->setSettings(s);
  EXPECT_GT(at(stage.render(), 0, 22).r, 0.9f);
}
