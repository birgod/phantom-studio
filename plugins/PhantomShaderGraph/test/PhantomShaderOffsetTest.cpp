#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhMeshModify.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhProviderServer.hpp>
#include <render/PhPostProcessChain.hpp>
#include <render/PhVertexOffset.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhAmbientOcclusionComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include "PhShaderGraphTesting.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderSurfaceNode.hpp"
#include "PhShaderTextureNodes.hpp"
#include "PhShaderVectorNodes.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// A graph that moves the vertices of the mesh it is on. What it draws is held
// against a mesh that was moved the same way before it was drawn: the picture,
// its shadows, and what lies on it all have to be of that shape.
namespace {

using namespace std::chrono_literals;

constexpr int kSize = 192;
constexpr float kHeight = 0.35f;
constexpr float kWaves = 2.5f;

PhVector3f waved(const PhVector3f &p, float time = 0.0f) {
  return p + PhVector3f(0.0f, kHeight * std::sin(kWaves * p.x() + time), 0.0f);
}

// The same, as nodes: into `surface`'s offset, or as a height alone.
PhShaderNode *waves(Drawing &drawing, bool moving = false) {
  auto *place = drawing.add<PhShaderGeometryNode>();
  auto *split = drawing.add<PhShaderSplitNode>();
  auto *times = drawing.add<PhShaderMathNode>();
  times->setB(kWaves);
  auto *sine = drawing.add<PhShaderFunctionNode>();
  sine->setFunction(PhShaderFunctionNode::Function::Sine);
  auto *height = drawing.add<PhShaderMathNode>();
  height->setB(kHeight);
  drawing.wire(place, "position", split, "in");
  drawing.wire(split, "x", times, "a");
  if (moving) {
    auto *sum = drawing.add<PhShaderMathNode>();
    sum->setOperation(PhShaderMathNode::Operation::Add);
    drawing.wire(times, "out", sum, "a");
    drawing.wire(drawing.add<PhShaderTimeNode>(), "time", sum, "b");
    drawing.wire(sum, "out", sine, "in");
  } else {
    drawing.wire(times, "out", sine, "in");
  }
  drawing.wire(sine, "out", height, "a");
  return height;
}

PhShaderSurfaceNode *wavy(Drawing &drawing, bool moving = false) {
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  auto *up = drawing.add<PhShaderCombineNode>();
  drawing.wire(waves(drawing, moving), "out", up, "y");
  drawing.wire(up, "xyz", surface, "offset");
  return surface;
}

std::shared_ptr<PhPbrMaterial3dResource> plain() {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  material->setSpecularRoughness(0.5f);
  return material;
}

std::shared_ptr<PhMesh3d> sheet(float size = 3.0f, int levels = 6) {
  return PhMeshModify::subdivide(
      PhPrimitiveMesh3d::makePlaneGeometry(size, size), levels, false);
}

std::shared_ptr<PhMesh3dResource> resource(std::shared_ptr<PhMesh3d> mesh) {
  return std::make_shared<PhMesh3dResource>(std::move(mesh));
}

struct Difference {
  float mean = 1000.0f;
  int far = -1; // pixels off by more than `most`
};
Difference between(const PhImage &a, const PhImage &b, int most = 12) {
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

class PhShaderOffsetRender : public ::testing::Test {
protected:
  static bool _engineReady;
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

bool PhShaderOffsetRender::_engineReady = false;

} // namespace

// ── Writing it ───────────────────────────────────────────────────────────────

TEST(PhShaderOffset, ThereIsNoneWithoutOne) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto source = written(drawing);
  EXPECT_TRUE(source.offset.code.empty());
  EXPECT_EQ(source.code.find("PH_GRAPH_OFFSET"), std::string::npos);
  surface->setOffset({0.0f, 0.5f, 0.0f});
  surface->setMaxOffset(2.0f);
  source = written(drawing);
  EXPECT_FALSE(source.offset.code.empty());
  EXPECT_FLOAT_EQ(source.program.offset.reach, 2.0f);
}

// What the offset reads comes first, so that both shaders have it in the same
// places; what only the colours read is not in the vertex shader.
TEST(PhShaderOffset, ReadsItsOwnTexturesAndTime) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *color = drawing.add<PhShaderTextureNode>();
  color->setTexture("color");
  auto *height = drawing.add<PhShaderTextureNode>();
  height->setTexture("height");
  drawing.wire(color, "color", surface, "baseColor");
  drawing.wire(drawing.add<PhShaderTimeNode>(), "sine", surface, "roughness");
  drawing.wire(height, "r", surface, "offset");
  auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  ASSERT_EQ(source.program.textures.size(), 2u);
  EXPECT_EQ(source.program.textures[0].name, "height");
  EXPECT_EQ(source.program.offset.textures, 1u);
  EXPECT_TRUE(source.program.usesTime);
  EXPECT_FALSE(source.program.offset.usesTime);
  EXPECT_EQ(source.offset.code.find("phTexture1"), std::string::npos);
  EXPECT_EQ(source.code.find(".Sample(phSampler0"), std::string::npos);
}

