#pragma once

#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhProviderServer.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include "PhShaderGraphTesting.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderSurfaceNode.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <utility>

// A scene with a material that a graph draws, for the tests of what it looks
// like there.

using namespace std::chrono_literals;

inline constexpr int kSize = 192;

inline std::shared_ptr<PhPbrMaterial3dResource> plain() {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  material->setSpecularRoughness(0.5f);
  return material;
}

inline std::shared_ptr<PhMesh3dResource>
resource(std::shared_ptr<PhMesh3d> mesh) {
  return std::make_shared<PhMesh3dResource>(std::move(mesh));
}

struct Difference {
  float mean = 1000.0f;
  int far = -1; // pixels off by more than `most`
};
inline Difference between(const PhImage &a, const PhImage &b, int most = 12) {
  if (!a.isValid() || !b.isValid())
    return {};
  Difference difference{0.0f, 0};
  const size_t pixels = size_t(a.width()) * a.height();
  for (size_t i = 0; i < pixels; ++i) {
    int worst = 0;
    for (int c = 0; c < 3; ++c)
      worst = std::max(
          worst, std::abs(int(a.data()[i * 4 + c]) - int(b.data()[i * 4 + c])));
    difference.mean += float(worst) / float(pixels);
    difference.far += worst > most;
  }
  return difference;
}

class PhShaderSceneTest : public ::testing::Test {
protected:
  static inline bool _engineReady = false;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
    if (_engineReady)
      PhEngine::instance()
          .getSubsystem<PhProviderServer>()
          .add<PhShaderGraphCompiler>(
              std::make_shared<PhShaderCross>(bundle()));
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  TempProject project;
  PhScene3d scene;
  std::shared_ptr<PhShaderGraphResource> graph;
  std::shared_ptr<PhGraphMaterial3dResource> material;
  bool smoothEdges = true; // of the pictures, by FXAA

  // A floor under a low sun, seen from above and the front.
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    scene.setAmbientLight(PhColor(0.3f, 0.3f, 0.3f, 1.0f));
    auto *eye = add("Camera");
    auto camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    eye->transform().setPosition({0.5f, 3.0f, -4.0f});
    eye->transform().lookAt(PhVector3f(0.0f, 0.3f, 0.0f));
    camera->setPerspective(50.0f, 0.1f, 100.0f);
    camera->setResolution({kSize, kSize});
    scene.setRuntimeCamera(camera.get());
    auto *sun = add("Sun");
    sun->transform().setPosition({4.0f, 3.0f, -1.0f});
    sun->transform().lookAt(PhVector3f::Zero());
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Directional);
    light->setCastShadows(true);
    sun->addComponent(light);
    show(resource(PhPrimitiveMesh3d::makeBoxGeometry(12.0f, 0.1f, 12.0f)),
         std::make_shared<PhPbrMaterial3dResource>())
        ->transform()
        .setPosition({0.0f, -0.05f, 0.0f});
    // As fine a shadow map whatever stands there.
    show(resource(PhPrimitiveMesh3d::makeBoxGeometry(0.01f, 0.01f, 0.01f)),
         std::make_shared<PhPbrMaterial3dResource>())
        ->transform()
        .setPosition({5.9f, 5.0f, 5.9f});

    graph = std::make_shared<PhShaderGraphResource>();
    material = std::make_shared<PhGraphMaterial3dResource>();
    material->setGraph(PhRef<PhShaderGraphResource>(graph));
  }

  PhNode3d *add(const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }
  PhNode3d *show(std::shared_ptr<PhMesh3dResource> mesh,
                 std::shared_ptr<PhMaterial3dResource> look) {
    auto *node = add("Mesh");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    node->addComponent(std::move(shape));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({std::move(look)});
    node->addComponent(std::move(renderer));
    return node;
  }
  static uint64_t shadowOf(PhNode3d *node) {
    return node->getComponent<PhMeshRendererComponent3d>()->depthSignature();
  }

  void compile(const Drawing &drawing) {
    graph->setModel(drawing.model());
    ASSERT_TRUE(graph->waitBuilt(60s));
    ASSERT_TRUE(graph->issues().empty()) << text(graph->issues());
    ASSERT_TRUE(graph->program());
  }

  PhImage picture() {
    PhScene3dRenderer view;
    view.setSize(kSize, kSize);
    view.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    view.postProcess().setToneMapping(PhToneMapping::None);
    view.postProcess().setFxaaEnabled(smoothEdges);
    if (!view.render(scene) || !view.image())
      return {};
    const PhImage &drawn = *view.image();
    PhImage image(drawn.width(), drawn.height(), PhPixelFormat::RGBA8);
    std::memcpy(image.data(), drawn.data(),
                size_t(drawn.width()) * drawn.height() * 4);
    return image;
  }

  // The graph's material on `mesh` against `reference` on the mesh as moved.
  void expectAs(std::shared_ptr<PhMesh3d> mesh, std::shared_ptr<PhMesh3d> moved,
                const char *name, const PhVector3f &at = {0.0f, 0.6f, 0.0f}) {
    const PhImage empty = picture();
    auto *node = show(resource(std::move(moved)), plain());
    node->transform().setPosition(at);
    const PhImage expected = picture();
    node->setActive(false);
    node = show(resource(std::move(mesh)), material);
    node->transform().setPosition(at);
    const PhImage drawn = picture();
    node->setActive(false);
    EXPECT_GT(between(empty, expected).far, 2000) << name;
    const auto off = between(expected, drawn);
    EXPECT_LT(off.mean, 1.0f) << name;
    EXPECT_LT(off.far, kSize * kSize / 250) << name;
  }
};

