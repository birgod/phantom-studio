#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhProviderServer.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <os/PhFilePath.hpp>
#include <render/PhPostProcessChain.hpp>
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
#include <scene/3d/components/PhFogComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include "PhShaderCross.hpp"
#include "PhShaderGraphTesting.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderSurfaceNode.hpp"
#include "PhShaderTextureNodes.hpp"
#include "PhShaderWriter.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <future>
#include <map>
#include <memory>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

// ── Writing the shader ───────────────────────────────────────────────────────

TEST(PhShaderWriter, ConvertsBetweenWidths) {
  EXPECT_EQ(phShaderConvert("v", 3, 3), "v");
  EXPECT_EQ(phShaderConvert("v", 1, 3), "(float3)(v)");
  EXPECT_EQ(phShaderConvert("v", 4, 1), "(v).x");
  EXPECT_EQ(phShaderConvert("v", 4, 3), "(v).xyz");
  EXPECT_EQ(phShaderConvert("v", 2, 4), "float4(v, 0.0, 1.0)");
}

TEST(PhShaderWriter, AsksForASurface) {
  Drawing drawing;
  drawing.add<PhShaderColorNode>();
  const auto source = written(drawing);
  ASSERT_EQ(source.issues.size(), 1u);
  EXPECT_TRUE(source.code.empty());
}

TEST(PhShaderWriter, WritesOnlyWhatTheSurfaceReads) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *read = drawing.add<PhShaderColorNode>();
  auto *unread = drawing.add<PhShaderColorNode>();
  read->setParameter("tint");
  unread->setParameter("unused");
  drawing.wire(read, "color", surface, "baseColor");
  const auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  ASSERT_EQ(source.program.values.size(), 1u);
  EXPECT_EQ(source.program.values[0].name, "tint");
  EXPECT_EQ(source.program.values[0].type, "color");
}

TEST(PhShaderWriter, NamesANodeInACircle) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *a = drawing.add<PhShaderMathNode>();
  auto *b = drawing.add<PhShaderMathNode>();
  drawing.wire(a, "out", b, "a");
  drawing.wire(b, "out", a, "a");
  drawing.wire(b, "out", surface, "roughness");
  const auto source = written(drawing);
  ASSERT_EQ(source.issues.size(), 1u);
  EXPECT_EQ(source.issues[0].node, b->id());
}

TEST(PhShaderWriter, OneNameIsOneValueOfOneType) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *first = drawing.add<PhShaderFloatNode>();
  auto *second = drawing.add<PhShaderFloatNode>();
  first->setParameter("wear");
  second->setParameter("wear");
  drawing.wire(first, "out", surface, "roughness");
  drawing.wire(second, "out", surface, "metalness");
  EXPECT_EQ(written(drawing).program.values.size(), 1u);

  auto *color = drawing.add<PhShaderColorNode>();
  color->setParameter("wear");
  drawing.wire(color, "color", surface, "baseColor");
  const auto source = written(drawing);
  // Written first, so it is the two others that disagree with it.
  ASSERT_EQ(source.issues.size(), 2u);
  EXPECT_EQ(source.issues[0].node, second->id());
  EXPECT_EQ(source.issues[1].node, first->id());
}

TEST(PhShaderGraphPins, AreAWorldOfTheirOwn) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *color = drawing.add<PhShaderColorNode>();
  auto *log = drawing.graph.createNode("LogNode"); // takes anything
  ASSERT_TRUE(log);
  EXPECT_TRUE(PhGraphContainer::canConnect(color->findOutput("color"),
                                           surface->findInput("roughness")));
  EXPECT_FALSE(PhGraphContainer::canConnect(color->findOutput("color"),
                                            log->findInput("in")));
  for (const std::string &name : drawing.graph.nodeTypeNames())
    EXPECT_TRUE(name.starts_with("Shader")) << name;
  const auto playing = PhGraph().nodeTypeNames();
  EXPECT_EQ(std::ranges::count(playing, "ShaderColorNode"), 0);
}

// ── Compiling it ─────────────────────────────────────────────────────────────

class PhShaderCrossTest : public ::testing::Test {
protected:
  PhShaderCross compiler{bundle()};
  TempProject project;
  void SetUp() override { ASSERT_TRUE(compiler.isAvailable()) << bundle(); }
};