TEST(PhShaderOffset, SaysWhatCannotGoIntoIt) {
  const auto told = [](auto *of, const char *output) {
    using Node = std::remove_pointer_t<decltype(of)>;
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    auto *node = drawing.add<Node>();
    if constexpr (requires { node->setTexture("bumps"); })
      node->setTexture("bumps");
    drawing.wire(node, output, surface, "offset");
    const auto source = written(drawing);
    return source.issues.size() == 1 && source.issues[0].node == node->id() &&
           source.issues[0].message.starts_with("Not into the offset");
  };
  EXPECT_TRUE(told(static_cast<PhShaderCameraNode *>(nullptr), "position"));
  EXPECT_TRUE(told(static_cast<PhShaderFresnelNode *>(nullptr), "out"));
  EXPECT_TRUE(told(static_cast<PhShaderNormalMapNode *>(nullptr), "normal"));
  EXPECT_TRUE(told(static_cast<PhShaderPixelWidthNode *>(nullptr), "out"));
}

// ── Drawing with it ──────────────────────────────────────────────────────────

TEST_F(PhShaderOffsetRender, IsTheMeshMovedShadowsAndAll) {
  Drawing drawing;
  wavy(drawing);
  compile(drawing);
  expectAs(
      sheet(),
      PhMeshModify::move(sheet(), [](const PhVector3f &p) { return waved(p); }),
      "waves");
}

// Round, along the normal: the surface before it moves is not flat either.
TEST_F(PhShaderOffsetRender, GoesAlongTheNormal) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  auto *place = drawing.add<PhShaderGeometryNode>();
  auto *out = drawing.add<PhShaderMathNode>();
  drawing.wire(place, "normal", out, "a");
  drawing.wire(waves(drawing), "out", out, "b");
  drawing.wire(out, "out", surface, "offset");
  compile(drawing);
  const auto ball = PhPrimitiveMesh3d::makeSphereGeometry(0.7f, 128, 96);
  expectAs(ball,
           PhMeshModify::displace(ball,
                                  [](const PhMesh3d::Vertex &v) {
                                    return kHeight *
                                           std::sin(kWaves * v.position.x());
                                  }),
           "ball");
}

TEST_F(PhShaderOffsetRender, IsOccludedAsItMoved) {
  auto occlusion = std::make_shared<PhAmbientOcclusionComponent3d>();
  occlusion->setIntensity(2.0f);
  scene.rootNode()->addComponent(occlusion);
  scene.setAmbientLight(PhColor(0.9f, 0.9f, 0.9f, 1.0f));
  Drawing drawing;
  wavy(drawing);
  compile(drawing);
  expectAs(
      sheet(),
      PhMeshModify::move(sheet(), [](const PhVector3f &p) { return waved(p); }),
      "occluded", {0.0f, 0.25f, 0.0f});
}

