#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhGpuPoints.hpp>
#include <render/PhLiquidSurface.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// The one surface round a liquid's particles: the mesh the GPU makes, read
// back, and the picture of it.
namespace {

using Vertex = PhMesh3d::Vertex;
using Making = PhLiquidSurface::Making;
using V = Eigen::Vector3f;

constexpr float kSpacing = 0.05f;

class PhLiquidSurfaceTest : public ::testing::Test {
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

bool PhLiquidSurfaceTest::_engineReady = false;

std::vector<V> lattice(int x, int y, int z) {
  std::vector<V> all;
  for (int k = 0; k < z; ++k)
    for (int j = 0; j < y; ++j)
      for (int i = 0; i < x; ++i)
        all.push_back((V(i, j, k) - 0.5f * V(x - 1, y - 1, z - 1)) * kSpacing);
  return all;
}

bool make(PhLiquidSurface &surface, const std::vector<V> &at,
          Making making = {}) {
  auto *device = PhEngine::instance().findSubsystem<PhGpuServer>()->device();
  std::vector<PhGpuPoint> points(at.size());
  for (size_t i = 0; i < at.size(); ++i)
    for (int axis = 0; axis < 3; ++axis)
      points[i].position[axis] = at[i][axis];
  const auto count = static_cast<uint32_t>(points.size());
  const auto buffer = PhGpuPoints::newBuffer(count);
  if (!buffer || !buffer->update(PhByteArray(
                     reinterpret_cast<const uint8_t *>(points.data()),
                     points.size() * sizeof(PhGpuPoint))))
    return false;
  making.points = buffer.get();
  making.count = count;
  making.spacing = kSpacing;
  const auto commands = device->acquireCommandBuffer();
  return commands && surface.make(*commands, making) && commands->submit(true);
}

std::vector<Vertex> meshOf(const std::vector<V> &at, Making making = {}) {
  PhLiquidSurface surface;
  EXPECT_TRUE(make(surface, at, making));
  return surface.read();
}

V placeOf(const Vertex &vertex) { return vertex.position.toEigen(); }

// What it holds, by its faces: the same as it has room for only where they are
// all turned outwards and none is missing.
float volumeOf(const std::vector<Vertex> &mesh, const V &from = V::Zero()) {
  double sum = 0.0;
  for (size_t i = 0; i + 3 < mesh.size(); i += 4) {
    const V a = placeOf(mesh[i]) - from, b = placeOf(mesh[i + 1]) - from,
            c = placeOf(mesh[i + 2]) - from, d = placeOf(mesh[i + 3]) - from;
    sum += a.dot(b.cross(c)) + a.dot(c.cross(d));
  }
  return static_cast<float>(sum / 6.0);
}

// How many sides of a face are not the side of another that goes the other way.
int openSides(const std::vector<Vertex> &mesh) {
  using Place = std::array<int64_t, 3>;
  const auto key = [](const Vertex &vertex) {
    const V p = placeOf(vertex) / kSpacing * 1000.0f;
    return Place{std::llround(p.x()), std::llround(p.y()), std::llround(p.z())};
  };
  std::map<std::pair<Place, Place>, int> sides;
  for (size_t i = 0; i + 3 < mesh.size(); i += 4)
    for (size_t j = 0; j < 4; ++j) {
      const Place from = key(mesh[i + j]), to = key(mesh[i + (j + 1) % 4]);
      if (from == to)
        continue;
      ++sides[{from, to}];
      --sides[{to, from}];
    }
  int open = 0;
  for (const auto &[side, times] : sides)
    open += times > 0 ? times : 0;
  return open;
}

bool same(const std::vector<Vertex> &a, const std::vector<Vertex> &b) {
  return a.size() == b.size() &&
         std::memcmp(a.data(), b.data(), a.size() * sizeof(Vertex)) == 0;
}

} // namespace

TEST_F(PhLiquidSurfaceTest, OneByItselfIsABall) {
  // Evened out it is as large.
  Making making;
  making.smoothing = 4;
  making.detail = 0.3f;
  const V at(0.013f, 0.021f, -0.007f);
  const auto mesh = meshOf({at}, making);
  ASSERT_GT(mesh.size(), 100u);
  for (const Vertex &vertex : mesh) {
    const V out = placeOf(vertex) - at;
    EXPECT_NEAR(out.norm(), 0.62f * kSpacing, 0.06f * kSpacing);
    EXPECT_GT(out.normalized().dot(vertex.normal.toEigen()), 0.9f);
    EXPECT_NEAR(vertex.texCoord.x(), vertex.position.x(), 1e-6f);
    EXPECT_NEAR(vertex.texCoord.y(), vertex.position.z(), 1e-6f);
  }
  EXPECT_EQ(openSides(mesh), 0);
  // As much as one particle stands for.
  const float share = std::pow(kSpacing, 3.0f);
  EXPECT_NEAR(volumeOf(mesh, at), share, 0.25f * share);
}

// However fine it is made, it holds what the particles stand for, and is level.
TEST_F(PhLiquidSurfaceTest, StillWaterIsLevelAndLosesNothing) {
  const auto block = lattice(24, 12, 24);
  const float holds = float(block.size()) * std::pow(kSpacing, 3.0f);
  const float top = 6.0f * kSpacing;
  for (const float detail : {0.35f, 0.5f, 0.8f}) {
    SCOPED_TRACE(detail);
    Making making;
    making.detail = detail;
    const auto mesh = meshOf(block, making);
    EXPECT_EQ(openSides(mesh), 0);
    EXPECT_NEAR(volumeOf(mesh) / holds, 1.0f, 0.06f);
    int seen = 0;
    for (const Vertex &vertex : mesh) {
      const V p = placeOf(vertex);
      if (p.y() < 0.0f ||
          std::max(std::abs(p.x()), std::abs(p.z())) > 9.0f * kSpacing)
        continue;
      ++seen;
      EXPECT_NEAR(p.y(), top, 0.15f * kSpacing);
      EXPECT_GT(vertex.normal.y(), 0.98f);
    }
    EXPECT_GT(seen, 500);
  }
}

TEST_F(PhLiquidSurfaceTest, TheSameParticlesGiveTheSameMesh) {
  std::mt19937 random(7);
  std::uniform_real_distribution<float> place(-0.6f, 0.6f);
  std::vector<V> at(6000);
  for (V &each : at)
    each = V(place(random), 0.4f * place(random), place(random));
  const auto first = meshOf(at);
  ASSERT_GT(first.size(), 10000u);
  EXPECT_EQ(openSides(first), 0);
  EXPECT_TRUE(same(first, meshOf(at)));
  // In another order, and with others that are not shown.
  std::ranges::shuffle(at, random);
  EXPECT_TRUE(same(first, meshOf(at)));
  // The grid it is worked out in does not move with what it is about.
  Making aside;
  aside.about = PhVector3f(0.02f, -0.01f, 0.03f);
  EXPECT_TRUE(same(first, meshOf(at, aside)));
}

// No larger grid between them, and nothing halfway.
TEST_F(PhLiquidSurfaceTest, FarApartEachHasItsOwn) {
  const V one(-5.0f, 0.0f, 0.0f), other(5.0f, 3.0f, -4.0f);
  std::vector<V> at{one, other, V(0.0f, 0.0f, 0.0f),
                    V(2.9f * kSpacing, 0.0f, 0.0f),
                    // Beyond the grid.
                    V(100.0f, 0.0f, 0.0f), V(0.0f, -1e9f, 0.0f)};
  Making making;
  making.smoothing = 1;
  const auto mesh = meshOf(at, making);
  EXPECT_EQ(openSides(mesh), 0);
  std::array<int, 4> near{};
  for (const Vertex &vertex : mesh) {
    bool found = false;
    for (size_t i = 0; i < near.size(); ++i)
      if ((placeOf(vertex) - at[i]).norm() < kSpacing) {
        ++near[i];
        found = true;
      }
    EXPECT_TRUE(found) << placeOf(vertex).transpose();
  }
  for (const int count : near)
    EXPECT_GT(count, 40);
}

TEST_F(PhLiquidSurfaceTest, WithoutParticlesThereIsNone) {
  PhLiquidSurface surface;
  EXPECT_FALSE(surface.mesh());
  EXPECT_FALSE(surface.make(*PhEngine::instance()
                                 .findSubsystem<PhGpuServer>()
                                 ->device()
                                 ->acquireCommandBuffer(),
                            {}));
  EXPECT_TRUE(meshOf({V(1e6f, 0.0f, 0.0f)}).empty());
}

// More drops than there is room for leave holes, and it says so.
TEST_F(PhLiquidSurfaceTest, ItSaysWhenThereIsTooMuch) {
  std::mt19937 random(3);
  std::uniform_real_distribution<float> place(-5.0f, 5.0f);
  std::vector<V> at(20000);
  for (V &each : at)
    each = V(place(random), place(random), place(random));
  PhLiquidSurface surface;
  for (int i = 0; i < 3; ++i) {
    ASSERT_TRUE(make(surface, at));
  }
  EXPECT_TRUE(surface.isOverflowing());
  EXPECT_LE(surface.read().size(), 1048576u * 4);
  const auto block = lattice(20, 10, 20);
  for (int i = 0; i < 3; ++i) {
    ASSERT_TRUE(make(surface, block));
  }
  EXPECT_FALSE(surface.isOverflowing());
}

namespace {

constexpr int kSize = 160;

// A box of water a metre each way in front of a camera, with a floor below.
struct Pool {
  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhParticleResource> kind;
  std::shared_ptr<PhParticleComponent3d> water;
  std::shared_ptr<PhLightComponent3d> sun;