TEST_F(PhShaderCrossTest, TheLayoutIsNoPartOfTheShader) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  const auto before =
      compiler.generate(drawing.model(), drawing.graph.family());
  surface->setPosition({500.0f, 20.0f});
  const auto after = compiler.generate(drawing.model(), drawing.graph.family());
  EXPECT_EQ(before.key, after.key);
  surface->setRoughness(0.25f);
  EXPECT_NE(before.key,
            compiler.generate(drawing.model(), drawing.graph.family()).key);
}

TEST_F(PhShaderCrossTest, SaysAtWhichNodeTheCompilerStopped) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *color = drawing.add<PhShaderColorNode>();
  drawing.wire(color, "color", surface, "baseColor");
  auto source = compiler.generate(drawing.model(), drawing.graph.family());
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  const std::string mark = "node:" + color->id() + "\"\n";
  const size_t at = source.code.find(mark);
  ASSERT_NE(at, std::string::npos) << source.code;
  source.code.insert(at + mark.size(), "nonsense = 1.0;\n");
  const auto issues = compiler.compile(
      source.code, PhFilePath::toUtf8(project.path / "broken"),
      PhShaderGraphCompiler::Stage::Fragment);
  ASSERT_FALSE(issues.empty());
  EXPECT_EQ(issues[0].node, color->id());
  EXPECT_NE(issues[0].message.find("nonsense"), std::string::npos);
}

// Every kind of node, with each choice it has, compiles both unwired and fed
// something wider than one number.
TEST_F(PhShaderCrossTest, EveryNodeCompiles) {
  std::vector<std::pair<std::string, std::future<std::string>>> running;
  PhGraph catalog;
  catalog.setFamily(PhShaderGraphResource::kFamily);
  const auto names = catalog.nodeTypeNames();
  ASSERT_GE(names.size(), 20u);
  for (const std::string &name : names) {
    if (name == "ShaderSurfaceNode")
      continue;
    std::string choice;
    int choices = 1;
    if (name == "ShaderMathNode")
      choice = "operation", choices = 9;
    else if (name == "ShaderVectorMathNode")
      choice = "operation", choices = 4;
    else if (name == "ShaderFunctionNode")
      choice = "function", choices = 14;
    else if (name == "ShaderTextureNode")
      choice = "content", choices = 2;
    else if (name == "ShaderGradientNode")
      choice = "shape", choices = 3;
    else if (name == "ShaderPolarNode")
      choice = "conversion", choices = 2;
    for (int c = 0; c < choices; ++c)
      for (const bool wired : {false, true}) {
        Drawing drawing;
        auto *surface = drawing.add<PhShaderSurfaceNode>();
        auto *node = drawing.graph.createNode(name);
        ASSERT_TRUE(node) << name;
        if (!choice.empty())
          node->setProperty(choice, PhVariant(int64_t(c)));
        if (wired) {
          auto *source = drawing.add<PhShaderColorNode>();
          for (auto *port : node->inputs())
            drawing.wire(source, "color", node, port->name().c_str());
        }
        // All of its outputs are read.
        const char *sinks[] = {"baseColor", "roughness", "emission",
                               "metalness", "opacity"};
        size_t sink = 0;
        for (auto *port : node->outputs())
          drawing.wire(node, port->name().c_str(), surface, sinks[sink++]);
        // And moves the vertices, but for what cannot.
        if (name != "ShaderCameraNode" && name != "ShaderFresnelNode" &&
            name != "ShaderNormalMapNode" && name != "ShaderPixelWidthNode")
          drawing.wire(node, node->outputs().front()->name().c_str(), surface,
                       "offset");
        std::string label =
            name + "/" + std::to_string(c) + (wired ? " wired" : " unwired");
        running.emplace_back(
            std::move(label),
            std::async(std::launch::async, [this, model = drawing.model()] {
              return text(compiled(compiler, model,
                                   PhShaderGraphResource::kFamily,
                                   project.path));
            }));
        // A few at once: each is a program of its own.
        if (running.size() >= 8)
          running[running.size() - 8].second.wait();
      }
  }
  for (auto &[label, result] : running)
    EXPECT_EQ(result.get(), "") << label;
}