TEST_F(PhShaderOffsetRender, MovesWithTheScenesTime) {
  Drawing drawing;
  wavy(drawing, /*moving=*/true);
  compile(drawing);
  EXPECT_TRUE(material->hasLiveTexture());
  auto *node = show(resource(sheet()), material);
  const uint64_t before = shadowOf(node);
  EXPECT_EQ(shadowOf(node), before);
  node->setActive(false);
  scene.advanceContent(1.0);
  EXPECT_NE(shadowOf(node), before) << "its shadow is not drawn again";
  expectAs(sheet(),
           PhMeshModify::move(
               sheet(), [](const PhVector3f &p) { return waved(p, 1.0f); }),
           "later");
}

TEST_F(PhShaderOffsetRender, ColoursThatReadTheClockLeaveTheShadowAlone) {
  Drawing drawing;
  auto *surface = wavy(drawing);
  drawing.wire(drawing.add<PhShaderTimeNode>(), "sine", surface, "roughness");
  compile(drawing);
  auto *node = show(resource(sheet()), material);
  const uint64_t before = shadowOf(node);
  scene.advanceContent(1.0);
  EXPECT_EQ(shadowOf(node), before);
}

// A picture as heights, and a value: both reach the vertices, and the shadow.
TEST_F(PhShaderOffsetRender, ReadsWhatTheMaterialSets) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  auto *height = drawing.add<PhShaderTextureNode>();
  height->setTexture("height");
  height->setContent(PhShaderTextureNode::Content::Data);
  auto *amount = drawing.add<PhShaderFloatNode>();
  amount->setParameter("amount");
  amount->setValue(0.0f);
  auto *times = drawing.add<PhShaderMathNode>();
  auto *up = drawing.add<PhShaderCombineNode>();
  drawing.wire(height, "r", times, "a");
  drawing.wire(amount, "out", times, "b");
  drawing.wire(times, "out", up, "y");
  drawing.wire(up, "xyz", surface, "offset");
  compile(drawing);

  // A smooth hill, as many texels as there are vertices; level at the edges,
  // where the outermost half of a texel is.
  constexpr int kTexels = 65;
  auto image =
      std::make_shared<PhImage>(kTexels, kTexels, PhPixelFormat::RGBA8);
  const auto hill = [](float u, float v) {
    const float height = std::sin(u * 3.14159f) * std::sin(v * 3.14159f);
    return height * height;
  };
  for (int y = 0; y < kTexels; ++y)
    for (int x = 0; x < kTexels; ++x)
      image->setPixel(x, y,
                      PhColor(hill((x + 0.5f) / kTexels, (y + 0.5f) / kTexels),
                              0.0f, 0.0f, 1.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  texture->prepareGpuResources();

  auto *node = show(resource(sheet()), material);
  uint64_t before = shadowOf(node);
  material->setTexture("height", texture);
  EXPECT_NE(shadowOf(node), before);
  before = shadowOf(node);
  material->setValue("amount", PhVariant(0.8));
  EXPECT_NE(shadowOf(node), before);
  node->setActive(false);
  expectAs(sheet(),
           PhMeshModify::displace(sheet(),
                                  [&](const PhMesh3d::Vertex &v) {
                                    return 0.8f *
                                           hill(v.texCoord.x(), v.texCoord.y());
                                  }),
           "hill", {0.0f, 0.1f, 0.0f});
}

// The three ways a mesh is drawn: by itself, several at once, and in copies.
TEST_F(PhShaderOffsetRender, ManyAreAsOneByOne) {
  Drawing drawing;
  wavy(drawing);
  compile(drawing);
  const auto mesh = resource(sheet(0.8f, 4));
  auto copies = std::make_shared<PhMeshCopiesComponent3d>();
  auto *node = add("Copies");
  node->transform().setPosition({0.0f, 0.6f, 0.0f});
  node->addComponent(copies);
  copies->setMesh(PhRef<PhMesh3dResource>(mesh));
  copies->setMaterials({material});
  copies->change(&PhMeshCopySettings::gridCount, PhVector3i(3, 1, 2),
                 "gridCount");
  copies->change(&PhMeshCopySettings::spacing, PhVector3f(1.0f, 1.0f, 1.0f),
                 "spacing");
  scene.advanceContent(0.01);
  const auto places = copies->readCopies();
  ASSERT_EQ(places.size(), 6u);
  const PhImage copied = picture();

  node->setActive(false);
  std::vector<PhNode3d *> each;
  for (const PhMeshCopy &place : places) {
    each.push_back(show(mesh, material));
    each.back()->transform().setPosition(
        {place.rows[3], place.rows[7], place.rows[11]});
  }
  const PhImage together = picture();
  EXPECT_EQ(between(copied, together, 2).far, 0);

  for (PhNode3d *one : each)
    one->getComponent<PhMeshRendererComponent3d>()->setMaterials({[&] {
      auto own = std::make_shared<PhGraphMaterial3dResource>();
      own->setGraph(PhRef<PhShaderGraphResource>(graph));
      return own;
    }()});
  EXPECT_EQ(between(picture(), together, 2).far, 0);
}

// Off the mesh as far as it may go, and no further, its shadow with it.
TEST_F(PhShaderOffsetRender, GoesNoFurtherThanItMay) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  surface->setOffset({0.0f, 50.0f, 0.0f});
  surface->setMaxOffset(0.75f);
  compile(drawing);
  EXPECT_FLOAT_EQ(material->vertexReach(), 0.75f);
  expectAs(sheet(1.5f, 2),
           PhMeshModify::move(sheet(1.5f, 2),
                              [](const PhVector3f &p) {
                                return p + PhVector3f(0.0f, 0.75f, 0.0f);
                              }),
           "raised", {0.0f, 0.2f, 0.0f});

  auto *node = show(resource(sheet(2.0f, 2)), material);
  node->transform().setPosition({20.0f, 0.0f, 0.0f});
  const PhAABB bounds = scene.computeWorldBounds();
  EXPECT_NEAR(bounds.max.x(), 21.75f, 1e-3f);
  EXPECT_NEAR(bounds.min.y(), -0.75f, 1e-3f);
}

