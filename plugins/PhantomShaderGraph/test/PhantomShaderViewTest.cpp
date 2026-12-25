#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhProviderServer.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhFogComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhPanoramicCameraComponent3d.hpp>
#include "PhShaderGraphTesting.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderSurfaceNode.hpp"
#include "PhShaderTextureNodes.hpp"
#include "PhShaderViewNodes.hpp"

#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// A graph that asks where in the picture it is and what is behind it, held
// against what the scene was built with.
namespace {

using namespace std::chrono_literals;
using AntiAliasing = PhCameraComponent3d::AntiAliasing;

// A wall across the picture six metres from the camera, and a pane before it,
// four from the camera, that the graph is on.
constexpr float kWall = 6.0f;
constexpr float kPane = 4.0f;

float place(float pixel, float size) { return (pixel + 0.5f) / size; }

PhRef<PhMesh3dResource> box(float width, float height, float depth) {
  return PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(width, height, depth)));
}

std::string textures(int count, bool depth, bool color = false) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  PhShaderNode *sum = drawing.add<PhShaderFloatNode>();
  const char *out = "out";
  for (int i = 0; i < count; ++i) {
    auto *texture = drawing.add<PhShaderTextureNode>();
    texture->setTexture("texture" + std::to_string(i));
    auto *next = drawing.add<PhShaderMathNode>();
    drawing.wire(sum, out, next, "a");
    drawing.wire(texture, "color", next, "b");
    sum = next;
  }
  drawing.wire(sum, out, surface, "baseColor");
  if (depth)
    drawing.wire(drawing.add<PhShaderDepthFadeNode>(), "fade", surface,
                 "opacity");
  if (color)
    drawing.wire(drawing.add<PhShaderSceneColorNode>(), "color", surface,
                 "emission");
  return text(written(drawing).issues);
}

} // namespace

TEST(PhShaderViewWriter, TheDepthTakesTheRoomOfATexture) {
  EXPECT_EQ(textures(11, false), "");
  EXPECT_EQ(textures(10, true), "");
  EXPECT_NE(textures(11, true).find("at most 10 textures"), std::string::npos);
  EXPECT_EQ(textures(9, true, true), "");
  EXPECT_NE(textures(10, true, true).find("at most 9 textures"),
            std::string::npos);
}

TEST(PhShaderViewWriter, AVertexIsNowhereInThePicture) {
  for (const char *name : {"ShaderScreenPositionNode", "ShaderSceneDepthNode",
                           "ShaderDepthFadeNode", "ShaderSceneColorNode",
                           "ShaderRefractionNode"}) {
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    auto *node = drawing.graph.createNode(name);
    ASSERT_TRUE(node) << name;
    drawing.wire(node, node->outputs().front()->name().c_str(), surface,
                 "offset");
    const auto issues = written(drawing).issues;
    ASSERT_FALSE(issues.empty()) << name;
    EXPECT_EQ(issues[0].node, node->id());
  }
}

class PhShaderViewRender : public ::testing::Test {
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
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhPanoramicCameraComponent3d> around;
  std::shared_ptr<PhMeshRendererComponent3d> pane;
  PhNode3d *wallNode = nullptr;
  PhNode3d *paneNode = nullptr;
  std::shared_ptr<PhShaderGraphResource> graph;
  std::shared_ptr<PhGraphMaterial3dResource> material;
  int width = 64;
  int height = 64;

  PhNode3d *add(const std::string &name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }

  // The face towards the camera at the node.
  PhNode3d *show(const std::string &name, PhRef<PhMesh3dResource> mesh,
                 std::shared_ptr<PhMaterial3dResource> drawnWith,
                 std::shared_ptr<PhMeshRendererComponent3d> renderer) {
    auto *node = add(name);
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(std::move(mesh));
    node->addComponent(std::move(shape));
    renderer->setMaterialAt(0, std::move(drawnWith));
    renderer->setCastShadows(false);
    node->addComponent(std::move(renderer));
    return node;
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    scene.setAmbientLight(PhColor(0.1f, 0.1f, 0.1f, 1.0f));
    auto *eye = add("Camera");
    eye->transform().setPosition({0.0f, 0.0f, -kWall});
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({64, 64});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());

    graph = std::make_shared<PhShaderGraphResource>();
    material = std::make_shared<PhGraphMaterial3dResource>();
    material->setGraph(PhRef<PhShaderGraphResource>(graph));
    material->setTransparent(true);
    material->setDoubleSided(false);

