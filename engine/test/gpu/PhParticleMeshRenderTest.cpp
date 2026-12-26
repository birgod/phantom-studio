#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <render/PhMeshPlacements.hpp>
#include <render/PhParticleSystem.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhMotionBlurComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// Particles that are copies of a mesh: each has to come out as a node with
// that mesh in its place would, shadow and all.
namespace {

constexpr int kSize = 160;

class PhParticleMeshRender : public ::testing::Test {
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

bool PhParticleMeshRender::_engineReady = false;

std::shared_ptr<PhMesh3dResource> box(float x, float y, float z) {
  return std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(x, y, z));
}

std::shared_ptr<PhPbrMaterial3dResource> pbr(const PhColor &color) {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(color);
  return material;
}

std::shared_ptr<PhUnlitMaterial3dResource> unlit(const PhColor &color) {
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(color);
  return material;
}

// A floor under a sun, seen from the front and a little above.
struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhLightComponent3d> light;
  std::shared_ptr<PhParticleResource> asset;
  std::shared_ptr<PhParticleComponent3d> emitter;
  PhNode3d *emitterNode = nullptr;

  explicit Stage(bool tall = true) {
    scene.setAmbientLight(PhColor(0.1f, 0.1f, 0.1f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto *eye = add("Camera");
    eye->transform().setPosition({0.0f, 2.0f, -6.0f});
    eye->transform().lookAt(PhVector3f(0.0f, 0.5f, 0.0f));
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({kSize, kSize});
    camera->setPerspective(50.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
    auto *sun = add("Sun");
    sun->transform().setPosition({2.0f, 6.0f, -2.0f});
    sun->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
    light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Directional);
    light->setIntensity(2.0f);
    light->setCastShadows(true);
    sun->addComponent(light);
    show(box(8.0f, 0.1f, 8.0f), pbr({0.8f, 0.8f, 0.8f, 1.0f}))
        ->transform()
        .setPosition({0.0f, -0.05f, 0.0f});
    // As fine a shadow map whether or not a mesh node stands in it: a sun's
    // covers the mesh nodes there are.
    if (tall)
      show(box(0.01f, 0.01f, 0.01f), pbr({0.0f, 0.0f, 0.0f, 1.0f}))
          ->transform()
          .setPosition({3.9f, 3.0f, 3.9f});
    emitterNode = add("Emitter");
    asset = std::make_shared<PhParticleResource>();
    emitter = std::make_shared<PhParticleComponent3d>();
    emitter->setParticles(PhRef<PhParticleResource>(asset));
    emitterNode->addComponent(emitter);
    scene.load();
  }

  PhNode3d *add(const std::string &name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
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

  // The particles `seconds` after they began.
  void send(const PhParticleSettings &settings,
            std::shared_ptr<PhMesh3dResource> mesh,
            std::shared_ptr<PhSurfaceMaterial3dResource> material,
            double seconds = 0.5) {
    asset->setSettings(settings);
    asset->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    asset->setMaterial(PhRef<PhSurfaceMaterial3dResource>(std::move(material)));
    emitter->seek(seconds);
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
};

// One at the emitter, as it is modelled and in its own colours.
PhParticleSettings still() {
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = 1;
  s.lifetime = PhVector2f(100.0f, 100.0f);
  s.shape = PhParticleShape::Point;
  s.speed = PhVector2f(0.0f, 0.0f);
  s.size = PhVector2f(1.0f, 1.0f);
  s.colorOverLife = PhGradient();
  return s;
}

// Along the edges, whose places are worked out in another order.
constexpr int kEdges = 20;

// How many pixels differ by more than rounding does.
int differing(const PhImage &a, const PhImage &b, int most = 2) {
  if (!a.isValid() || !b.isValid() || a.width() != b.width() ||
      a.height() != b.height())
    return -1;
  int count = 0;
  for (size_t i = 0; i < size_t(a.width()) * a.height(); ++i) {
    int worst = 0;
    for (int channel = 0; channel < 3; ++channel)
      worst = std::max(worst, std::abs(int(a.data()[i * 4 + channel]) -
                                       int(b.data()[i * 4 + channel])));
    count += worst > most;
  }
  return count;
}

} // namespace

TEST_F(PhParticleMeshRender, OneIsWhatANodeWithTheMeshInItsPlaceIs) {
  const PhVector3f place(0.4f, 1.2f, 0.3f);
  struct Look {
    const char *name;
    std::shared_ptr<PhSurfaceMaterial3dResource> material;
  };
  auto glass = pbr({0.2f, 0.6f, 0.9f, 0.5f});
  glass->setTransparent(true);
  // Half of it cut away.
  PhImage half(2, 2, PhPixelFormat::RGBA8);
  const uint8_t texels[16] = {255, 255, 255, 255, 255, 255, 255, 0,
                              255, 255, 255, 255, 255, 255, 255, 0};
  std::memcpy(half.data(), texels, sizeof(texels));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(std::make_shared<PhImage>(std::move(half)));
  texture->prepareGpuResources();
  auto leaf = pbr({0.3f, 0.8f, 0.3f, 1.0f});
  leaf->setBaseColorMap(PhRef<PhTextureResource>(texture));
  leaf->setAlphaCutoff(0.5f);
  const Look looks[] = {
      {"leaf", leaf},
      {"pbr", pbr({0.9f, 0.3f, 0.2f, 1.0f})},
      {"unlit", unlit({0.9f, 0.5f, 0.2f, 1.0f})},
      {"glass", glass},
  };
  for (const auto &look : looks) {
    Stage placed, sent, empty;
    auto *node = placed.show(box(0.6f, 1.0f, 0.4f), look.material);
    node->transform().setPosition(place);
    node->transform().setScale({1.5f, 1.5f, 1.5f});
    PhParticleSettings s = still();
    s.size = PhVector2f(1.5f, 1.5f);
    sent.emitterNode->transform().setPosition(place);
    sent.send(s, box(0.6f, 1.0f, 0.4f), look.material);
    const PhImage expected = placed.render();
    EXPECT_LE(differing(expected, sent.render()), kEdges) << look.name;
    // And that is something, its shadow too.
    EXPECT_GT(differing(expected, empty.render()), 1000) << look.name;

    node->getComponent<PhMeshRendererComponent3d>()->setCastShadows(false);
    const PhImage unshaded = placed.render();
    EXPECT_GT(differing(expected, unshaded), 200) << look.name;
    sent.emitter->setCastShadows(false);
    EXPECT_LE(differing(unshaded, sent.render()), kEdges) << look.name;
  }
}

// Above all the mesh nodes, which are what a sun's shadow map covers.
TEST_F(PhParticleMeshRender, OneOverEverythingCastsItsShadow) {
  Stage stage(false);
  stage.emitterNode->transform().setPosition({0.0f, 2.5f, 0.0f});
  stage.send(still(), box(1.0f, 1.0f, 1.0f), nullptr);
  const PhImage shaded = stage.render();
  stage.emitter->setCastShadows(false);
  EXPECT_GT(differing(shaded, stage.render()), 200);
}

TEST_F(PhParticleMeshRender, LocalOnesTurnAndMirrorWithTheNode) {
  auto material = pbr({0.9f, 0.3f, 0.2f, 1.0f});
  material->setDoubleSided(false);
  Stage placed, sent;
  sent.emitter->setSpace(PhParticleSpace::Local);
  auto *node = placed.show(box(0.6f, 1.0f, 0.4f), material);
  for (auto *each : {node, sent.emitterNode}) {
    each->transform().setPosition({0.4f, 1.2f, 0.3f});
    each->transform().lookAt(PhVector3f(3.0f, 2.0f, -1.0f));
    each->transform().setScale({-1.0f, 1.5f, 0.8f});
  }
  sent.send(still(), box(0.6f, 1.0f, 0.4f), material);
  EXPECT_LE(differing(placed.render(), sent.render()), kEdges);
}

// The colour is the one the display shows, whether the material works in that
// or in light.
TEST_F(PhParticleMeshRender, TheirColourMultipliesTheMaterials) {
  const PhColor color(1.0f, 0.5f, 0.2f, 1.0f);
  const auto light = [](float shown) { return std::pow(shown, 2.2f); };
  Stage placed, sent;
  auto *node = placed.show(box(1.0f, 1.0f, 1.0f), unlit(color));
  node->transform().setPosition({0.0f, 1.0f, 0.0f});
  sent.emitterNode->transform().setPosition({0.0f, 1.0f, 0.0f});
  PhParticleSettings s = still();
  s.color = s.colorTo = color;
  sent.send(s, box(1.0f, 1.0f, 1.0f), unlit({1.0f, 1.0f, 1.0f, 1.0f}));
  EXPECT_LE(differing(placed.render(), sent.render()), kEdges);

  node->getComponent<PhMeshRendererComponent3d>()->setMaterialAt(
      0, pbr({light(color.r), light(color.g), light(color.b), 1.0f}));
  // White without a material, and the tint as much as the colour.
  s.color = s.colorTo = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  sent.send(s, box(1.0f, 1.0f, 1.0f), nullptr);
  sent.emitter->setTint(color);
  EXPECT_LE(differing(placed.render(), sent.render()), kEdges);
}

TEST_F(PhParticleMeshRender, AStretchedOneFliesFrontFirst) {
  auto material = pbr({0.9f, 0.3f, 0.2f, 1.0f});
  PhParticleSettings s = still();
  s.facing = PhParticleFacing::Stretched;
  s.stretch = 0.25f;
  s.speed = PhVector2f(2.0f, 2.0f);
  s.spread = 0.0f;
  Stage placed, sent;
  auto *node = placed.show(box(0.3f, 0.6f, 0.4f), material);
  node->transform().setPosition({0.2f, 1.0f, 0.0f});
  node->transform().lookAt(PhVector3f(10.0f, 1.0f, 0.0f));
  node->transform().setScale({1.0f, 1.0f, 1.5f});
  // An emitter's up is the way they set off: here +X.
  sent.emitterNode->transform().setPosition({-0.8f, 1.0f, 0.0f});
  sent.emitterNode->transform().setRotation(
      PhQuaternionf::fromTwoVectors(PhVector3f::UnitY(), PhVector3f::UnitX()));
  sent.send(s, box(0.3f, 0.6f, 0.4f), material);
  EXPECT_LE(differing(placed.render(), sent.render(), 6), 40);
}

namespace {

// Three rows of a matrix and a colour each.
std::vector<float> placementsOf(const PhParticleSystem &system) {
  const PhMeshPlacements placements = system.placements();
  std::vector<uint8_t> bytes;
  if (!placements || !placements.buffer->read(bytes))
    return {};
  std::vector<float> values(size_t(placements.count) * 16);
  std::memcpy(values.data(), bytes.data(), values.size() * sizeof(float));
  return values;
}

} // namespace

TEST_F(PhParticleMeshRender, TheyTurnAsTheySpinAndTheDeadAreGone) {
  PhParticleSettings s = still();
  s.burst = 300;
  s.lifetime = PhVector2f(0.2f, 1.0f);
  s.size = PhVector2f(0.5f, 0.5f);
  s.rotation = PhVector2f(0.0f, 360.0f);
  s.spin = PhVector2f(90.0f, 180.0f);
  Stage stage;
  stage.send(s, box(1.0f, 1.0f, 1.0f), nullptr);
  stage.emitter->setLoop(false);
  stage.scene.advanceContent(0.0);
  const auto &system = stage.emitter->system();
  const auto before = placementsOf(system);
  const size_t alive = system.read().size();
  ASSERT_GT(alive, 100u);
  ASSERT_LT(alive, 250u);
  size_t shown = 0;
  PhVector3f sum = PhVector3f::Zero();
  for (size_t at = 0; at < before.size(); at += 16) {
    Eigen::Matrix3f turned;
    for (int row = 0; row < 3; ++row)
      for (int column = 0; column < 3; ++column)
        turned(row, column) = before[at + size_t(row) * 4 + size_t(column)];
    if (turned.isZero(0.0f))
      continue;
    ++shown;
    // Turned, and neither bent nor mirrored.
    EXPECT_TRUE((turned * turned.transpose())
                    .isApprox(Eigen::Matrix3f::Identity() * 0.25f, 1e-4f));
    EXPECT_GT(turned.determinant(), 0.0f);
    sum += PhVector3f(Eigen::Vector3f(turned.col(2)));
  }
  EXPECT_EQ(shown, alive);
  // And not all one way.
  EXPECT_LT(sum.norm() / float(shown), 0.25f);

  // Held still they are not worked out again; a moment later they are.
  const uint64_t version = system.placementsVersion();
  stage.scene.advanceContent(1.0);
  EXPECT_EQ(system.placementsVersion(), version);
  EXPECT_EQ(placementsOf(system), before);
  stage.emitter->seek(0.55);
  stage.scene.advanceContent(0.0);
  EXPECT_NE(system.placementsVersion(), version);
  EXPECT_NE(placementsOf(system), before);
}

// As many as are seen through one another are drawn from the back.
TEST_F(PhParticleMeshRender, TheNearCoverTheFarWhereTheyBlend) {
  auto material = unlit({1.0f, 1.0f, 1.0f, 1.0f});
  material->setTransparent(true);
  PhParticleSettings s = still();
  s.color = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  s.colorTo = PhColor(0.0f, 1.0f, 0.0f, 1.0f);
  s.shape = PhParticleShape::Box;
  s.shapeSize = PhVector3f(0.0f, 0.0f, 4.0f);
  s.burst = 100;
  Stage stage;
  stage.camera->node()->transform().setPosition({0.0f, 1.0f, -6.0f});
  stage.camera->node()->transform().lookAt(PhVector3f(0.0f, 1.0f, 0.0f));
  stage.emitterNode->transform().setPosition({0.0f, 1.0f, 0.0f});
  stage.send(s, box(1.0f, 1.0f, 0.001f), material);
  // An Eigen::half is a number on ARM and its bits elsewhere: either way its
  // bits are these.
  const auto half = [](uint32_t bits) {
    return float(Eigen::numext::bit_cast<Eigen::half>(
        static_cast<uint16_t>(bits & 0xffff)));
  };
  for (int seed = 0; seed < 4; ++seed) {
    stage.emitter->setSeed(seed);
    const PhImage image = stage.render();
    const auto alive = stage.emitter->system().read();
    ASSERT_EQ(alive.size(), 100u);
    const auto near = std::ranges::min_element(
        alive, {}, [](const auto &particle) { return particle.position[2]; });
    const PhColor seen = image.getPixel(kSize / 2, kSize / 2);
    EXPECT_NEAR(seen.r, half(near->color[0]), 0.03f) << seed;
    EXPECT_NEAR(seen.g, half(near->color[0] >> 16), 0.03f) << seed;
  }
}

TEST_F(PhParticleMeshRender, TheyMayHaveTrailsToo) {
  PhParticleSettings s = still();
  s.speed = PhVector2f(2.0f, 2.0f);
  s.spread = 0.0f;
  s.size = PhVector2f(0.3f, 0.3f);
  Stage stage;
  stage.send(s, box(1.0f, 1.0f, 1.0f), nullptr, 0.8);
  const PhImage without = stage.render();
  s.trail = 0.5f;
  s.trailWidth = 1.0f;
  stage.asset->setSettings(s);
  const PhImage with = stage.render();
  // Under it, where only its trail is.
  const int behind = differing(without, with);
  EXPECT_GT(behind, 50);
  EXPECT_LT(behind, 1000);
  EXPECT_EQ(without.getPixel(kSize / 2, 40).r, with.getPixel(kSize / 2, 40).r);
}

// Each from where that same one was, though others were born and died since.
TEST_F(PhParticleMeshRender, MotionBlurIsThatOfANodeForEach) {
  Stage flying, placed;
  for (Stage *stage : {&flying, &placed}) {
    auto blur = std::make_shared<PhMotionBlurComponent3d>();
    blur->setShutterAngle(360.0f);
    blur->setMaxBlur(0.2f);
    stage->add("Blur")->addComponent(blur);
  }
  const auto drawAt = [](Stage &stage, double time) {
    stage.scene.advanceContent(time);
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(stage.scene.clearColor());
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(stage.scene) || !renderer.image())
      return PhImage();
    const PhImage &drawn = *renderer.image();
    PhImage image(drawn.width(), drawn.height(), PhPixelFormat::RGBA8);
    std::memcpy(image.data(), drawn.data(),
                static_cast<size_t>(drawn.width()) * drawn.height() * 4);
    return image;
  };
  const auto mesh = box(0.3f, 0.3f, 0.3f);
  const auto white = unlit({1.0f, 1.0f, 1.0f, 1.0f});
  PhParticleSettings s = still();
  s.burst = 0;
  s.rate = 90.0f;
  s.lifetime = PhVector2f(0.1f, 0.2f);
  s.speed = PhVector2f(9.0f, 9.0f);
  s.spread = 60.0f;
  flying.asset->setSettings(s);
  flying.asset->setMesh(PhRef<PhMesh3dResource>(mesh));
  flying.asset->setMaterial(PhRef<PhSurfaceMaterial3dResource>(white));
  flying.emitterNode->transform().setPosition({0.0f, 0.4f, 0.0f});

  flying.emitter->play();

  std::map<uint32_t, PhNode3d *> nodes; // by slot
  int stayed = 0, born = 0, gone = 0;
  PhImage drawn, expected;
  for (int step = 0; step <= 30; ++step) {
    const double time = 1.0 + step / 60.0;
    drawn = drawAt(flying, time);
    ASSERT_TRUE(drawn.isValid());
    const auto &system = flying.emitter->system();
    const std::vector<float> rows = placementsOf(system);
    const auto slots = system.slots();
    std::map<uint32_t, PhNode3d *> now;
    for (size_t i = 0; i * 16 < rows.size(); ++i) {
      const float *row = rows.data() + i * 16;
      if (row[0] == 0.0f)
        continue;
      const uint32_t slot = (slots.oldest + uint32_t(i)) % slots.count;
      const auto found = nodes.find(slot);
      stayed += found != nodes.end();
      born += found == nodes.end();
      auto *node =
          found != nodes.end() ? found->second : placed.show(mesh, white);
      node->transform().setPosition({row[3], row[7], row[11]});
      now[slot] = node;
    }
    for (const auto &[slot, node] : nodes)
      if (!now.contains(slot)) {
        node->setActive(false);
        ++gone;
      }
    nodes = std::move(now);
    expected = drawAt(placed, time);
    EXPECT_LE(differing(drawn, expected, 4), kEdges) << step;
  }
  EXPECT_GT(stayed, 100);
  EXPECT_GT(born, 20);
  EXPECT_GT(gone, 20);
}