// The same wire into the colour and into the offset is one value: what is made
// of where the surface is stays on it.
TEST_F(PhShaderOffsetRender, WhatItIsPaintedWithGoesAlong) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  auto *place = drawing.add<PhShaderGeometryNode>();
  auto *split = drawing.add<PhShaderSplitNode>();
  drawing.wire(place, "position", split, "in");
  // As high as it was: the same all over, wherever it went.
  drawing.wire(split, "y", surface, "baseColor");
  auto *up = drawing.add<PhShaderCombineNode>();
  drawing.wire(waves(drawing), "out", up, "y");
  drawing.wire(up, "xyz", surface, "offset");
  compile(drawing);
  show(resource(sheet()), material)
      ->transform()
      .setPosition({0.0f, 0.5f, 0.0f});
  const PhImage drawn = picture();
  ASSERT_TRUE(drawn.isValid());
  const PhColor middle = drawn.getPixel(kSize / 2, kSize / 2);
  EXPECT_NEAR(middle.r, std::pow(0.5f, 1.0f / 2.2f), 0.01f);
  int same = 0;
  for (int x = kSize / 4; x < kSize * 3 / 4; ++x)
    same += std::abs(drawn.getPixel(x, kSize / 2).r - middle.r) < 0.01f;
  EXPECT_EQ(same, kSize / 2);
}