    auto red = std::make_shared<PhUnlitMaterial3dResource>();
    red->setBaseColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
    wallNode = show("Wall", box(40.0f, 40.0f, 0.02f), red,
                    std::make_shared<PhMeshRendererComponent3d>());
    wallNode->transform().setPosition({0.0f, 0.0f, 0.01f});
    pane = std::make_shared<PhMeshRendererComponent3d>();
    paneNode = show("Pane", box(20.0f, 20.0f, 0.02f), material, pane);
    paneNode->transform().setPosition({0.0f, 0.0f, kPane - kWall + 0.01f});
  }

  void compile(const Drawing &drawing) {
    graph->setModel(drawing.model());
    ASSERT_TRUE(graph->waitBuilt(30s));
    ASSERT_TRUE(graph->program()) << graph->status().message;
  }

  // The colour as it is on screen.
  PhColor pixel(int x, int y) {
    PhScene3dRenderer view;
    view.setSize(width, height);
    view.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    view.postProcess().setToneMapping(PhToneMapping::None);
    if (!(around ? view.render(scene, *around) : view.render(scene)) ||
        !view.image()) {
      ADD_FAILURE() << "nothing rendered";
      return {};
    }
    return view.image()->getPixel(x, y);
  }

  // What an output comes to at a pixel of the pane, times `scale`: numbers from
  // 0 to 1.
  PhVector3f at(Drawing &drawing, PhGraphNode *node, const char *out,
                float scale, int x = 32, int y = 32) {
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
    auto *times = drawing.add<PhShaderMathNode>();
    times->setB(scale);
    drawing.wire(node, out, times, "a");
    drawing.wire(times, "out", surface, "baseColor");
    compile(drawing);
    const PhColor seen = pixel(x, y);
    drawing.graph.removeNode(surface);
    drawing.graph.removeNode(times);
    return {std::pow(seen.r, 2.2f), std::pow(seen.g, 2.2f),
            std::pow(seen.b, 2.2f)};
  }
};

bool PhShaderViewRender::_engineReady = false;

TEST_F(PhShaderViewRender, KnowsHowFarWhatIsBehindItIs) {
  Drawing drawing;
  auto *behind = drawing.add<PhShaderSceneDepthNode>();
  auto *screen = drawing.add<PhShaderScreenPositionNode>();
  // How much of the wall is seen from its middle up.
  const float reach = kWall * std::tan(0.5236f);
  for (const bool flat : {false, true})
    for (const auto samples : {AntiAliasing::None, AntiAliasing::MSAA4x}) {
      SCOPED_TRACE(std::string(flat ? "flat" : "perspective") +
                   (samples == AntiAliasing::None ? "" : ", multisampled"));
      if (flat)
        camera->setOrthographic(-reach, reach, -reach, reach, 0.1f, 100.0f);
      else
        camera->setPerspective(60.0f, 0.1f, 100.0f);
      camera->setAntiAliasing(samples);
      EXPECT_NEAR(at(drawing, behind, "depth", 0.1f).x(), 0.6f, 0.01f);
      // Along the way the view looks, so the same at its edge.
      EXPECT_NEAR(at(drawing, behind, "depth", 0.1f, 62, 3).x(), 0.6f, 0.01f);
      EXPECT_NEAR(at(drawing, behind, "gap", 0.25f).x(), 0.5f, 0.01f);
      EXPECT_NEAR(at(drawing, behind, "hit", 1.0f).x(), 1.0f, 0.01f);
      EXPECT_NEAR(at(drawing, screen, "depth", 0.2f).x(), 0.8f, 0.01f);
      const PhVector3f there = at(drawing, behind, "position", 0.25f, 48, 16);
      EXPECT_NEAR(there.x(), 0.25f * reach * (2.0f * place(48, 64) - 1.0f),
                  0.01f);
      EXPECT_NEAR(there.y(), 0.25f * reach * (1.0f - 2.0f * place(16, 64)),
                  0.01f);
      EXPECT_NEAR(there.z(), 0.0f, 0.01f);
    }
}

