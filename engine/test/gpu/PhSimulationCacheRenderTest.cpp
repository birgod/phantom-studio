#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <render/PhPostProcessChain.hpp>
#include <render/PhSmokeRecord.hpp>
#include <resource/3d/PhVolumeMaterialResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhFieldEmitterComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhVolumeFieldComponent3d.hpp>
#include <scene/3d/components/physics/PhSimulationCacheComponent3d.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <thread>
#include <vector>

#include "../PhTestDirectories.hpp"
#include <gtest/gtest.h>

// Smoke and particles written down and played back, by the pictures they make.
namespace {

using Mode = PhSimulationCacheMode;

constexpr int kSize = 128;
constexpr double kStep = 1.0 / 60.0;

struct Difference {
  double mean = 0.0;
  int most = 0;
  double light = 0.0; // of the first, a pixel
};

Difference between(const PhImage &a, const PhImage &b) {
  Difference found;
  if (!a.data() || !b.data())
    return {255.0, 255, 0.0};
  const size_t count = size_t(kSize) * kSize * 4;
  for (size_t i = 0; i < count; ++i) {
    if (i % 4 == 3)
      continue;
    const int d = std::abs(int(a.data()[i]) - int(b.data()[i]));
    found.mean += d;
    found.most = std::max(found.most, d);
    found.light += a.data()[i];
  }
  found.mean /= double(count) * 0.75;
  found.light /= double(count) * 0.75;
  return found;
}

class PhSimulationCacheRender : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  PhNode3d *root = nullptr;
  std::shared_ptr<PhSimulationCacheComponent3d> cache;
  double now = 0.0;

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    scene.setAmbientLight(PhColor(0.6f, 0.6f, 0.6f, 1.0f));
    auto *eye = scene.createNode("Camera");
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    eye->transform().setPosition({0.0f, 0.0f, 4.0f});
    eye->transform().lookAt(PhVector3f::Zero());
    camera->setPerspective(45.0f, 0.1f, 100.0f);
    camera->setResolution({kSize, kSize});
    scene.setRuntimeCamera(camera.get());
    auto *sun = scene.createNode("Sun");
    sun->transform().setPosition({5.0f, 3.0f, 2.0f});
    sun->transform().lookAt(PhVector3f::Zero());
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Directional);
    light->setCastShadows(true);
    sun->addComponent(light);
    root = scene.createNode("Recorded");
    cache = std::make_shared<PhSimulationCacheComponent3d>();
    cache->setPath(phTestFile("all.phcache").string());
    root->addComponent(cache);
  }

  PhNode3d *under(const char *name) {
    return root->addChild(std::make_unique<PhNode3d>(name));
  }
  std::shared_ptr<PhVolumeFieldComponent3d> smoke(int cells = 32) {
    auto field = std::make_shared<PhVolumeFieldComponent3d>();
    field->change(&PhVolumeSolver::Settings::cellSize, 2.0f / float(cells),
                  "test");
    under("Smoke")->addComponent(field);
    under("Emitter")->addComponent(
        std::make_shared<PhFieldEmitterComponent3d>());
    return field;
  }
  std::shared_ptr<PhParticleComponent3d>
  particles(const PhParticleSettings &settings) {
    auto asset = std::make_shared<PhParticleResource>();
    asset->setSettings(settings);
    auto emitter = std::make_shared<PhParticleComponent3d>();
    emitter->setParticles(PhRef<PhParticleResource>(asset));
    auto *node = under("Particles");
    node->addComponent(emitter);
    // Clearly not where the recording's node is.
    node->transform().setPosition({0.1f, -0.4f, 0.0f});
    return emitter;
  }
  static PhParticleSettings fountain() {
    PhParticleSettings s;
    s.rate = 200.0f;
    s.burst = 30;
    s.lifetime = {0.4f, 0.9f};
    s.maxParticles = 512;
    s.shape = PhParticleShape::Sphere;
    s.speed = {0.5f, 2.0f};
    s.gravity = {0.0f, -3.0f, 0.0f};
    s.turbulence = 2.0f;
    s.size = {0.05f, 0.2f};
    s.rotation = {-180.0f, 180.0f};
    s.color = PhColor(1.0f, 0.5f, 0.2f, 1.0f);
    s.colorTo = PhColor(0.2f, 0.6f, 1.0f, 1.0f);
    return s;
  }

  PhImage picture() {
    PhScene3dRenderer view;
    view.setSize(kSize, kSize);
    view.setClearColor(PhColor(0.05f, 0.05f, 0.08f, 1.0f));
    view.postProcess().setToneMapping(PhToneMapping::None);
    if (!view.render(scene) || !view.image())
      return {};
    const PhImage &drawn = *view.image();
    PhImage image(drawn.width(), drawn.height(), PhPixelFormat::RGBA8);
    std::memcpy(image.data(), drawn.data(),
                size_t(drawn.width()) * drawn.height() * 4);
    return image;
  }
  void step() {
    now += kStep;
    scene.step(kStep);
    scene.advanceContent(now);
  }

  // Pictures by the frame of the recording that they are of.
  std::map<int, PhImage> record(int steps) {
    std::map<int, PhImage> taken;
    scene.load();
    cache->setMode(Mode::Record);
    scene.start();
    for (int i = 0; i < steps; ++i) {
      step();
      if (i % 12 == 9)
        taken.emplace(i, picture());
    }
    scene.stop();
    EXPECT_EQ(cache->status().severity, PhSeverity::Ok)
        << cache->status().message;
    cache->setMode(Mode::PlayBack);
    cache->setPlayOnStart(false);
    scene.start();
    step();
    return taken;
  }
  PhImage at(double frame) {
    cache->seek(frame * kStep);
    scene.advanceContent(now);
    // Held, what it still waits for is read is all that is live of it.
    while (cache->hasLiveContent()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      scene.advanceContent(now);
    }
    return picture();
  }
};