// A picture thrown on it falls on it where it is now.
TEST_F(PhShaderOffsetRender, AProjectorReachesIt) {
  auto *node = add("Projector");
  node->transform().setPosition({0.0f, 4.0f, 0.5f});
  node->transform().lookAt(PhVector3f::Zero());
  auto projector = std::make_shared<PhProjectorComponent3d>();
  projector->setShadingMode(PhProjectorComponent3d::ShadingMode::Decal);
  projector->setPerspective(40.0f, 0.1f, 100.0f);
  auto light = std::make_shared<PhImageTextureResource>();
  auto image = std::make_shared<PhImage>(8, 8, PhPixelFormat::RGBA8);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x)
      image->setPixel(x, y,
                      (x + y) % 2 ? PhColor(0.0f, 1.0f, 0.0f, 1.0f)
                                  : PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  light->setImage(image);
  light->prepareGpuResources();
  projector->setTexture(PhRef<PhTextureResource>(light));
  node->addComponent(projector);
  Drawing drawing;
  wavy(drawing);
  compile(drawing);
  expectAs(
      sheet(),
      PhMeshModify::move(sheet(), [](const PhVector3f &p) { return waved(p); }),
      "projected");
}

TEST_F(PhShaderOffsetRender, AnEditIsDrawnAndLetsTheOldOneGo) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  surface->setOffset({0.0f, 0.2f, 0.0f});
  compile(drawing);
  auto *node = show(resource(sheet(1.5f, 2)), material);
  const PhImage low = picture();
  const uint64_t before = shadowOf(node);
  surface->setOffset({0.0f, 0.9f, 0.0f});
  compile(drawing);
  PhEngine::instance().update(); // what lets the replaced shaders go
  EXPECT_NE(shadowOf(node), before);
  const PhImage high = picture();
  EXPECT_GT(between(low, high).far, 1000);
  // Back to none at all, and to the one before.
  surface->setOffset(PhVector3f::Zero());
  compile(drawing);
  PhEngine::instance().update();
  EXPECT_FALSE(material->vertexOffset(0.0));
  EXPECT_GT(between(picture(), high).far, 1000);
  surface->setOffset({0.0f, 0.2f, 0.0f});
  compile(drawing);
  PhEngine::instance().update();
  EXPECT_EQ(between(picture(), low, 0).far, 0);
}

// An exported project: the shaders, and nothing that makes them.
TEST_F(PhShaderOffsetRender, DrawsWhatWasCompiledWithoutTheCompiler) {
  Drawing drawing;
  wavy(drawing, /*moving=*/true);
  compile(drawing);
  const std::string file =
      PhFilePath::toUtf8(project.path / "Waves.shadergraph");
  ASSERT_TRUE(graph->saveSource(file));
  show(resource(sheet()), material);
  const PhImage made = picture();

  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  providers.remove(PhShaderGraphCompiler::kKind, "shadercross");
  auto shipped = std::make_shared<PhShaderGraphResource>();
  shipped->loadSource(file);
  shipped->setId(graph->id()); // as the asset server names it afterwards
  shipped->load();
  EXPECT_TRUE(shipped->waitBuilt(30s));
  ASSERT_TRUE(shipped->program()) << shipped->status().message;
  EXPECT_EQ(shipped->program()->offset, graph->program()->offset);
  material->setGraph(PhRef<PhShaderGraphResource>(shipped));
  EXPECT_EQ(between(made, picture(), 0).far, 0);
  providers.add<PhShaderGraphCompiler>(
      std::make_shared<PhShaderCross>(bundle()));

  // A vertex shader that is gone: there is nothing to draw with.
  const auto &shader = shipped->program()->offset.shader;
  for (const auto &entry :
       fs::directory_iterator(PhFilePath::resolve(shader).parent_path()))
    if (entry.path().filename().string().find("_placed") != std::string::npos)
      fs::remove(entry.path());
  providers.remove(PhShaderGraphCompiler::kKind, "shadercross");
  auto broken = std::make_shared<PhShaderGraphResource>();
  broken->loadSource(file);
  broken->setId(graph->id());
  broken->load();
  EXPECT_TRUE(broken->waitBuilt(30s));
  EXPECT_FALSE(broken->program());
  providers.add<PhShaderGraphCompiler>(
      std::make_shared<PhShaderCross>(bundle()));
}