TEST_F(PhShaderViewRender, LooksAnywhereInThePicture) {
  // On the right half the wall is nearer.
  auto near = std::make_shared<PhUnlitMaterial3dResource>();
  show("Step", box(10.0f, 40.0f, 0.02f), near,
       std::make_shared<PhMeshRendererComponent3d>())
      ->transform()
      .setPosition({5.0f, 0.0f, -0.99f});
  Drawing drawing;
  auto *there = drawing.add<PhShaderVector2Node>();
  auto *behind = drawing.add<PhShaderSceneDepthNode>();
  drawing.wire(there, "out", behind, "uv");
  there->setValue({0.25f, 0.5f});
  EXPECT_NEAR(at(drawing, behind, "depth", 0.1f).x(), 0.6f, 0.01f);
  there->setValue({0.75f, 0.5f});
  EXPECT_NEAR(at(drawing, behind, "depth", 0.1f).x(), 0.5f, 0.01f);
  EXPECT_NEAR(at(drawing, behind, "position", 0.25f).x(),
              0.25f * 5.0f * std::tan(0.5236f) * 0.5f, 0.01f);
  // Beyond its edge it is as there.
  there->setValue({3.0f, 0.5f});
  EXPECT_NEAR(at(drawing, behind, "depth", 0.1f).x(), 0.5f, 0.01f);
}

TEST_F(PhShaderViewRender, KnowsWhereInThePictureItIs) {
  width = 96;
  height = 48;
  Drawing drawing;
  auto *screen = drawing.add<PhShaderScreenPositionNode>();
  const float across = place(72, 96);
  const float down = place(12, 48);
  for (const bool transparent : {true, false}) {
    SCOPED_TRACE(transparent ? "transparent" : "opaque");
    material->setTransparent(transparent);
    EXPECT_FALSE(pane->readsSceneDepth());
    const PhVector3f uv = at(drawing, screen, "uv", 1.0f, 72, 12);
    EXPECT_NEAR(uv.x(), across, 0.01f);
    EXPECT_NEAR(uv.y(), down, 0.01f);
    const PhVector3f square = at(drawing, screen, "square", 0.5f, 72, 12);
    EXPECT_NEAR(square.x(), across, 0.01f);
    EXPECT_NEAR(square.y(), 0.5f * down, 0.01f);
    const PhVector3f pixel = at(drawing, screen, "pixel", 0.01f, 72, 12);
    EXPECT_NEAR(pixel.x(), 0.725f, 0.01f);
    EXPECT_NEAR(pixel.y(), 0.125f, 0.01f);
    const PhVector3f size = at(drawing, screen, "size", 0.01f, 72, 12);
    EXPECT_NEAR(size.x(), 0.96f, 0.01f);
    EXPECT_NEAR(size.y(), 0.48f, 0.01f);
  }
}

TEST_F(PhShaderViewRender, FadesWhereItMeetsWhatIsBehind) {
  Drawing drawing;
  auto *fade = drawing.add<PhShaderDepthFadeNode>();
  fade->setDistance(4.0f);
  EXPECT_NEAR(at(drawing, fade, "fade", 1.0f).x(), 0.5f, 0.01f);
  EXPECT_TRUE(pane->readsSceneDepth());
  fade->setDistance(8.0f);
  EXPECT_NEAR(at(drawing, fade, "fade", 1.0f).x(), 0.25f, 0.01f);
  EXPECT_NEAR(at(drawing, fade, "contact", 1.0f).x(), 0.75f, 0.01f);
  // As near as it can be, and no distance to go by.
  fade->setDistance(0.0f);
  EXPECT_NEAR(at(drawing, fade, "fade", 1.0f).x(), 1.0f, 0.01f);

  fade->setDistance(4.0f);
  auto *behind = drawing.add<PhShaderSceneDepthNode>();
  // One that covers is drawn with the wall, before the depth is known.
  material->setTransparent(false);
  EXPECT_FALSE(pane->readsSceneDepth());
  EXPECT_NEAR(at(drawing, fade, "fade", 1.0f).x(), 1.0f, 0.01f);
  EXPECT_NEAR(at(drawing, behind, "hit", 1.0f).x(), 0.0f, 0.01f);
  material->setAdditive(true);
  EXPECT_TRUE(pane->readsSceneDepth());
  material->setAdditive(false);
  material->setTransparent(true);
  // Nothing there at all.
  wallNode->transform().setPosition({0.0f, 200.0f, 0.0f});
  EXPECT_NEAR(at(drawing, fade, "fade", 1.0f).x(), 1.0f, 0.01f);
  EXPECT_NEAR(at(drawing, behind, "hit", 1.0f).x(), 0.0f, 0.01f);
}

