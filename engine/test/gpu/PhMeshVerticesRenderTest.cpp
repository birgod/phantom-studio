#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <render/PhGpuPoints.hpp>
#include <render/PhMeshSurfaceTable.hpp>
#include <render/PhMeshVertices.hpp>
#include <render/PhPointOps.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// A mesh's vertices on the GPU take less room where they lose nothing by it
// (PhMeshVertexLayout), and nobody is to see which it is.
namespace {

using Vertex = PhMesh3d::Vertex;
using Layout = PhMeshVertexLayout;

std::shared_ptr<PhMesh3d> meshOf(const std::vector<Vertex> &vertices) {
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(Vertex)),
      static_cast<uint32_t>(vertices.size()));
  return mesh;
}

// A metre across, of many colours, with second texture coordinates.
std::shared_ptr<PhMesh3d> painted(Layout layout) {
  const auto ball = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 48, 32);
  std::vector<Vertex> vertices(ball->vertices().begin(),
                               ball->vertices().end());
  std::vector<PhVector2f> second;
  uint32_t number = 0;
  for (Vertex &vertex : vertices) {
    number = number * 1103515245u + 12345u;
    const auto share = [&](int shift) {
      return static_cast<float>((number >> shift) & 0xff) / 255.0f;
    };
    vertex.color = PhColor(share(8), share(14), share(20), 1.0f);
    second.emplace_back(vertex.texCoord.x() * 3.0f, vertex.texCoord.y());
  }
  // Which no triangle has.
  if (layout == Layout::Full) {
    vertices.push_back(vertices.front());
    vertices.back().color.r = 1.5f;
    second.push_back(second.front());
  }
  auto mesh = meshOf(vertices);
  mesh->setIndexData(ball->indexData(), ball->indexCount());
  mesh->setSecondTexCoords(std::move(second));
  return mesh;
}

class PhMeshVerticesRender : public ::testing::Test {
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

bool PhMeshVerticesRender::_engineReady = false;

} // namespace

TEST(PhMeshVertices, PackedTheyAreAsTheyWere) {
  const auto mesh = painted(Layout::Packed);
  const auto packed = phPackMeshVertices(*mesh);
  ASSERT_TRUE(packed);
  const auto vertices = mesh->vertices();
  ASSERT_EQ(packed->size(), vertices.size() * 32);
  for (size_t i = 0; i < vertices.size(); ++i) {
    PhPackedMeshVertex is;
    std::memcpy(&is, packed->data() + i * sizeof(is), sizeof(is));
    const Vertex &was = vertices[i];
    ASSERT_EQ(is.position, was.position);
    ASSERT_EQ(is.texCoord, was.texCoord);
    const float color[] = {was.color.r, was.color.g, was.color.b, was.color.a};
    for (int c = 0; c < 4; ++c)
      ASSERT_EQ(static_cast<float>(is.color[c]) / 255.0f, color[c]);
    for (int axis = 0; axis < 3; ++axis)
      ASSERT_NEAR(static_cast<float>(is.normal[axis]) / 32767.0f,
                  was.normal[axis], 2e-5f);
  }
}

TEST(PhMeshVertices, WhatWouldBeLostIsNotPacked) {
  Vertex plain{};
  plain.normal = {0.0f, -1.0f, 0.0f};
  plain.color = PhColor(1.0f, 0.0f, 128.0f / 255.0f, 1.0f);
  EXPECT_TRUE(phPackMeshVertices(*meshOf({plain})));
  Vertex facing = plain;
  facing.normal = PhVector3f::Zero();
  EXPECT_TRUE(phPackMeshVertices(*meshOf({facing}))) << "none, which it stays";

  const auto isPacked = [&](const PhVector3f &normal, const PhColor &color) {
    Vertex other = plain;
    other.normal = normal;
    other.color = color;
    return phPackMeshVertices(*meshOf({plain, other})).has_value();
  };
  const PhVector3f up(0.0f, 1.0f, 0.0f);
  constexpr float kNone = std::numeric_limits<float>::quiet_NaN();
  EXPECT_TRUE(isPacked(up, PhColor(0.0f, 0.0f, 0.0f, 0.0f)));
  EXPECT_FALSE(isPacked(up, PhColor(1.5f, 1.0f, 1.0f, 1.0f)));
  EXPECT_FALSE(isPacked(up, PhColor(1.0f, -0.1f, 1.0f, 1.0f)));
  EXPECT_FALSE(isPacked(up, PhColor(1.0f, 1.0f, 0.5f, 1.0f)));
  EXPECT_FALSE(isPacked(up, PhColor(1.0f, 1.0f, 1.0f, 0.3f)));
  EXPECT_FALSE(isPacked(up, PhColor(kNone, 1.0f, 1.0f, 1.0f)));
  EXPECT_FALSE(isPacked({0.0f, 3.0f, 0.0f}, plain.color));
  EXPECT_FALSE(isPacked({0.0f, 0.01f, 0.0f}, plain.color));
  EXPECT_FALSE(isPacked({kNone, 0.0f, 0.0f}, plain.color));
}