// ── Drawing with it ──────────────────────────────────────────────────────────

class PhShaderGraphRender : public ::testing::Test {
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
  PhMeshRendererComponent3d *renderer = nullptr;
  std::shared_ptr<PhShaderGraphResource> graph;
  std::shared_ptr<PhGraphMaterial3dResource> material;

  // A plane lit by one white light, seen from above.
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    scene.setAmbientLight(PhColor(0.1f, 0.1f, 0.1f, 1.0f));
    auto *plane =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Plane"));
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(10.0f, 10.0f))));
    plane->addComponent(std::move(mesh));
    auto meshRenderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer = meshRenderer.get();
    plane->addComponent(std::move(meshRenderer));

    auto *lightNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Light"));
    lightNode->transform().setPosition({2.0f, 4.0f, 1.0f});
    lightNode->transform().lookAt(PhVector3f::Zero());
    lightNode->addComponent(std::make_shared<PhLightComponent3d>());

    auto *cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 6.0f, 0.01f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());

    graph = std::make_shared<PhShaderGraphResource>();
    material = std::make_shared<PhGraphMaterial3dResource>();
    material->setGraph(PhRef<PhShaderGraphResource>(graph));
  }

  void show(const Drawing &drawing) {
    graph->setModel(drawing.model());
    ASSERT_TRUE(graph->waitBuilt(30s));
  }

  PhColor center(std::shared_ptr<PhMaterial3dResource> drawnWith) {
    renderer->setMaterialAt(0, std::move(drawnWith));
    PhScene3dRenderer view;
    view.setSize(64, 64);
    view.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    view.postProcess().setToneMapping(PhToneMapping::None);
    if (!view.render(scene) || !view.image()) {
      ADD_FAILURE() << "nothing rendered";
      return {};
    }
    return view.image()->getPixel(32, 32);
  }
  PhColor center() { return center(material); }
};

bool PhShaderGraphRender::_engineReady = false;

#define EXPECT_COLOR(actual, red, green, blue)                                 \
  do {                                                                         \
    const PhColor c = actual;                                                  \
    EXPECT_NEAR(c.r, red, 0.02f);                                              \
    EXPECT_NEAR(c.g, green, 0.02f);                                            \
    EXPECT_NEAR(c.b, blue, 0.02f);                                             \
  } while (0)

// The same numbers in a graph and in the PBR material come out the same: one
// lighting code draws both.
TEST_F(PhShaderGraphRender, APbrSurfaceIsThePbrMaterials) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto pbr = std::make_shared<PhPbrMaterial3dResource>();
  for (const float metalness : {0.0f, 1.0f})
    for (const float roughness : {0.3f, 0.9f}) {
      surface->setBaseColor(PhColor(0.7f, 0.3f, 0.1f, 1.0f));
      surface->setMetalness(metalness);
      surface->setRoughness(roughness);
      pbr->setBaseColor(surface->baseColor());
      pbr->setBaseMetalness(metalness);
      pbr->setSpecularRoughness(roughness);
      show(drawing);
      ASSERT_TRUE(graph->program()) << graph->status().message;
      const PhColor expected = center(pbr);
      EXPECT_GT(expected.r, 0.05f);
      EXPECT_COLOR(center(), expected.r, expected.g, expected.b);
    }
}

// With what stands beside it keeping light out too, which both read of the
// view.
TEST_F(PhShaderGraphRender, APbrSurfaceIsAsOccluded) {
  auto *block = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Block"));
  block->transform().setPosition({0.55f, 0.5f, 0.0f});
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 4.0f))));
  block->addComponent(std::move(mesh));
  block->addComponent(std::make_shared<PhMeshRendererComponent3d>());
  scene.setAmbientLight(PhColor(0.8f, 0.8f, 0.8f, 1.0f));

  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto pbr = std::make_shared<PhPbrMaterial3dResource>();
  surface->setBaseColor(PhColor(0.7f, 0.3f, 0.1f, 1.0f));
  pbr->setBaseColor(surface->baseColor());
  show(drawing);
  ASSERT_TRUE(graph->program()) << graph->status().message;
  const PhColor open = center();
  auto occlusion = std::make_shared<PhAmbientOcclusionComponent3d>();
  // As far as its top: from above that is all there is of it.
  occlusion->setRadius(2.0f);
  scene.rootNode()->addComponent(occlusion);
  const PhColor expected = center(pbr);
  EXPECT_LT(expected.r, open.r - 0.04f);
  EXPECT_COLOR(center(), expected.r, expected.g, expected.b);
}