  explicit Pool(std::shared_ptr<PhSurfaceMaterial3dResource> material) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    camera = std::make_shared<PhCameraComponent3d>();
    auto *eye = add("Camera");
    eye->addComponent(camera);
    eye->transform().setPosition({0.0f, 0.0f, 4.0f});
    eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
    camera->setResolution({kSize, kSize});
    camera->setOrthographic(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f);
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    scene.setRuntimeCamera(camera.get());
    sun = std::make_shared<PhLightComponent3d>();
    sun->setIntensity(0.0f);
    add("Sun")->addComponent(sun);

    PhParticleSettings s;
    s.rate = 0.0f;
    s.burst = s.maxParticles = 8000;
    s.lifetime = PhVector2f(100.0f, 100.0f);
    s.shape = PhParticleShape::Box;
    s.shapeSize = PhVector3f(1.0f, 1.0f, 1.0f);
    s.speed = PhVector2f(0.0f, 0.0f);
    s.size = PhVector2f(kSpacing, kSpacing);
    s.matter = PhParticleMatter::Liquid;
    s.liquidSpacing = kSpacing;
    s.liquidSurface = true;
    kind = std::make_shared<PhParticleResource>();
    kind->setSettings(s);
    kind->setMaterial(PhRef<PhSurfaceMaterial3dResource>(material));
    water = std::make_shared<PhParticleComponent3d>();
    water->setParticles(PhRef<PhParticleResource>(kind));
    add("Water")->addComponent(water);
    water->seek(0.1);
  }
  PhNode3d *add(const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }
  void box(const PhVector3f &sides, const PhVector3f &at,
           std::shared_ptr<PhMaterial3dResource> material) {
    auto *node = add("Box");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(sides.x(), sides.y(), sides.z()))));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    node->addComponent(renderer);
    node->transform().setPosition(at);
  }
  PhImage draw() {
    scene.advanceContent(1.0 / 60.0);
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(scene.clearColor());
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(scene, *camera) || !renderer.image())
      return {};
    const PhImage &drawn = *renderer.image();
    PhImage image(drawn.width(), drawn.height(), PhPixelFormat::RGBA8);
    std::memcpy(image.data(), drawn.data(), size_t(kSize) * kSize * 4);
    return image;
  }
};