// Each face of a panorama is drawn beside the others in one picture.
TEST_F(PhShaderViewRender, AFaceOfAPanoramaIsAPictureOfItsOwn) {
  around = std::make_shared<PhPanoramicCameraComponent3d>();
  around->setFaceSize(64);
  camera->node()->addComponent(around);
  // The middle of the picture looks down -Z, away from where they are.
  wallNode->transform().setPosition({0.0f, 0.0f, -2.0f * kWall - 0.01f});
  paneNode->transform().setPosition({0.0f, 0.0f, -kWall - kPane - 0.01f});
  width = 128;
  height = 64;
  Drawing drawing;
  auto *behind = drawing.add<PhShaderSceneDepthNode>();
  auto *screen = drawing.add<PhShaderScreenPositionNode>();
  EXPECT_NEAR(at(drawing, behind, "depth", 0.1f, 64, 32).x(), 0.6f, 0.01f);
  EXPECT_NEAR(at(drawing, behind, "gap", 0.25f, 64, 32).x(), 0.5f, 0.01f);
  const PhVector3f uv = at(drawing, screen, "uv", 1.0f, 64, 32);
  EXPECT_NEAR(uv.x(), 0.5f, 0.03f);
  EXPECT_NEAR(uv.y(), 0.5f, 0.03f);
  auto *color = drawing.add<PhShaderSceneColorNode>();
  EXPECT_NEAR(at(drawing, color, "color", 1.0f, 64, 32).x(), 1.0f, 0.01f);
  EXPECT_NEAR(at(drawing, color, "color", 1.0f, 64, 32).y(), 0.0f, 0.01f);
  // On the way through the pane's own place, whichever way round the picture
  // is.
  auto *here = drawing.add<PhShaderGeometryNode>();
  float seen = 0.0f;
  for (const int x : {56, 72}) {
    const float own = at(drawing, here, "position", 0.25f, x, 32).x();
    EXPECT_NEAR(at(drawing, behind, "position", 0.25f, x, 32).x(),
                own * kWall / kPane, 0.02f);
    seen += own;
  }
  EXPECT_GT(seen, 0.3f);
}

// As the pane alone: a copy asks for the depth itself.
TEST_F(PhShaderViewRender, CopiesKnowItToo) {
  paneNode->setActive(false);
  auto copies = std::make_shared<PhMeshCopiesComponent3d>();
  auto *node = add("Copies");
  node->transform().setPosition({0.0f, 0.0f, kPane - kWall + 0.01f});
  node->addComponent(copies);
  copies->setMesh(box(20.0f, 20.0f, 0.02f));
  copies->setMaterials({material});
  copies->change(&PhMeshCopySettings::gridCount, PhVector3i(1, 1, 1),
                 "gridCount");
  scene.advanceContent(0.01);
  ASSERT_EQ(copies->readCopies().size(), 1u);
  Drawing drawing;
  auto *behind = drawing.add<PhShaderSceneDepthNode>();
  auto *screen = drawing.add<PhShaderScreenPositionNode>();
  EXPECT_NEAR(at(drawing, behind, "gap", 0.25f).x(), 0.5f, 0.01f);
  EXPECT_TRUE(copies->readsSceneDepth());
  EXPECT_FALSE(copies->readsSceneColor());
  auto *color = drawing.add<PhShaderSceneColorNode>();
  EXPECT_NEAR(at(drawing, color, "color", 1.0f).x(), 1.0f, 0.01f);
  EXPECT_TRUE(copies->readsSceneColor());
  EXPECT_NEAR(at(drawing, screen, "uv", 1.0f, 48, 16).x(), place(48, 64),
              0.01f);
  EXPECT_FALSE(copies->readsSceneDepth());
}