// One that blends fogs itself, one that covers is fogged with the picture.
TEST_F(PhShaderGraphRender, IsAsFarInTheFogBlendingAsCovering) {
  auto fog = std::make_shared<PhFogComponent3d>();
  fog->setColor(PhColor(0.2f, 0.4f, 0.8f, 1.0f));
  fog->setFalloff(0.0f);
  scene.rootNode()
      ->addChild(std::make_unique<PhNode3d>("Fog"))
      ->addComponent(fog);
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.3f, 0.1f, 1.0f));
  for (const auto shading : {PhShaderSurfaceNode::Shading::Unlit,
                             PhShaderSurfaceNode::Shading::Pbr}) {
    surface->setShading(shading);
    show(drawing);
    ASSERT_TRUE(graph->program()) << graph->status().message;
    fog->setDensity(0.0f);
    material->setTransparent(false);
    const PhColor clear = center();
    fog->setDensity(0.1f);
    const PhColor covering = center();
    EXPECT_GT(covering.b, clear.b + 0.1f);
    material->setTransparent(true);
    EXPECT_COLOR(center(), covering.r, covering.g, covering.b);
  }
}

TEST_F(PhShaderGraphRender, AMaterialSetsItsOwnValuesOfASharedShader) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  auto *color = drawing.add<PhShaderColorNode>();
  color->setParameter("tint");
  color->setValue(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  auto *amount = drawing.add<PhShaderFloatNode>();
  amount->setParameter("amount");
  amount->setValue(1.0f);
  auto *times = drawing.add<PhShaderMathNode>();
  drawing.wire(color, "color", times, "a");
  drawing.wire(amount, "out", times, "b");
  drawing.wire(times, "out", surface, "baseColor");
  show(drawing);
  const auto program = graph->program();
  ASSERT_TRUE(program) << graph->status().message;

  EXPECT_COLOR(center(), 1.0f, 0.0f, 0.0f);
  auto numbers = std::make_shared<std::vector<PhVariant>>(
      std::vector<PhVariant>{0.0, 1.0, 1.0, 1.0});
  material->setValue("tint", PhVariant(numbers));
  EXPECT_COLOR(center(), 0.0f, 1.0f, 1.0f);
  material->setValue("amount", PhVariant(0.0));
  EXPECT_COLOR(center(), 0.0f, 0.0f, 0.0f);

  auto other = std::make_shared<PhGraphMaterial3dResource>();
  other->setGraph(PhRef<PhShaderGraphResource>(graph));
  EXPECT_COLOR(center(other), 1.0f, 0.0f, 0.0f);
  EXPECT_EQ(graph->program(), program) << "values are not compiled in";
}

// Six metres up, 64 pixels see 6.93 m of the ground from top to bottom, and the
// camera's aspect as much across.
TEST_F(PhShaderGraphRender, KnowsHowWideAPixelIs) {
  for (const bool wired : {false, true}) {
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
    auto *width = drawing.add<PhShaderPixelWidthNode>();
    if (wired)
      drawing.wire(drawing.add<PhShaderGeometryNode>(), "position", width,
                   "in");
    auto *times = drawing.add<PhShaderMathNode>();
    times->setProperty("b", PhVariant(5.0));
    drawing.wire(width, "out", times, "a");
    drawing.wire(times, "out", surface, "baseColor");
    show(drawing);
    ASSERT_TRUE(graph->program()) << graph->status().message;
    const float down = std::pow(5.0f * 6.928f / 64.0f, 1.0f / 2.2f);
    const float across =
        std::pow(5.0f * 6.928f / 64.0f * 16.0f / 9.0f, 1.0f / 2.2f);
    if (wired) // the ground is flat: nothing changes upwards
      EXPECT_COLOR(center(), across, 0.0f, down);
    else
      EXPECT_COLOR(center(), across, across, across);
  }
}