TEST_F(PhMeshVerticesRender, TheBufferIsAsLargeAsItHasToBe) {
  const auto check = [](PhMesh3dResource &mesh, Layout layout, uint32_t bytes) {
    const auto view = mesh.view();
    ASSERT_TRUE(view.vertexBuffer());
    EXPECT_EQ(view.vertexLayout(), layout);
    EXPECT_EQ(view.vertexBuffer()->size(), mesh.vertexCount() * bytes);
  };
  PhMesh3dResource packed(painted(Layout::Packed));
  check(packed, Layout::Packed, 32);
  PhMesh3dResource full(painted(Layout::Full));
  check(full, Layout::Full, 48);
  // A skin's shader writes PhMesh3d::Vertex.
  PhMesh3dResource written(painted(Layout::Packed));
  written.setGpuWritable(true);
  check(written, Layout::Full, 48);
}

TEST_F(PhMeshVerticesRender, ThePictureIsTheSame) {
  constexpr int kSize = 256;
  PhScene3d scene;
  scene.setAmbientLight(PhColor(0.2f, 0.2f, 0.2f, 1.0f));

  auto stripes = std::make_shared<PhImage>(8, 8, PhImage::Format::RGBA8);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x)
      stripes->setPixel(x, y,
                        PhColor(1.0f, 1.0f, 1.0f, x % 4 < 2 ? 1.0f : 0.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(stripes);
  texture->prepareGpuResources();

  std::vector<PhMeshComponent3d *> shapes;
  const auto add = [&](const PhVector3f &at,
                       std::shared_ptr<PhMaterial3dResource> material) {
    auto *node = scene.rootNode()->createChild("Thing");
    node->transform().setPosition(at);
    auto shape = std::make_shared<PhMeshComponent3d>();
    shapes.push_back(shape.get());
    node->addComponent(std::move(shape));
    auto look = std::make_shared<PhMeshRendererComponent3d>();
    look->setMaterialAt(0, std::move(material));
    node->addComponent(std::move(look));
  };
  add({-1.8f, 0.6f, 0.0f}, std::make_shared<PhPbrMaterial3dResource>());
  add({-0.6f, 0.6f, 0.0f}, std::make_shared<PhUnlitMaterial3dResource>());
  // With holes, by each of the sets.
  for (const int set : {0, 1}) {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColorMap(PhRef<PhTextureResource>(texture));
    material->setAlphaCutoff(0.5f);
    material->setUvSet(set);
    add({0.6f + 1.2f * float(set), 0.6f, 0.0f}, std::move(material));
  }
  auto glass = std::make_shared<PhPbrMaterial3dResource>();
  glass->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 0.5f));
  glass->setTransparent(true);
  add({0.0f, 1.6f, 0.0f}, std::move(glass));

  auto *floor = scene.rootNode()->createChild("Floor");
  auto plane = std::make_shared<PhMeshComponent3d>();
  plane->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(10.0f, 10.0f))));
  floor->addComponent(std::move(plane));
  auto look = std::make_shared<PhMeshRendererComponent3d>();
  look->setMaterialAt(0, std::make_shared<PhPbrMaterial3dResource>());
  floor->addComponent(std::move(look));

  auto *sun = scene.rootNode()->createChild("Sun");
  sun->transform().setPosition({2.0f, 6.0f, -3.0f});
  sun->transform().lookAt(PhVector3f::Zero());
  auto light = std::make_shared<PhLightComponent3d>();
  light->setLightType(PhLightComponent3d::LightType::Directional);
  light->setCastShadows(true);
  sun->addComponent(std::move(light));
  auto *eye = scene.rootNode()->createChild("Eye");
  eye->transform().setPosition({0.0f, 2.2f, -4.0f});
  eye->transform().lookAt({0.0f, 0.7f, 0.0f});
  auto camera = std::make_shared<PhCameraComponent3d>();
  camera->setPerspective(60.0f, 0.1f, 100.0f);
  camera->setResolution({kSize, kSize});
  eye->addComponent(camera);
  scene.setRuntimeCamera(camera.get());

  PhScene3dRenderer renderer;
  renderer.setSize(kSize, kSize);
  // The way FXAA blurs a pixel can turn on a single step of its colour, and
  // makes many steps of it among colours such as these.
  renderer.postProcess().setFxaaEnabled(false);
  const auto drawn = [&](std::array<Layout, 2> layouts) {
    // One after the other, so that each kind follows the other as well.
    for (size_t i = 0; i < shapes.size(); ++i)
      shapes[i]->setMesh(PhRef<PhMesh3dResource>(
          std::make_shared<PhMesh3dResource>(painted(layouts[i % 2]))));
    std::vector<uint8_t> bytes;
    if (renderer.render(scene) && renderer.image()) {
      const PhImage &image = *renderer.image();
      bytes.assign(image.data(), image.data() + size_t(kSize) * kSize *
                                                    image.bytesPerPixel());
    }
    return bytes;
  };
  for (const auto mode : {PhShadingMode::Full, PhShadingMode::Simple,
                          PhShadingMode::Wireframe, PhShadingMode::Solid}) {
    renderer.setShadingMode(mode);
    const auto full = drawn({Layout::Full, Layout::Full});
    if (full.empty())
      GTEST_SKIP() << "offscreen render unavailable";
    const auto [darkest, brightest] = std::ranges::minmax(full);
    EXPECT_GT(brightest - darkest, 100);
    for (const auto &layouts : {std::array{Layout::Packed, Layout::Packed},
                                std::array{Layout::Packed, Layout::Full},
                                std::array{Layout::Full, Layout::Packed}}) {
      const auto other = drawn(layouts);
      ASSERT_EQ(other.size(), full.size());
      int most = 0, differ = 0;
      for (size_t i = 0; i < full.size(); ++i) {
        const int off = std::abs(int(full[i]) - int(other[i]));
        most = std::max(most, off);
        differ += off > 0;
      }
      // A normal is off by a 65535th, which the edge of a highlight tells, and
      // that of a shadow: how much room a surface needs before it shadows
      // itself goes by its normal, so one of the nine places looked at may
      // turn (phPastThings). It is few that do.
      EXPECT_LE(most, 255 / 9) << "shading mode " << int(mode);
      EXPECT_LT(differ, 50) << "shading mode " << int(mode);
    }
  }
}

