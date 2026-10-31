#include <PhCameraComponent3d.hpp>
#include <PhColor.hpp>
#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhMesh3dResource.hpp>
#include <PhMeshComponent3d.hpp>
#include <PhMeshRendererComponent3d.hpp>
#include <PhNode3d.hpp>
#include <PhPostProcessChain.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dRenderer.hpp>
#include <PhSkin3dResource.hpp>
#include <PhSkinComponent3d.hpp>
#include <PhUnlitMaterial3dResource.hpp>
#include <gtest/gtest.h>
#include <memory>

// What a skin bends is what is drawn: the scene deforms the mesh in its content
// phase, uploads it there, and every draw reads the deformed copy. And a node
// that mirrors (a negative scale) still shows its faces.
namespace {

class PhSkinnedMeshRender : public ::testing::Test {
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

bool PhSkinnedMeshRender::_engineReady = false;

// A unit square on the ground, facing up (wound out), every vertex held by
// joint 0 when `skinned`.
std::shared_ptr<PhMesh3dResource> square(bool skinned) {
  const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);
  const PhVector3f up(0.0f, 1.0f, 0.0f);
  std::vector<PhMesh3d::Vertex> vertices = {
      {PhVector3f(-0.5f, 0, -0.5f), up, white, PhVector2f::Zero()},
      {PhVector3f(-0.5f, 0, 0.5f), up, white, PhVector2f::Zero()},
      {PhVector3f(0.5f, 0, -0.5f), up, white, PhVector2f::Zero()},
      {PhVector3f(0.5f, 0, 0.5f), up, white, PhVector2f::Zero()},
  };
  const uint32_t indices[] = {0, 1, 2, 1, 3, 2};
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices), sizeof(indices)),
      6);
  if (skinned)
    mesh->setInfluences(std::vector<PhMesh3d::Influence>(4));
  auto resource = std::make_shared<PhMesh3dResource>();
  resource->setMesh(std::move(mesh));
  return resource;
}

std::shared_ptr<PhUnlitMaterial3dResource> green(bool doubleSided) {
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  material->setDoubleSided(doubleSided);
  return material;
}

struct SceneFixture {
  PhScene3d scene;

  SceneFixture() {
    auto *cameraNode = new PhNode3d("Camera");
    scene.getRootNode()->addChild(cameraNode);
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 6.0f, 0.01f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
  }

  PhNode3d *drawn(PhNode3d *parent, const std::string &name,
                  std::shared_ptr<PhMesh3dResource> mesh, bool doubleSided) {
    auto *node = parent->createChild(name);
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhSharedRef<PhMesh3dResource>(std::move(mesh)));
    node->addComponent(std::move(meshComp));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, green(doubleSided));
    node->addComponent(std::move(renderer));
    return node;
  }
};

// Where the green is in the picture: how many pixels, and their mean column.
struct Green {
  int count = 0;
  float column = 0.0f;
};

bool render(PhScene3d &scene, Green &out) {
  // What the runtime does each step before drawing: content, then skins.
  scene.updateContent();
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(scene) || !renderer.image())
    return false;
  const PhImage &image = *renderer.image();
  float columns = 0.0f;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x) {
      const PhColor c = image.getPixel(x, y);
      if (c.g > 0.5f && c.r < 0.2f && c.b < 0.2f) {
        ++out.count;
        columns += static_cast<float>(x);
      }
    }
  out.column = out.count ? columns / static_cast<float>(out.count) : 0.0f;
  return true;
}

} // namespace

TEST_F(PhSkinnedMeshRender, WhatTheBonesBendIsWhatIsDrawn) {
  SceneFixture fixture;
  auto *model = fixture.scene.getRootNode()->createChild("Model");
  auto *bone = model->createChild("Bone");
  auto *meshNode = fixture.drawn(model, "Mesh", square(true), true);
  auto skin = std::make_shared<PhSkin3dResource>();
  skin->setJoints({{"Bone", PhMatrix4f::Identity()}});
  auto skinComponent = std::make_shared<PhSkinComponent3d>();
  skinComponent->setSkin(PhSharedRef<PhSkin3dResource>(skin));
  skinComponent->setSkeleton(PhRef<PhNode3d>(model));
  meshNode->addComponent(skinComponent);

  Green before;
  if (!render(fixture.scene, before))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(before.count, 20);

  // The bone two units along X: the square goes with it, though its node
  // never moved.
  bone->transform().setPosition({2.0f, 0.0f, 0.0f});
  Green after;
  ASSERT_TRUE(render(fixture.scene, after));
  ASSERT_GT(after.count, 20) << skinComponent->getStatus();
  EXPECT_GT(std::abs(after.column - before.column), 5.0f)
      << "before " << before.column << ", after " << after.column;
  EXPECT_NEAR(after.count, before.count, before.count / 4);
}

TEST_F(PhSkinnedMeshRender, AMirroredNodeShowsItsFaces) {
  SceneFixture fixture;
  auto *upright = fixture.drawn(fixture.scene.getRootNode(), "Upright",
                                square(false), false);
  upright->transform().setPosition({-1.5f, 0.0f, 0.0f});
  auto *mirrored = fixture.drawn(fixture.scene.getRootNode(), "Mirrored",
                                 square(false), false);
  mirrored->transform().setPosition({1.5f, 0.0f, 0.0f});
  mirrored->transform().setScale(PhVector3f(-1.0f, 1.0f, 1.0f));

  Green both;
  if (!render(fixture.scene, both))
    GTEST_SKIP() << "offscreen render unavailable";
  // Turned over, its faces would be culled and only one square would show.
  upright->setActive(false);
  Green alone;
  ASSERT_TRUE(render(fixture.scene, alone));
  EXPECT_GT(alone.count, 20) << "the mirrored square was culled";
  EXPECT_NEAR(both.count, 2 * alone.count, alone.count / 4);
}