TEST_F(PhShaderGraphRender, ReadsTheTextureAMaterialSets) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  auto *picture = drawing.add<PhShaderTextureNode>();
  picture->setTexture("picture");
  picture->setContent(PhShaderTextureNode::Content::Data);
  drawing.wire(picture, "color", surface, "baseColor");
  show(drawing);
  ASSERT_TRUE(graph->program()) << graph->status().message;
  EXPECT_EQ(material->textures().count("picture"), 1u)
      << "offered before it is chosen";
  EXPECT_COLOR(center(), 1.0f, 1.0f, 1.0f);

  auto image = std::make_shared<PhImage>(1, 1, PhImage::Format::RGBA8);
  const uint8_t green[4] = {0, 255, 0, 255};
  std::memcpy(image->data(), green, 4);
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  texture->prepareGpuResources();
  material->setTexture("picture", texture);
  EXPECT_COLOR(center(), 0.0f, 1.0f, 0.0f);
}

TEST_F(PhShaderGraphRender, AnEditIsDrawnAndABrokenOneIsNot) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  surface->setBaseColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  show(drawing);
  EXPECT_COLOR(center(), 1.0f, 0.0f, 0.0f);
  surface->setBaseColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  show(drawing);
  EXPECT_COLOR(center(), 0.0f, 1.0f, 0.0f);
  // What lets the replaced shader's pipelines go.
  PhEngine::instance().update();
  EXPECT_COLOR(center(), 0.0f, 1.0f, 0.0f);

  auto *a = drawing.add<PhShaderMathNode>();
  auto *b = drawing.add<PhShaderMathNode>();
  drawing.wire(a, "out", b, "a");
  drawing.wire(b, "out", a, "a");
  drawing.wire(b, "out", surface, "baseColor");
  show(drawing);
  ASSERT_EQ(graph->issues().size(), 1u);
  EXPECT_EQ(graph->issues()[0].node, b->id());
  EXPECT_EQ(graph->status().severity, PhSeverity::Error);
  EXPECT_COLOR(center(), 0.0f, 1.0f, 0.0f);
}

TEST_F(PhShaderGraphRender, ReadingTheClockKeepsItMoving) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  show(drawing);
  EXPECT_FALSE(material->hasLiveTexture());
  auto *time = drawing.add<PhShaderTimeNode>();
  drawing.wire(time, "sine", surface, "roughness");
  show(drawing);
  EXPECT_TRUE(material->hasLiveTexture());
}

TEST_F(PhShaderGraphRender, TimeIsTheScenes) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  drawing.wire(drawing.add<PhShaderTimeNode>(), "sine", surface, "baseColor");
  show(drawing);
  EXPECT_COLOR(center(), 0.0f, 0.0f, 0.0f);
  scene.advanceContent(1.5707963);
  EXPECT_COLOR(center(), 1.0f, 1.0f, 1.0f);
}

// An exported project: the shaders, and nothing that makes them.
TEST_F(PhShaderGraphRender, DrawsWhatWasCompiledWithoutTheCompiler) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  surface->setBaseColor(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  const std::string file =
      PhFilePath::toUtf8(project.path / "Blue.shadergraph");
  show(drawing);
  ASSERT_TRUE(graph->program()) << graph->status().message;
  ASSERT_TRUE(graph->saveSource(file));

  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  providers.remove(PhShaderGraphCompiler::kKind, "shadercross");
  auto shipped = std::make_shared<PhShaderGraphResource>();
  shipped->loadSource(file);
  shipped->setId(graph->id()); // as the asset server names it afterwards
  shipped->load();
  EXPECT_TRUE(shipped->waitBuilt(30s));
  EXPECT_EQ(shipped->status().severity, PhSeverity::Ok)
      << shipped->status().message;
  material->setGraph(PhRef<PhShaderGraphResource>(shipped));
  EXPECT_COLOR(center(), 0.0f, 0.0f, 1.0f);

  // Another graph under the same name: the shader there is still draws.
  surface->setRoughness(0.1f);
  shipped->setModel(drawing.model());
  EXPECT_TRUE(shipped->waitBuilt(30s));
  EXPECT_EQ(shipped->status().severity, PhSeverity::Warning);
  EXPECT_TRUE(shipped->program());
  providers.add<PhShaderGraphCompiler>(
      std::make_shared<PhShaderCross>(bundle()));
}