const uint8_t *at(const PhImage &image, int x, int y) {
  return image.data() + (size_t(y) * kSize + x) * 4;
}

std::shared_ptr<PhUnlitMaterial3dResource> plain(const PhColor &color) {
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(color);
  return material;
}

} // namespace

// Of its material, solid and as large as the water; each particle by itself
// is not there.
TEST_F(PhLiquidSurfaceTest, ItIsDrawnWithTheMaterial) {
  Pool pool(plain(PhColor(1.0f, 0.0f, 0.0f, 1.0f)));
  pool.box({4.0f, 4.0f, 0.1f}, {0.0f, 0.0f, -2.0f},
           plain(PhColor(0.0f, 0.0f, 1.0f, 1.0f)));
  const PhImage image = pool.draw();
  ASSERT_TRUE(image.isValid());
  // Software Vulkan reads the middle of a pixel with a trace of the one beside
  // it, and near black a trace is a step or two.
  constexpr int kRounding = 4;
  // How many there are of each other colour, and where the first of them is.
  std::map<std::array<int, 4>, std::pair<int, std::array<int, 2>>> others;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      const uint8_t *pixel = at(image, x, y);
      const bool isRed = pixel[0] == 255 && pixel[2] <= kRounding;
      const bool isBlue = pixel[2] == 255 && pixel[0] <= kRounding;
      if (!isRed && !isBlue)
        ++others
              .try_emplace({pixel[0], pixel[1], pixel[2], pixel[3]}, 0,
                           std::array{x, y})
              .first->second.first;
      const float across = std::max(std::abs(x + 0.5f - 0.5f * kSize),
                                    std::abs(y + 0.5f - 0.5f * kSize)) /
                           (0.5f * kSize);
      if (across < 0.4f) {
        EXPECT_EQ(int(pixel[0]), 255) << x << ", " << y;
      } else if (across > 0.65f) {
        EXPECT_EQ(int(pixel[2]), 255) << x << ", " << y;
      }
    }
  EXPECT_TRUE(others.empty()) << testing::PrintToString(others);
  EXPECT_FALSE(pool.water->drawsInPass(PhRender3dPass::Transparent));
}

