#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhTransport.hpp>
#include <render/PhParticleSystem.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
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