bool PhSimulationCacheRender::_engineReady = false;

} // namespace

TEST_F(PhSimulationCacheRender, SmokeLooksAsItDid) {
  smoke();
  const auto was = record(60);
  ASSERT_EQ(was.size(), 5u);
  // In whatever order.
  for (const int frame : {57, 9, 45, 21, 33}) {
    const Difference d = between(was.at(frame), at(frame));
    EXPECT_LT(d.mean, 0.1) << frame;
    EXPECT_LE(d.most, 20) << frame;
  }
  EXPECT_GT(between(was.at(9), was.at(57)).mean, 1.0) << "it did rise";
  EXPECT_EQ(cache->status().severity, PhSeverity::Ok)
      << cache->status().message;
}

TEST_F(PhSimulationCacheRender, FireOfManyColoursLooksAsItDid) {
  const auto field = smoke();
  for (const float side : {-1.0f, 1.0f}) {
    auto emitter = std::make_shared<PhFieldEmitterComponent3d>();
    emitter->setColor(side < 0.0f ? PhColor(1.0f, 0.2f, 0.1f, 1.0f)
                                  : PhColor(0.1f, 0.3f, 1.0f, 1.0f));
    auto *node = under("Another");
    node->transform().setPosition({side * 0.4f, -0.5f, 0.0f});
    node->addComponent(emitter);
  }
  auto material = std::make_shared<PhVolumeMaterialResource>();
  PhVolumeLook look = *material->look();
  look.flame = 4.0f;
  // Lumps that are where the moment has them.
  look.detail = 0.6f;
  material->setLook(look);
  field->setMaterial(PhRef<PhVolumeMaterialResource>(std::move(material)));
  const auto was = record(60);
  for (const int frame : {33, 57}) {
    const Difference d = between(was.at(frame), at(frame));
    EXPECT_LT(d.mean, 0.25) << frame;
    // A flame is steep in what it is recorded by: a pixel of it may be further
    // off, by the GPU.
    EXPECT_LE(d.most, 45) << frame;
  }
}

TEST_F(PhSimulationCacheRender, ParticlesLookAsTheyDid) {
  const auto emitter = particles(fountain());
  const auto was = record(60);
  for (const int frame : {57, 9, 33}) {
    const Difference d = between(was.at(frame), at(frame));
    EXPECT_GT(d.light, 15.0);
    EXPECT_LT(d.mean, 0.2) << frame;
  }
  // Half way on they have gone on.
  const PhImage here = at(33), later = at(33.5), next = at(34);
  const double all = between(here, next).mean;
  EXPECT_GT(all, 0.05);
  EXPECT_LT(between(later, next).mean, all);
  EXPECT_LT(between(here, later).mean, all);
  // And from where the node now is, as all of it moved.
  root->transform().setPosition({0.0f, 0.5f, 0.0f});
  camera->node()->transform().setPosition({0.0f, 0.5f, 4.0f});
  EXPECT_LT(between(was.at(33), at(33)).mean, 0.6);
}