// It throws a shadow, unless it is told not to, and is lit from outside.
TEST_F(PhLiquidSurfaceTest, ItIsLitAndThrowsAShadow) {
  auto pbr = std::make_shared<PhPbrMaterial3dResource>();
  pbr->setBaseColor(PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  Pool pool(pbr);
  auto wall = std::make_shared<PhPbrMaterial3dResource>();
  wall->setBaseColor(PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  pool.box({4.0f, 4.0f, 0.1f}, {0.0f, 0.0f, -2.0f}, wall);
  pool.sun->setLightType(PhLightComponent3d::LightType::Directional);
  pool.sun->setIntensity(2.0f);
  pool.sun->setCastShadows(true);
  // From in front and aside: the shadow is on the wall beyond the other side,
  // which is the picture's left.
  pool.sun->node()->transform().setPosition({-0.9f, 0.0f, 2.0f});
  pool.sun->node()->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
  const PhImage with = pool.draw();
  pool.water->setCastShadows(false);
  const PhImage without = pool.draw();
  ASSERT_TRUE(with.isValid() && without.isValid());
  const int y = kSize / 2, shaded = kSize / 2 - int(0.8f * kSize / 2);
  EXPECT_GT(int(at(with, kSize / 2, y)[0]), 60);
  EXPECT_LT(int(at(with, shaded, y)[0]), 20);
  EXPECT_GT(int(at(without, shaded, y)[0]), 60);
}

// As water: what is behind it is seen through it, once and bent.
TEST_F(PhLiquidSurfaceTest, WaterIsSeenThrough) {
  auto clear = std::make_shared<PhPbrMaterial3dResource>();
  clear->setTransmissionWeight(1.0f);
  clear->setSpecularRoughness(0.0f);
  Pool pool(clear);
  pool.box({4.0f, 4.0f, 0.1f}, {0.0f, 0.0f, -2.0f},
           plain(PhColor(0.0f, 1.0f, 0.0f, 1.0f)));
  EXPECT_TRUE(pool.water->drawsInPass(PhRender3dPass::Transparent));
  EXPECT_FALSE(pool.water->drawsInPass(PhRender3dPass::Opaque));
  const PhImage image = pool.draw();
  EXPECT_TRUE(pool.water->readsSceneColor());
  ASSERT_TRUE(image.isValid());
  const uint8_t *middle = at(image, kSize / 2, kSize / 2);
  EXPECT_GT(int(middle[1]), 200);
  EXPECT_LT(int(middle[0]), 30);
  // In one order, whatever thread was first.
  const PhImage again = pool.draw();
  EXPECT_EQ(std::memcmp(image.data(), again.data(), size_t(kSize) * kSize * 4),
            0);
}