// A pane that shows what is behind it is not to be seen, whatever is between
// and however the view is drawn.
TEST_F(PhShaderViewRender, WhatIsBehindItIsAsWithoutIt) {
  auto blue = std::make_shared<PhUnlitMaterial3dResource>();
  blue->setBaseColor(PhColor(0.1f, 0.3f, 0.9f, 1.0f));
  show("Step", box(10.0f, 40.0f, 0.02f), blue,
       std::make_shared<PhMeshRendererComponent3d>())
      ->transform()
      .setPosition({5.0f, 0.0f, -0.99f});
  auto fog = std::make_shared<PhFogComponent3d>();
  fog->setDensity(0.12f);
  fog->setColor(PhColor(0.6f, 0.7f, 0.5f, 1.0f));
  scene.rootNode()->addComponent(fog);
  for (const bool bent : {false, true}) {
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
    surface->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    if (bent) {
      auto *glass = drawing.add<PhShaderRefractionNode>();
      glass->setIor(1.0f);
      glass->setThickness(1.5f);
      drawing.wire(glass, "color", surface, "emission");
    } else {
      drawing.wire(drawing.add<PhShaderSceneColorNode>(), "color", surface,
                   "emission");
    }
    compile(drawing);
    for (const bool air : {false, true})
      for (const bool flat : {false, true})
        for (const auto samples : {AntiAliasing::None, AntiAliasing::MSAA4x}) {
          SCOPED_TRACE(std::string(bent ? "bent, " : "") +
                       (air ? "in fog, " : "") + (flat ? "flat, " : "") +
                       (samples == AntiAliasing::None ? "" : "multisampled"));
          fog->setEnabled(air);
          if (flat)
            camera->setOrthographic(-3.0f, 3.0f, -3.0f, 3.0f, 0.1f, 100.0f);
          else
            camera->setPerspective(60.0f, 0.1f, 100.0f);
          camera->setAntiAliasing(samples);
          for (const auto &[x, y] :
               {std::pair{32, 32}, {8, 50}, {50, 8}, {60, 60}}) {
            paneNode->setActive(false);
            const PhColor expected = pixel(x, y);
            paneNode->setActive(true);
            EXPECT_TRUE(pane->readsSceneColor());
            const PhColor seen = pixel(x, y);
            EXPECT_NEAR(seen.r, expected.r, 0.012f) << x << "," << y;
            EXPECT_NEAR(seen.g, expected.g, 0.012f) << x << "," << y;
            EXPECT_NEAR(seen.b, expected.b, 0.012f) << x << "," << y;
          }
        }
  }
  // What covers is drawn with it, and sees nothing.
  material->setTransparent(false);
  EXPECT_FALSE(pane->readsSceneColor());
  fog->setEnabled(false);
  EXPECT_NEAR(pixel(8, 50).r, 0.0f, 0.01f);
}

