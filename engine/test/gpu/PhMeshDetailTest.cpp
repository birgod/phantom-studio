#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuSettings.hpp>
#include <os/PhFile.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <settings/PhSettingsServer.hpp>

#include <chrono>
#include <cmath>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// A mesh of a model far away is drawn with fewer triangles
// (PhMesh3dResource::viewSeen), which nobody is to see.
namespace {

class PhMeshDetail : public ::testing::Test {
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
    // None are kept of a mesh that a test before this one had too.
    PhFile::removeAll("cache://mesh-levels");
  }
};

bool PhMeshDetail::_engineReady = false;

// 64 thousand triangles, 1 m across.
std::shared_ptr<PhMesh3dResource> ball(bool isOfAFile) {
  auto mesh = std::make_shared<PhMesh3dResource>();
  auto geometry = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 256, 128);
  if (isOfAFile)
    mesh->setMeshFromOwner(std::move(geometry));
  else
    mesh->setMesh(std::move(geometry));
  return mesh;
}

// By a camera with half a right angle to each side, `away` metres off.
uint32_t indicesSeen(const PhMesh3dResource &mesh, float away,
                     float pixels = 1.0f) {
  PhMatrix4f transform = PhMatrix4f::Zero();
  transform(0, 0) = transform(1, 1) = 1.0f;
  transform(2, 2) = transform(3, 2) = 1.0f;
  transform(3, 3) = away;
  return mesh.viewSeen(transform, 1000.0f, 1000.0f, pixels).mesh().indexCount();
}

void waitForLevels() {
  ASSERT_TRUE(
      PhEngine::instance().getSubsystem<PhResourceServer>().waitForLoads(
          std::chrono::seconds(60)));
}

} // namespace

TEST_F(PhMeshDetail, TheFurtherAwayTheCoarser) {
  const auto mesh = ball(true);
  const uint32_t all = mesh->indexCount();
  // Until they are made.
  EXPECT_EQ(indicesSeen(*mesh, 100.0f), all);
  waitForLevels();

  EXPECT_EQ(indicesSeen(*mesh, 0.6f), all);
  EXPECT_EQ(indicesSeen(*mesh, 0.2f), all) << "seen from inside";
  const uint32_t near = indicesSeen(*mesh, 10.0f);
  const uint32_t far = indicesSeen(*mesh, 100.0f);
  EXPECT_LT(near, all / 2);
  EXPECT_LT(far, near / 2);
  EXPECT_EQ(indicesSeen(*mesh, 100.0f, 0.0f), all);
  // What reads the mesh has all of it.
  EXPECT_EQ(mesh->view().mesh().indexCount(), all);
}

// As when a project is opened another time: not even its first picture has all
// of the triangles.
TEST_F(PhMeshDetail, WhatWasMadeOnceIsThereAtOnce) {
  uint32_t far = 0;
  {
    const auto mesh = ball(true);
    indicesSeen(*mesh, 100.0f);
    waitForLevels();
    far = indicesSeen(*mesh, 100.0f);
  }
  const auto again = ball(true);
  EXPECT_LT(far, again->indexCount());
  EXPECT_EQ(indicesSeen(*again, 100.0f), far);
}

// Another mesh the next moment, for all anyone knows.
TEST_F(PhMeshDetail, WhatIsNotOfAFileIsDrawnWhole) {
  const auto mesh = ball(false);
  EXPECT_EQ(indicesSeen(*mesh, 100.0f), mesh->indexCount());
  waitForLevels();
  EXPECT_EQ(indicesSeen(*mesh, 100.0f), mesh->indexCount());
}

TEST_F(PhMeshDetail, ThePictureIsTheSame) {
  PhScene3d scene;
  scene.setAmbientLight(PhColor(0.1f, 0.1f, 0.1f, 1.0f));
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const auto add = [&](std::shared_ptr<PhMesh3dResource> mesh,
                       const PhVector3f &at, float scale) {
    auto *node =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Thing"));
    node->transform().setPosition(at);
    node->transform().setScale({scale, scale, scale});
    auto component = std::make_shared<PhMeshComponent3d>();
    component->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    node->addComponent(std::move(component));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    node->addComponent(std::move(renderer));
  };
  const auto mesh = ball(true);
  add(mesh, {-1.5f, 1.0f, 0.0f}, 2.0f);
  add(mesh, {1.5f, 1.0f, 3.0f}, 2.0f);
  add(std::make_shared<PhMesh3dResource>(
          PhPrimitiveMesh3d::makePlaneGeometry(20.0f, 20.0f)),
      PhVector3f::Zero(), 1.0f);

  auto *sun = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Sun"));
  sun->transform().setPosition({5.0f, 10.0f, -5.0f});
  sun->transform().lookAt(PhVector3f::Zero());
  auto light = std::make_shared<PhLightComponent3d>();
  light->setLightType(PhLightComponent3d::LightType::Directional);
  light->setCastShadows(true);
  sun->addComponent(std::move(light));
  auto *eye = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
  eye->transform().setPosition({0.0f, 6.0f, -12.0f});
  eye->transform().lookAt(PhVector3f::Zero());
  auto camera = std::make_shared<PhCameraComponent3d>();
  camera->setPerspective(45.0f, 0.1f, 100.0f);
  camera->setResolution({512, 512});
  eye->addComponent(camera);
  scene.setRuntimeCamera(camera.get());

  constexpr int kSize = 256;
  PhScene3dRenderer renderer;
  renderer.setSize(kSize, kSize);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  // How bright each pixel is; none where nothing can be drawn.
  const auto drawn = [&] {
    std::vector<float> pixels;
    if (renderer.render(scene) && renderer.image())
      for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x)
          pixels.push_back(renderer.image()->getPixel(x, y).r);
    return pixels;
  };
  if (drawn().empty())
    GTEST_SKIP() << "offscreen render unavailable";
  waitForLevels();
  ASSERT_LT(mesh->viewSeen(camera->viewProjectionMatrix() *
                               scene.rootNode()->getChild(0)->worldMatrix(),
                           kSize, kSize, 1.0f)
                .mesh()
                .indexCount(),
            mesh->indexCount() / 4);

  auto *settings = PhSettingsServer::section<PhGpuSettings>();
  ASSERT_NE(settings, nullptr);
  const auto coarse = drawn();
  settings->meshError = 0.0f;
  const auto whole = drawn();
  settings->meshError = 1.0f;
  ASSERT_EQ(coarse.size(), size_t(kSize) * kSize);
  ASSERT_EQ(whole.size(), coarse.size());
  double sum = 0.0;
  int differ = 0;
  for (size_t i = 0; i < whole.size(); ++i) {
    const float off = std::abs(coarse[i] - whole[i]);
    sum += off;
    differ += off > 0.1f;
  }
  EXPECT_GT(sum, 0.0) << "it is not another mesh at all";
  EXPECT_LT(sum / (kSize * kSize), 0.002);
  EXPECT_LT(differ, kSize * kSize / 200);
}