TEST_F(PhSimulationCacheRender, TrailsLookAsTheyDid) {
  PhParticleSettings settings = fountain();
  settings.trail = 0.3f;
  settings.trailWidth = 0.5f;
  particles(settings);
  const auto was = record(60);
  for (const int frame : {57, 21}) {
    const Difference d = between(was.at(frame), at(frame));
    EXPECT_GT(d.light, 15.0);
    EXPECT_LT(d.mean, 0.3) << frame;
  }
}

TEST_F(PhSimulationCacheRender, ItGoesOnByItselfOnceItIsNotPlayedBack) {
  const auto field = smoke();
  const auto emitter = particles(fountain());
  record(30);
  EXPECT_LT(between(picture(), at(0)).mean, 0.1);
  cache->setMode(Mode::Live);
  for (int i = 0; i < 30; ++i)
    step();
  EXPECT_NE(field->solver().smoke(), nullptr);
  ASSERT_NE(emitter->placed(), nullptr);
  EXPECT_GT(emitter->placed()->read().size(), 50u);
}

// What is read of a record by the processor is what the smoke was.
TEST_F(PhSimulationCacheRender, ARecordIsReadAsItWasTaken) {
  const auto field = smoke(16);
  scene.load();
  scene.start();
  for (int i = 0; i < 30; ++i)
    step();
  const auto taken = PhSmokeRecord::take(field->solver(), 0.5);
  ASSERT_TRUE(taken);
  const std::vector<uint8_t> packed = taken->pack();
  const auto before = taken->cells();
  const auto after = PhSmokeRecord::cellsOf(packed);
  ASSERT_TRUE(after);
  EXPECT_TRUE(after->grid == before.grid);
  float most = 0.0f, off = 0.0f;
  for (uint32_t z = 0; z < 2; ++z)
    for (uint32_t y = 0; y < 2; ++y)
      for (uint32_t x = 0; x < 2; ++x)
        for (const auto part :
             {&PhSmokeRecord::Cells::smoke, &PhSmokeRecord::Cells::warmth}) {
          PhSmokeRecord::Block one{}, other{};
          (before.*part)({x, y, z}, one);
          (after.value().*part)({x, y, z}, other);
          for (size_t i = 0; i < one.size(); ++i) {
            most = std::max(most, one[i][3]);
            off = std::max(off, std::abs(one[i][3] - other[i][3]));
          }
        }
  EXPECT_GT(most, 0.05f);
  EXPECT_LT(off, most * 0.01f);
  PhSmokeRecord::Block none{};
  EXPECT_FALSE(after->smoke({9, 0, 0}, none));
  EXPECT_FALSE(PhSmokeRecord::cellsOf({}));
  EXPECT_FALSE(
      PhSmokeRecord::cellsOf(std::span(packed).first(packed.size() - 4)));
}

// Records that are not whole are refused, and nothing is drawn of them.
TEST_F(PhSimulationCacheRender, ADamagedRecordIsNotShown) {
  const auto field = smoke(16);
  scene.load();
  scene.start();
  for (int i = 0; i < 30; ++i)
    step();
  const auto taken = PhSmokeRecord::take(field->solver(), 0.5);
  ASSERT_TRUE(taken);
  const std::vector<uint8_t> whole = taken->pack();
  EXPECT_LT(whole.size() * 4, taken->bytes());
  PhRecordedSmoke shown;
  EXPECT_FALSE(shown.show({}));
  EXPECT_FALSE(shown.smoke());
  EXPECT_FALSE(shown.show(std::span(whole).first(whole.size() - 3)));
  EXPECT_TRUE(shown.show(whole));
  EXPECT_TRUE(shown.smoke());
  std::mt19937 random(1);
  for (int i = 0; i < 60; ++i) {
    std::vector<uint8_t> bytes = whole;
    // Its head, which says how much there is.
    bytes[random() % 64] ^= uint8_t(1 << (random() % 8));
    (void)shown.show(bytes);
  }
}