TEST_F(PhShaderViewRender, SeesAnyPlaceBlurred) {
  auto blue = std::make_shared<PhUnlitMaterial3dResource>();
  blue->setBaseColor(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  // From the middle to the right.
  show("Half", box(10.0f, 40.0f, 0.02f), blue,
       std::make_shared<PhMeshRendererComponent3d>())
      ->transform()
      .setPosition({5.0f, 0.0f, -0.03f});
  Drawing drawing;
  auto *there = drawing.add<PhShaderVector2Node>();
  auto *behind = drawing.add<PhShaderSceneColorNode>();
  drawing.wire(there, "out", behind, "uv");
  const auto seen = [&](float x, float blur) {
    there->setValue({x, 0.5f});
    behind->setBlur(blur);
    return at(drawing, behind, "color", 1.0f);
  };
  EXPECT_NEAR(seen(0.25f, 0.0f).x(), 1.0f, 0.01f);
  EXPECT_NEAR(seen(0.75f, 0.0f).z(), 1.0f, 0.01f);
  EXPECT_NEAR(seen(4.0f, 0.0f).z(), 1.0f, 0.01f) << "past the edge";
  const PhVector3f middle = seen(0.5f, 0.05f);
  EXPECT_NEAR(middle.x(), 0.5f, 0.08f);
  EXPECT_NEAR(middle.z(), 0.5f, 0.08f);
  // A deviation from it there is a sixth of the other.
  EXPECT_NEAR(seen(0.45f, 0.05f).z(), 0.16f, 0.06f);
  EXPECT_NEAR(seen(0.2f, 0.05f).z(), 0.0f, 0.01f);
}

TEST_F(PhShaderViewRender, GlassBendsWhatIsSeenThroughIt) {
  Drawing drawing;
  auto *glass = drawing.add<PhShaderRefractionNode>();
  glass->setIor(1.5f);
  glass->setThickness(1.0f);
  const float half = std::tan(0.5236f);
  for (const int x : {4, 32, 52}) {
    const float slope = (2.0f * place(float(x), 64) - 1.0f) * half;
    const float inside = slope / std::sqrt(1.0f + slope * slope) / 1.5f;
    const float across = kPane * slope + inside;
    const float ahead = kPane + std::sqrt(1.0f - inside * inside);
    EXPECT_NEAR(at(drawing, glass, "uv", 1.0f, x, 32).x(),
                0.5f + 0.5f * across / ahead / half, 0.006f)
        << x;
  }
  // A pane of slanted glass, leant either way.
  auto *normal = drawing.add<PhShaderVector3Node>();
  drawing.wire(normal, "out", glass, "normal");
  const auto leant = [&](float lean) {
    normal->setValue({lean, 0.0f, -0.7f});
    return at(drawing, glass, "uv", 1.0f).x() - place(32, 64);
  };
  const float left = leant(0.7f);
  const float right = leant(-0.7f);
  EXPECT_NEAR(left, -0.05f, 0.01f);
  EXPECT_NEAR(right, 0.05f, 0.01f);
  // What stands before the pane is not seen in it.
  show("Post", box(4.0f, 40.0f, 0.02f),
       std::make_shared<PhUnlitMaterial3dResource>(),
       std::make_shared<PhMeshRendererComponent3d>())
      ->transform()
      .setPosition({2.06f, 0.0f, -kWall + 2.0f});
  EXPECT_NEAR(leant(0.7f), left, 0.004f);
  EXPECT_NEAR(leant(-0.7f), 0.0f, 0.004f);
}

// The depth is bound between the graph's textures and the scene's light.
TEST_F(PhShaderViewRender, APbrSurfaceIsLitTheSameBesideTheDepth) {
  auto light = std::make_shared<PhLightComponent3d>();
  light->setCastShadows(true);
  auto *lamp = add("Light");
  lamp->transform().setPosition({2.0f, 3.0f, -kWall});
  lamp->transform().lookAt(PhVector3f::Zero());
  lamp->addComponent(light);
  auto pbr = std::make_shared<PhPbrMaterial3dResource>();
  pbr->setBaseColor(PhColor(0.7f, 0.3f, 0.1f, 1.0f));
  pbr->setTransparent(true);
  pbr->setDoubleSided(false);
  pane->setMaterialAt(0, pbr);
  const PhColor expected = pixel(32, 32);
  EXPECT_GT(expected.r, 0.2f);

  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.3f, 0.1f, 1.0f));
  auto *texture = drawing.add<PhShaderTextureNode>();
  texture->setTexture("white");
  auto *times = drawing.add<PhShaderMathNode>();
  auto *fade = drawing.add<PhShaderDepthFadeNode>();
  fade->setDistance(1.0f);
  drawing.wire(texture, "color", times, "a");
  drawing.wire(fade, "fade", times, "b");
  drawing.wire(times, "out", surface, "opacity");
  compile(drawing);
  EXPECT_EQ(graph->program()->textures.size(), 1u);
  EXPECT_TRUE(graph->program()->reads.depth);
  pane->setMaterialAt(0, material);
  const PhColor seen = pixel(32, 32);
  EXPECT_NEAR(seen.r, expected.r, 0.02f);
  EXPECT_NEAR(seen.g, expected.g, 0.02f);
  EXPECT_NEAR(seen.b, expected.b, 0.02f);
}

// What is kept of a graph that was compiled says what it reads.
TEST_F(PhShaderViewRender, ReadsTheDepthWithoutTheCompiler) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  auto *fade = drawing.add<PhShaderDepthFadeNode>();
  fade->setDistance(4.0f);
  drawing.wire(fade, "fade", surface, "baseColor");
  // Which is red.
  auto *behind = drawing.add<PhShaderSceneColorNode>();
  drawing.wire(behind, "color", surface, "emission");
  compile(drawing);
  const PhColor expected = pixel(32, 32);
  EXPECT_NEAR(expected.r, 1.0f, 0.01f);
  EXPECT_NEAR(expected.g, std::pow(0.5f, 1.0f / 2.2f), 0.01f);
  const std::string file =
      PhFilePath::toUtf8(project.path / "Fade.shadergraph");
  ASSERT_TRUE(graph->saveSource(file));

  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  providers.remove(PhShaderGraphCompiler::kKind, "shadercross");
  auto shipped = std::make_shared<PhShaderGraphResource>();
  shipped->loadSource(file);
  shipped->setId(graph->id());
  shipped->load();
  EXPECT_TRUE(shipped->waitBuilt(30s));
  EXPECT_EQ(shipped->status().severity, PhSeverity::Ok)
      << shipped->status().message;
  material->setGraph(PhRef<PhShaderGraphResource>(shipped));
  EXPECT_TRUE(pane->readsSceneDepth());
  EXPECT_TRUE(pane->readsSceneColor());
  EXPECT_NEAR(pixel(32, 32).g, expected.g, 0.01f);
  EXPECT_NEAR(pixel(32, 32).r, expected.r, 0.01f);
  providers.add<PhShaderGraphCompiler>(
      std::make_shared<PhShaderCross>(bundle()));
}
