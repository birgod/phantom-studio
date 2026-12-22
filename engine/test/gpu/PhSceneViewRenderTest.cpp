#include <PhEngine.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>

#include <memory>

#include <gtest/gtest.h>

// Which components a view of a scene draws, in which pass, and what they are
// handed.
namespace {

class PhSceneViewRender : public ::testing::Test {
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
    camera = std::make_shared<PhCameraComponent3d>();
    camera->setResolution({32, 32});
    scene.rootNode()
        ->addChild(std::make_unique<PhNode3d>("Camera"))
        ->addComponent(camera);
    scene.setRuntimeCamera(camera.get());
    renderer.setSize(32, 32);
  }

  template <typename T> std::shared_ptr<T> add(bool editorNode = false) {
    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Node"));
    if (editorNode)
      node->setFlag(PhNodeFlag::EditorOnly);
    auto component = std::make_shared<T>();
    node->addComponent(component);
    return component;
  }

  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  PhScene3dRenderer renderer;
};

bool PhSceneViewRender::_engineReady = false;

class Counter : public PhComponent3d {
public:
  int drawn = 0;
  void render3d(const PhRender3dContext &) override { ++drawn; }
};

class DepthReader : public PhComponent3d {
public:
  bool reads = true;
  int prepared = 0;
  int drawn = 0;
  int withDepth = 0;
  bool drawsInPass(PhRender3dPass pass) const override {
    return pass == PhRender3dPass::Transparent;
  }
  void prepareView3d(const PhRender3dContext &context) override {
    ++prepared;
    EXPECT_FALSE(context.sceneDepth);
  }
  bool readsSceneDepth() const override { return reads; }
  void render3d(const PhRender3dContext &context) override {
    ++drawn;
    EXPECT_EQ(prepared, drawn);
    withDepth += context.sceneDepth && context.sceneDepth->isValid();
  }
};

} // namespace

TEST_F(PhSceneViewRender, WhatIsForTheEditorIsDrawnOnlyThere) {
  auto shown = add<Counter>();
  auto onEditorNode = add<Counter>(true);
  auto forEditor = add<Counter>();
  forEditor->setFlag(PhComponentFlag::EditorOnly);

  ASSERT_TRUE(renderer.render(scene));
  EXPECT_EQ(shown->drawn, 1);
  EXPECT_EQ(onEditorNode->drawn, 0);
  EXPECT_EQ(forEditor->drawn, 0);

  ASSERT_TRUE(renderer.renderEditor(scene, *camera, {}));
  EXPECT_EQ(shown->drawn, 2);
  EXPECT_EQ(onEditorNode->drawn, 1);
  EXPECT_EQ(forEditor->drawn, 1);
}

// The opaque things are drawn once whether the pass is broken or not, and a
// second time only where the samples are several.
TEST_F(PhSceneViewRender, TheDepthIsThereForWhoeverReadsIt) {
  auto opaque = add<Counter>();
  auto reader = add<DepthReader>();
  reader->reads = false;
  ASSERT_TRUE(renderer.render(scene));
  EXPECT_EQ(reader->drawn, 1);
  EXPECT_EQ(reader->withDepth, 0);
  reader->reads = true;
  ASSERT_TRUE(renderer.render(scene));
  EXPECT_EQ(reader->drawn, 2);
  EXPECT_EQ(reader->withDepth, 1);
  EXPECT_EQ(opaque->drawn, 2);

  auto target = std::make_shared<PhRenderTextureResource>();
  target->setSize(16, 16);
  camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));
  camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::MSAA4x);
  ASSERT_TRUE(renderer.render(scene));
  EXPECT_EQ(reader->drawn, 4);
  EXPECT_EQ(reader->withDepth, 3);
  EXPECT_EQ(opaque->drawn, 5);
}
