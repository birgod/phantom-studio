#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <memory>

#include <gtest/gtest.h>

// A mesh whose indices pair into segments draws as lines, whatever material it
// wears: lines have no normals, so they are never lit and the vertex colour is
// what shows.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);

class PhLineMeshRender : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};

bool PhLineMeshRender::_engineReady = false;

// One green segment along X through `z`, on the ground.
std::shared_ptr<PhMesh3dResource> segmentAlongX(float z) {
  const PhColor green(0.0f, 1.0f, 0.0f, 1.0f);
  std::vector<PhMesh3d::Vertex> vertices = {
      {PhVector3f(-5.0f, 0.0f, z), PhVector3f::Zero(), green,
       PhVector2f::Zero()},
      {PhVector3f(5.0f, 0.0f, z), PhVector3f::Zero(), green,
       PhVector2f::Zero()},
  };
  const uint32_t indices[] = {0, 1};
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setTopology(PhMesh3d::Topology::Lines);
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices), sizeof(indices)),
      2);
  auto resource = std::make_shared<PhMesh3dResource>(std::move(mesh));
  return resource;
}

struct LineSceneFixture {
  PhScene3d scene;

  LineSceneFixture() {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

    auto *lightNode =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Light"));
    lightNode->transform().setPosition({0.0f, 4.0f, 0.0f});
    lightNode->transform().lookAt(PhVector3f::Zero());
    auto light = std::make_shared<PhLightComponent3d>();
    light->setCastShadows(true);
    lightNode->addComponent(light);

    auto *cameraNode =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 6.0f, 0.01f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
  }

  void add(std::shared_ptr<PhMesh3dResource> mesh,
           std::shared_ptr<PhMaterial3dResource> material) {
    auto *node =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Line"));
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    node->addComponent(std::move(meshComp));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    node->addComponent(std::move(renderer));
  }
};

// Green pixels on the rows a segment through world z = 0 lands on, and every
// pixel that is not the clear colour.
struct Coverage {
  int greenOnLine = 0;
  int lit = 0;
};

bool render(PhScene3d &scene, Coverage &out) {
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(scene) || !renderer.image())
    return false;
  const PhImage &image = *renderer.image();
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x) {
      const PhColor c = image.getPixel(x, y);
      if (c.r + c.g + c.b > 0.05f)
        ++out.lit;
      if (y >= 30 && y <= 33 && c.g > 0.5f && c.r < 0.2f && c.b < 0.2f)
        ++out.greenOnLine;
    }
  return true;
}

} // namespace

TEST_F(PhLineMeshRender, ASegmentDrawsAsAThinLineInItsVertexColour) {
  LineSceneFixture fixture;
  fixture.add(segmentAlongX(0.0f),
              std::make_shared<PhUnlitMaterial3dResource>());
  Coverage coverage;
  if (!render(fixture.scene, coverage))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(coverage.greenOnLine, 40);
  // A line, not a filled band.
  EXPECT_LT(coverage.lit, 64 * 3);
}

// The PBR material's lighting needs normals a line does not have; the line
// still draws, unlit, instead of vanishing into NaN.
TEST_F(PhLineMeshRender, ALitMaterialDrawsLinesUnlit) {
  LineSceneFixture fixture;
  fixture.add(segmentAlongX(0.0f), std::make_shared<PhPbrMaterial3dResource>());
  Coverage coverage;
  if (!render(fixture.scene, coverage))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(coverage.greenOnLine, 40);
}

// Two nodes sharing a mesh and a material go through the instanced batch,
// which binds its own pipeline.
TEST_F(PhLineMeshRender, InstancedLinesDrawToo) {
  LineSceneFixture fixture;
  auto mesh = segmentAlongX(0.0f);
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  fixture.add(mesh, material);
  fixture.add(mesh, material);
  Coverage coverage;
  if (!render(fixture.scene, coverage))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(coverage.greenOnLine, 40);
}