// A number from -1 to 1 as light that is never so dark that a picture's eight
// bits tell the least of it.
inline constexpr float kEach = 0.4f;
inline constexpr float kNone = 0.6f;

// Reads what a node of the graph gives off the picture. ⚠️ Edges are left as
// they are drawn: whether FXAA moves a pixel there can hang on the least of
// eight bits, and what it then gives is several off, and no value of the graph.
class PhShaderValueTest : public PhShaderSceneTest {
protected:
  PhShaderValueTest() { smoothEdges = false; }

  PhNode3d *place(std::shared_ptr<PhMesh3d> mesh,
                  const PhVector3f &at = {0.0f, 0.9f, 0.0f}) {
    auto *node = show(resource(std::move(mesh)), material);
    node->transform().setPosition(at);
    return node;
  }

  // An output as what the pixel shines, by kEach and kNone.
  void shine(Drawing &drawing, PhGraphNode *node, const char *output,
             const char *offsetOf = nullptr, PhGraphNode *offset = nullptr) {
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
    auto *each = drawing.add<PhShaderMathNode>();
    each->setB(kEach);
    auto *more = drawing.add<PhShaderMathNode>();
    more->setOperation(PhShaderMathNode::Operation::Add);
    more->setB(kNone);
    drawing.wire(node, output, each, "a");
    drawing.wire(each, "out", more, "a");
    drawing.wire(more, "out", surface, "baseColor");
    if (offset)
      drawing.wire(offset, offsetOf, surface, "offset");
    compile(drawing);
    for (PhGraphNode *one :
         std::initializer_list<PhGraphNode *>{surface, each, more})
      drawing.graph.removeNode(one);
  }
  // What an output is in the middle of the picture, on what lies at
  // (0, 0.3, 0).
  PhVector3f of(Drawing &drawing, PhGraphNode *node, const char *output) {
    shine(drawing, node, output);
    const PhImage drawn = picture();
    if (!drawn.isValid())
      return {};
    const PhColor seen = drawn.getPixel(kSize / 2, kSize / 2);
    const auto number = [](float value) {
      return (std::pow(value, 2.2f) - kNone) / kEach;
    };
    return {number(seen.r), number(seen.g), number(seen.b)};
  }
};

#define EXPECT_VECTOR_NEAR(a, b, off)                                          \
  EXPECT_NEAR(((a) - PhVector3f(b)).norm(), 0.0f, off)                         \
      << (a).x() << ", " << (a).y() << ", " << (a).z()