TEST_F(PhMeshVerticesRender, PointsOnItAreTheSame) {
  const auto made = [](Layout layout, bool isOnSurface) {
    const PhMesh3dResource mesh(painted(layout));
    const auto view = mesh.view();
    PhMeshSurfaceTable table;
    PhPointOps::MeshSource source;
    source.vertices = view.vertexBuffer();
    source.vertexLayout = view.vertexLayout();
    EXPECT_EQ(source.vertexLayout, layout);
    if (isOnSurface && table.update(mesh.mesh())) {
      source.triangles = table.buffer();
      source.available = table.triangleCount();
    } else {
      source.available = mesh.vertexCount();
    }
    source.count = 1000;
    source.bounds = mesh.localBounds();
    const auto points = PhPointOps::fromMesh(source);
    return points ? points->read() : std::vector<PhGpuPoint>();
  };
  for (const bool isOnSurface : {false, true}) {
    const auto full = made(Layout::Full, isOnSurface);
    const auto packed = made(Layout::Packed, isOnSurface);
    ASSERT_EQ(full.size(), 1000u);
    ASSERT_EQ(packed.size(), full.size());
    for (size_t i = 0; i < full.size(); ++i) {
      for (int axis = 0; axis < 3; ++axis)
        ASSERT_EQ(packed[i].position[axis], full[i].position[axis]);
      for (int c = 0; c < 4; ++c) {
        ASSERT_NEAR(packed[i].color[c], full[i].color[c], 2.0f / 255.0f);
        ASSERT_NEAR(packed[i].rotation[c], full[i].rotation[c], 2e-3f);
      }
    }
  }
}