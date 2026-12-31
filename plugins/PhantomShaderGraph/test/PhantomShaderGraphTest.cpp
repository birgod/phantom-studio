#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhProviderServer.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphMeta.hpp>
#include <graph/PhGraphPort.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSurfaceMaterial3dResource.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/graph/PhParticleGraphResource.hpp>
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
#include "PhShaderLogicNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderObjectNodes.hpp"
#include "PhShaderPatternNodes.hpp"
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
#include <set>
#include <utility>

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

TEST(PhShaderWriter, AValueSaysWhatItMayBe) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *plain = drawing.add<PhShaderFloatNode>();
  plain->setParameter("wear");
  auto *ranged = drawing.add<PhShaderFloatNode>();
  ranged->setParameter("wear");
  ranged->setMin(0.0f);
  ranged->setMax(2.0f);
  drawing.wire(plain, "out", surface, "roughness");
  drawing.wire(ranged, "out", surface, "metalness");
  auto *on = drawing.add<PhShaderBoolNode>();
  on->setParameter("on");
  on->setValue(true);
  drawing.wire(on, "out", surface, "coatWeight");
  auto *kind = drawing.add<PhShaderChoiceNode>();
  kind->setParameter("kind");
  kind->setChoices("Wood\n\nStone\nGlass");
  kind->setValue(7);
  EXPECT_EQ(kind->valueOptions(), "0\tWood\n1\tStone\n2\tGlass\n");
  drawing.wire(kind, "out", surface, "emissionLuminance");
  auto *four = drawing.add<PhShaderVector4Node>();
  four->setParameter("four");
  four->setValue({1.0f, 2.0f, 3.0f, 4.0f});
  drawing.wire(four, "out", surface, "emission");

  const auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  std::map<std::string, PhShaderGraphParameter> values;
  for (const auto &value : source.program.values)
    values[value.name] = value;
  ASSERT_EQ(values.size(), 4u);
  EXPECT_EQ(values["wear"].min, 0.0f);
  EXPECT_EQ(values["wear"].max, 2.0f) << "whichever node says so";
  EXPECT_EQ(values["on"].type, "bool");
  EXPECT_EQ(values["on"].value[0], 1.0f);
  EXPECT_EQ(values["kind"].type, "float");
  EXPECT_EQ(values["kind"].value[0], 2.0f) << "no more than there are";
  ASSERT_EQ(values["kind"].choices.size(), 3u);
  EXPECT_EQ(values["kind"].choices[1].name, "Stone");
  EXPECT_EQ(values["kind"].choices[1].value, 1.0f);
  EXPECT_EQ(values["four"].type, "float4");
  EXPECT_EQ(values["four"].value[3], 4.0f);

  kind->setChoices("");
  ASSERT_EQ(written(drawing).issues.size(), 1u);
  EXPECT_EQ(written(drawing).issues[0].node, kind->id());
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
  for (const std::string &name : drawing.graph.nodeTypeNames()) {
    const PhTypeInfo *type = PhTypeRegistry::findType(name);
    // What draws a graph in parts is for any.
    EXPECT_TRUE(name.starts_with("Shader") ||
                (type && type->inheritedMeta(PhMeta::GraphFamily) == "*"))
        << name;
  }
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

// A file made before the plugin was on has of each node its kind, where it is
// and the pins that are wired, not knowing what they are of.
TEST_F(PhShaderCrossTest, ANewOneIsTheSameMadeBeforeThePluginWasOn) {
  for (const auto &[family, file] :
       {std::pair{PhShaderGraphResource::kFamily,
                  PhShaderGraphResource::newFile("")},
        std::pair{PhLayerShaderResource::kFamily,
                  PhLayerShaderResource::newFile("")},
        std::pair{PhParticleGraphResource::kFamily,
                  PhParticleGraphResource::newFile("")},
        std::pair{PhGeometryGraphResource::kFamily,
                  PhGeometryGraphResource::newFile("Solid")}}) {
    SCOPED_TRACE(family);
    const PhArchive now = PhArchive::parse(file, PhArchive::Format::YAML);
    std::set<std::string> wired;
    for (const auto &wire : now.find("connections")->elements())
      for (const char *end : {"fromPortId", "toPortId"})
        wired.insert(wire.value(end, std::string()));
    PhArchive before = now;
    PhArchive nodes = PhArchive::array();
    for (const auto &node : now.find("nodes")->elements()) {
      PhArchive bare = PhArchive::object();
      for (const char *key : {"__type", "id", "position"})
        bare[key] = *node.find(key);
      PhArchive ports = PhArchive::array();
      for (PhArchive port : node.find("ports")->elements())
        if (wired.contains(port.value("id", std::string()))) {
          port.remove("value");
          port["dataType"] = "any";
          ports.push(std::move(port));
        }
      bare["ports"] = std::move(ports);
      nodes.push(std::move(bare));
    }
    before["nodes"] = std::move(nodes);
    const auto expected = compiler.generate(now, family);
    const auto made = compiler.generate(before, family);
    EXPECT_EQ(text(made.issues), "");
    EXPECT_FALSE(made.code.empty());
    EXPECT_EQ(made.code, expected.code);
    EXPECT_EQ(text(compiled(compiler, before, family, project.path)), "");
  }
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
  const auto issues =
      compiler.compile(source.code, PhFilePath::toUtf8(project.path / "broken"),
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
    // A comment, a group: nothing of its own to compile.
    if (!name.starts_with("Shader"))
      continue;
    // The light's own have a test of theirs.
    if (name == "ShaderSurfaceNode" || name == "ShaderLightNode")
      continue;
    std::string choice;
    int choices = 1;
    if (name == "ShaderMathNode")
      choice = "operation", choices = 10;
    else if (name == "ShaderVectorMathNode")
      choice = "operation", choices = 4;
    else if (name == "ShaderFunctionNode")
      choice = "function", choices = 22;
    else if (name == "ShaderTextureNode")
      choice = "content", choices = 2;
    else if (name == "ShaderGradientNode")
      choice = "shape", choices = 3;
    else if (name == "ShaderCompareNode")
      choice = "comparison", choices = 6;
    else if (name == "ShaderLogicNode")
      choice = "operation", choices = 3;
    else if (name == "ShaderShapeNode")
      choice = "shape", choices = 4;
    else if (name == "ShaderTilesNode")
      choice = "layout", choices = 3;
    else if (name == "ShaderPanoramaNode")
      choice = "layout", choices = 3;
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
            name != "ShaderNormalMapNode" && name != "ShaderPixelWidthNode" &&
            name != "ShaderScreenPositionNode" &&
            name != "ShaderSceneDepthNode" && name != "ShaderDepthFadeNode" &&
            name != "ShaderPanoramaNode" && name != "ShaderParallaxNode" &&
            name != "ShaderSceneColorNode" && name != "ShaderRefractionNode" &&
            name != "ShaderAmbientLightNode" && name != "ShaderSideNode" &&
            name != "ShaderTangentNode" && name != "ShaderHeightNormalNode")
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
    // The pixel by itself: smoothed, one beside an edge has some of the next.
    view.postProcess().setFxaaEnabled(false);
    if (!view.render(scene) || !view.image()) {
      ADD_FAILURE() << "nothing rendered";
      return {};
    }
    return view.image()->getPixel(32, 32);
  }
  PhColor center() { return center(material); }

  // What an output comes to at the middle of the plane, which is the middle of
  // its UV map: a number from 0 to 1, or the first three of a colour.
  PhColor at(Drawing &drawing, PhGraphNode *node, const char *out) {
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
    drawing.wire(node, out, surface, "baseColor");
    show(drawing);
    EXPECT_TRUE(graph->program()) << graph->status().message;
    const PhColor seen = center();
    drawing.graph.removeNode(surface);
    return PhColor(std::pow(seen.r, 2.2f), std::pow(seen.g, 2.2f),
                   std::pow(seen.b, 2.2f), 1.0f);
  }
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

TEST_F(PhShaderGraphRender, APbrSurfaceHasAllThePbrMaterialHas) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto pbr = std::make_shared<PhPbrMaterial3dResource>();
  surface->setBaseColor(PhColor(0.7f, 0.3f, 0.1f, 1.0f));
  surface->setRoughness(0.4f);
  pbr->setBaseColor(surface->baseColor());
  pbr->setSpecularRoughness(0.4f);
  const auto same = [&](const char *what) {
    show(drawing);
    ASSERT_TRUE(graph->program()) << graph->status().message;
    const PhColor expected = center(pbr);
    SCOPED_TRACE(what);
    EXPECT_COLOR(center(), expected.r, expected.g, expected.b);
  };
  const PhColor plain = center(pbr);
  surface->setSpecularIor(2.5f);
  pbr->setSpecularIor(2.5f);
  surface->setSpecularColor(PhColor(0.0f, 0.2f, 1.0f, 1.0f));
  pbr->setSpecularColor(surface->specularColor());
  same("specularColor");
  surface->setDiffuseRoughness(1.0f);
  pbr->setBaseDiffuseRoughness(1.0f);
  same("diffuseRoughness");
  EXPECT_GT(std::abs(center(pbr).r - plain.r), 0.02f) << "it is seen";
  surface->setCoatWeight(1.0f);
  surface->setCoatRoughness(0.5f);
  surface->setCoatIor(2.8f);
  pbr->setCoatWeight(1.0f);
  pbr->setCoatRoughness(0.5f);
  pbr->setCoatIor(2.8f);
  same("coatIor");
  const PhColor light = center(pbr);
  surface->setCoatDarkening(0.8f);
  pbr->setCoatDarkening(0.8f);
  same("coatDarkening");
  EXPECT_GT(std::abs(center(pbr).r - light.r), 0.02f) << "it is seen";
  // So dark the colour of the coat would hardly show.
  surface->setCoatDarkening(0.0f);
  pbr->setCoatDarkening(0.0f);
  const PhColor clear = center(pbr);
  surface->setCoatColor(PhColor(0.9f, 0.4f, 0.1f, 1.0f));
  pbr->setCoatColor(surface->coatColor());
  same("coatColor");
  EXPECT_GT(std::abs(center(pbr).b - clear.b), 0.02f) << "it is seen";
  const PhColor tinted = center(pbr);
  surface->setCoatAnisotropy(0.8f);
  pbr->setCoatRoughnessAnisotropy(0.8f);
  same("coatAnisotropy");
  const PhColor drawn = center(pbr);
  EXPECT_GT(std::abs(drawn.g - tinted.g), 0.02f) << "it is seen";
  auto *across = drawing.add<PhShaderTangentNode>();
  drawing.wire(across, "bitangent", surface, "coatTangent");
  pbr->setGeometryCoatTangentRotation(90.0f);
  same("coatTangent");
  EXPECT_GT(std::abs(center(pbr).g - drawn.g), 0.02f) << "it is seen";
  surface->setCoatWeight(0.0f);
  pbr->setCoatWeight(0.0f);
  const PhColor bare = center(pbr);
  surface->setThinFilmWeight(0.9f);
  // What takes the most of blue, which is what this one mirrors.
  surface->setThinFilmThickness(0.26f);
  surface->setThinFilmIor(1.3f);
  pbr->setThinFilmWeight(0.9f);
  pbr->setThinFilmThickness(0.26f);
  pbr->setThinFilmIor(1.3f);
  same("thinFilm");
  EXPECT_GT(std::abs(center(pbr).g - bare.g) + std::abs(center(pbr).b - bare.b),
            0.02f)
      << "it is seen";
  surface->setThinFilmWeight(0.0f);
  pbr->setThinFilmWeight(0.0f);
  const PhColor round = center(pbr);
  surface->setAnisotropy(0.8f);
  pbr->setSpecularRoughnessAnisotropy(0.8f);
  same("anisotropy");
  const PhColor along = center(pbr);
  EXPECT_GT(std::abs(along.b - round.b), 0.02f) << "it is seen";
  // The other way about.
  auto *tangent = drawing.add<PhShaderTangentNode>();
  drawing.wire(tangent, "bitangent", surface, "tangent");
  pbr->setGeometryTangentRotation(90.0f);
  same("tangent");
  const PhColor turned = center(pbr);
  surface->setFuzzWeight(0.9f);
  surface->setFuzzColor(PhColor(0.0f, 0.4f, 1.0f, 1.0f));
  surface->setFuzzRoughness(0.9f);
  pbr->setFuzzWeight(0.9f);
  pbr->setFuzzColor(surface->fuzzColor());
  pbr->setFuzzRoughness(0.9f);
  same("fuzz");
  EXPECT_GT(std::abs(center(pbr).g - turned.g), 0.01f) << "it is seen";
}

// At the soft edge of a cutout, too, it hides what is behind it: only where it
// is laid over that does its opacity say how much.
TEST_F(PhShaderGraphRender, ACutoutIsAllThereOrNotAtAll) {
  for (const auto shading : {PhShaderSurfaceNode::Shading::Unlit,
                             PhShaderSurfaceNode::Shading::Pbr}) {
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setShading(shading);
    material->setAlphaCutoff(0.5f);
    show(drawing);
    ASSERT_TRUE(graph->program()) << graph->status().message;
    const PhColor whole = center();
    EXPECT_GT(whole.g, 0.1f);
    surface->setOpacity(0.6f);
    show(drawing);
    const PhColor edge = center();
    EXPECT_FLOAT_EQ(edge.a, 1.0f);
    EXPECT_COLOR(edge, whole.r, whole.g, whole.b);
    surface->setOpacity(0.4f);
    show(drawing);
    EXPECT_COLOR(center(), 0.0f, 0.0f, 0.0f);
  }
}

// Leant to where it mirrors the light, a surface that is only its coat shines.
TEST_F(PhShaderGraphRender, ACoatFacesTheWayTheGraphSays) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  surface->setSpecularWeight(0.0f);
  surface->setCoatWeight(1.0f);
  surface->setCoatRoughness(0.4f);
  show(drawing);
  ASSERT_TRUE(graph->program()) << graph->status().message;
  const PhColor flat = center();
  auto *leant = drawing.add<PhShaderVector3Node>();
  leant->setValue(PhVector3f(0.436f, 1.873f, 0.218f));
  drawing.wire(leant, "out", surface, "normal");
  show(drawing);
  ASSERT_TRUE(graph->program()) << graph->status().message;
  const PhColor shining = center();
  EXPECT_GT(shining.g, flat.g + 0.05f);
  // Smooth over what is uneven.
  auto *mesh = drawing.add<PhShaderGeometryNode>();
  drawing.wire(mesh, "normal", surface, "coatNormal");
  show(drawing);
  ASSERT_TRUE(graph->program()) << graph->status().message;
  EXPECT_COLOR(center(), flat.r, flat.g, flat.b);

  // Uneven over what is smooth.
  Drawing other;
  auto *smooth = other.add<PhShaderSurfaceNode>();
  smooth->setBaseColor(surface->baseColor());
  smooth->setSpecularWeight(0.0f);
  smooth->setCoatWeight(1.0f);
  smooth->setCoatRoughness(0.4f);
  auto *way = other.add<PhShaderVector3Node>();
  way->setValue(leant->value());
  other.wire(way, "out", smooth, "coatNormal");
  show(other);
  ASSERT_TRUE(graph->program()) << graph->status().message;
  EXPECT_COLOR(center(), shining.r, shining.g, shining.b);
}

// Over a red plane, a green one that adds: what is behind stays, and fog dims
// what is added but adds no light of its own again.
TEST_F(PhShaderGraphRender, AnAdditiveSurfaceAddsItsLight) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  surface->setBaseColor(PhColor(0.0f, 0.5f, 0.0f, 1.0f));
  show(drawing);
  ASSERT_TRUE(graph->program()) << graph->status().message;
  auto red = std::make_shared<PhPbrMaterial3dResource>();
  red->setBaseColor(PhColor(0.8f, 0.0f, 0.0f, 1.0f));
  red->setSpecularWeight(0.0f);
  const PhColor behind = center(red);

  auto *over = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Glow"));
  over->transform().setPosition({0.0f, 1.0f, 0.0f});
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f))));
  over->addComponent(std::move(mesh));
  auto glow = std::make_shared<PhMeshRendererComponent3d>();
  glow->setMaterialAt(0, material);
  glow->setCastShadows(false);
  over->addComponent(glow);

  EXPECT_COLOR(center(red), 0.0f, std::pow(0.5f, 1.0f / 2.2f), 0.0f);
  EXPECT_FALSE(material->isTransparent());
  material->setAdditive(true);
  EXPECT_TRUE(material->isTransparent());
  EXPECT_COLOR(center(red), behind.r, std::pow(0.5f, 1.0f / 2.2f), behind.b);
  surface->setOpacity(0.5f);
  show(drawing);
  EXPECT_COLOR(center(red), behind.r, std::pow(0.25f, 1.0f / 2.2f), behind.b);

  auto fog = std::make_shared<PhFogComponent3d>();
  fog->setColor(PhColor(0.0f, 0.0f, 0.8f, 1.0f));
  fog->setFalloff(0.0f);
  fog->setDensity(0.1f);
  scene.rootNode()
      ->addChild(std::make_unique<PhNode3d>("Fog"))
      ->addComponent(fog);
  const PhColor fogged = center(red);
  over->transform().setPosition({50.0f, 1.0f, 0.0f});
  const PhColor without = center(red);
  EXPECT_NEAR(fogged.b, without.b, 0.02f);
  EXPECT_GT(fogged.g, without.g + 0.1f);
  EXPECT_LT(fogged.g, std::pow(0.25f, 1.0f / 2.2f) - 0.05f);
}

// Multiplied, screened and with whole highlights a graph's surface is the PBR
// material's, and its cutout is where that one's is.
TEST_F(PhShaderGraphRender, ComesTogetherWithWhatIsBehindAsThePbrMaterial) {
  using Surface = PhSurfaceMaterial3dResource;
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.3f, 0.1f, 1.0f));
  surface->setRoughness(0.4f);
  surface->setOpacity(0.6f);
  show(drawing);
  ASSERT_TRUE(graph->program()) << graph->status().message;
  auto pbr = std::make_shared<PhPbrMaterial3dResource>();
  pbr->setBaseColor(PhColor(0.7f, 0.3f, 0.1f, 0.6f));
  pbr->setSpecularRoughness(0.4f);

  auto *below = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Below"));
  below->transform().setPosition({0.0f, -0.5f, 0.0f});
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(10.0f, 10.0f))));
  below->addComponent(std::move(mesh));
  auto behind = std::make_shared<PhMeshRendererComponent3d>();
  auto plain = std::make_shared<PhPbrMaterial3dResource>();
  plain->setBaseColor(PhColor(0.2f, 0.5f, 0.6f, 1.0f));
  plain->setEmissionColor(PhColor(0.2f, 0.4f, 0.5f, 1.0f));
  plain->setEmissionLuminance(1.0f);
  behind->setMaterialAt(0, plain);
  below->addComponent(behind);

  const auto expectSame = [&](const char *what) {
    const PhColor expected = center(pbr);
    EXPECT_GT(expected.g, 0.05f) << what;
    SCOPED_TRACE(what);
    EXPECT_COLOR(center(), expected.r, expected.g, expected.b);
    return expected;
  };
  const auto both = [&](const auto &change) {
    change(static_cast<Surface &>(*material));
    change(static_cast<Surface &>(*pbr));
  };
  both([](Surface &each) { each.setTransparent(true); });
  const PhColor over = expectSame("over");
  both([](Surface &each) { each.setOpacityAffectsSpecular(false); });
  const PhColor whole = expectSame("whole highlights");
  EXPECT_GT(whole.b, over.b);
  both([](Surface &each) { each.setBlendMode(Surface::BlendMode::Multiply); });
  EXPECT_LT(expectSame("multiplied").r, over.r - 0.05f);
  both([](Surface &each) { each.setBlendMode(Surface::BlendMode::Screen); });
  EXPECT_GT(expectSame("screened").g, over.g + 0.05f);
  both([](Surface &each) {
    each.setBlendMode(Surface::BlendMode::Normal);
    each.setTransparentFaces(Surface::TransparentFaces::Nearest);
    each.setSmoothCutout(true);
    each.setAlphaCutoff(0.5f);
  });
  expectSame("nearest");
}

TEST_F(PhShaderGraphRender, ChoosesByACondition) {
  Drawing drawing;
  auto *compare = drawing.add<PhShaderCompareNode>();
  using Comparison = PhShaderCompareNode::Comparison;
  const auto so = [&](Comparison comparison, float a, float b) {
    compare->setComparison(comparison);
    compare->setA(a);
    compare->setB(b);
    return at(drawing, compare, "out").r > 0.5f;
  };
  EXPECT_TRUE(so(Comparison::Less, 1.0f, 2.0f));
  EXPECT_FALSE(so(Comparison::Less, 2.0f, 2.0f));
  EXPECT_TRUE(so(Comparison::LessOrEqual, 2.0f, 2.0f));
  EXPECT_FALSE(so(Comparison::Greater, 2.0f, 2.0f));
  EXPECT_TRUE(so(Comparison::GreaterOrEqual, 2.0f, 2.0f));
  EXPECT_TRUE(so(Comparison::Equal, 2.0f, 2.0005f));
  EXPECT_FALSE(so(Comparison::Equal, 2.0f, 2.1f));
  EXPECT_TRUE(so(Comparison::NotEqual, 2.0f, 2.1f));

  auto *logic = drawing.add<PhShaderLogicNode>();
  using Operation = PhShaderLogicNode::Operation;
  for (const bool a : {false, true})
    for (const bool b : {false, true}) {
      logic->setA(a);
      logic->setB(b);
      logic->setOperation(Operation::And);
      EXPECT_EQ(at(drawing, logic, "out").r > 0.5f, a && b);
      logic->setOperation(Operation::Or);
      EXPECT_EQ(at(drawing, logic, "out").r > 0.5f, a || b);
      logic->setOperation(Operation::ExclusiveOr);
      EXPECT_EQ(at(drawing, logic, "out").r > 0.5f, a != b);
    }
}

// A switch and a list, as a material sets them.
TEST_F(PhShaderGraphRender, AMaterialSwitchesAndChooses) {
  Drawing drawing;
  auto *on = drawing.add<PhShaderBoolNode>();
  on->setParameter("on");
  auto *kind = drawing.add<PhShaderChoiceNode>();
  kind->setParameter("kind");
  kind->setChoices("Red\nGreen\nBlue");
  auto *choose = drawing.add<PhShaderChooseNode>();
  drawing.wire(kind, "out", choose, "index");
  const PhColor colors[] = {{1.0f, 0.0f, 0.0f, 1.0f},
                            {0.0f, 1.0f, 0.0f, 1.0f},
                            {0.0f, 0.0f, 1.0f, 1.0f}};
  const char *pins[] = {"first", "second", "third"};
  for (int i = 0; i < 3; ++i) {
    auto *color = drawing.add<PhShaderColorNode>();
    color->setValue(colors[i]);
    drawing.wire(color, "color", choose, pins[i]);
  }
  auto *when = drawing.add<PhShaderIfNode>();
  drawing.wire(on, "out", when, "condition");
  drawing.wire(choose, "out", when, "whenTrue");
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  drawing.wire(when, "out", surface, "baseColor");
  show(drawing);
  ASSERT_TRUE(graph->program()) << graph->status().message;
  EXPECT_COLOR(center(), 0.0f, 0.0f, 0.0f);
  material->setValue("on", PhVariant(true));
  EXPECT_COLOR(center(), 1.0f, 0.0f, 0.0f);
  material->setValue("kind", PhVariant(1.0));
  EXPECT_COLOR(center(), 0.0f, 1.0f, 0.0f);
  material->setValue("kind", PhVariant(2.0));
  EXPECT_COLOR(center(), 0.0f, 0.0f, 1.0f);
}

TEST_F(PhShaderGraphRender, WorksOutTheAngles) {
  Drawing drawing;
  auto *function = drawing.add<PhShaderFunctionNode>();
  using Function = PhShaderFunctionNode::Function;
  const auto of = [&](Function what, float x) {
    function->setFunction(what);
    function->setIn(x);
    return at(drawing, function, "out").r;
  };
  EXPECT_NEAR(of(Function::Tangent, 0.5f), 0.5463f, 0.02f);
  EXPECT_NEAR(of(Function::ArcSine, 0.5f), 0.5236f, 0.02f);
  EXPECT_NEAR(of(Function::ArcCosine, 0.8f), 0.6435f, 0.02f);
  EXPECT_NEAR(of(Function::ArcCosine, 1.5f), 0.0f, 0.02f) << "a number";
  EXPECT_NEAR(of(Function::ArcTangent, 0.5f), 0.4636f, 0.02f);
  EXPECT_NEAR(of(Function::Truncate, -0.7f), 0.0f, 0.02f);
  EXPECT_NEAR(of(Function::Reciprocal, 4.0f), 0.25f, 0.02f);
  EXPECT_NEAR(of(Function::ToRadians, 45.0f), 0.7854f, 0.02f);
  EXPECT_NEAR(of(Function::ToDegrees, 0.01f), 0.573f, 0.02f);

  auto *math = drawing.add<PhShaderMathNode>();
  math->setOperation(PhShaderMathNode::Operation::ArcTangent2);
  math->setA(1.0f);
  math->setB(2.0f);
  EXPECT_NEAR(at(drawing, math, "out").r, 0.4636f, 0.02f);
  math->setA(0.0f);
  math->setB(0.0f);
  EXPECT_NEAR(at(drawing, math, "out").r, 0.0f, 0.02f);
}

TEST_F(PhShaderGraphRender, AGradientMapGoesThroughAllItsColors) {
  Drawing drawing;
  auto *map = drawing.add<PhShaderGradientMapNode>();
  const PhGradient gradient({{0.0f, PhColor(1.0f, 0.0f, 0.0f, 1.0f)},
                             {0.4f, PhColor(0.0f, 1.0f, 0.0f, 1.0f)},
                             {0.6f, PhColor(0.0f, 0.0f, 1.0f, 1.0f)},
                             {0.6f, PhColor(1.0f, 1.0f, 1.0f, 1.0f)},
                             {0.8f, PhColor(0.2f, 0.0f, 0.4f, 1.0f)}});
  map->setGradient(gradient);
  auto *amount = drawing.add<PhShaderFloatNode>();
  drawing.wire(amount, "out", map, "amount");
  for (const float x : {-1.0f, 0.1f, 0.4f, 0.5f, 0.59f, 0.61f, 0.7f, 2.0f}) {
    amount->setValue(x);
    const PhColor expected = gradient.color(x);
    SCOPED_TRACE(x);
    EXPECT_COLOR(at(drawing, map, "color"), expected.r, expected.g, expected.b);
  }
  // Kept in the file with all of them.
  PhGraph opened;
  ASSERT_TRUE(PhGraphArchive::loadGraph(opened, drawing.model()));
  for (PhGraphNode *node : opened.nodes())
    if (auto *read = dynamic_cast<PhShaderGradientMapNode *>(node))
      EXPECT_EQ(read->gradient(), gradient);
}

TEST_F(PhShaderGraphRender, AShapeSaysHowFarItsEdgeIs) {
  Drawing drawing;
  auto *shape = drawing.add<PhShaderShapeNode>();
  using Shape = PhShaderShapeNode::Shape;
  auto *less = drawing.add<PhShaderMathNode>(); // seen from 0 to 1
  less->setOperation(PhShaderMathNode::Operation::Add);
  less->setB(0.5f);
  drawing.wire(shape, "distance", less, "a");
  // The pixel is not quite at the middle of the map.
  const PhColor here = at(drawing, drawing.add<PhShaderUvNode>(), "uv");
  EXPECT_NEAR(here.r, 0.5f, 0.03f);
  EXPECT_NEAR(here.g, 0.5f, 0.03f);
  // That pixel, `x` and `y` from the shape's middle, up being up.
  const auto distance = [&](float x, float y) {
    shape->setCenter({here.r - x, here.g + y});
    return at(drawing, less, "out").r - 0.5f;
  };
  const auto mask = [&](float x, float y) {
    shape->setCenter({here.r - x, here.g + y});
    return at(drawing, shape, "mask").r;
  };
  shape->setExtent({0.4f, 0.4f});
  EXPECT_NEAR(distance(0.0f, 0.0f), -0.2f, 0.02f);
  EXPECT_NEAR(distance(0.3f, 0.0f), 0.1f, 0.02f);
  EXPECT_NEAR(distance(0.0f, 0.3f), 0.1f, 0.02f);
  EXPECT_NEAR(mask(0.1f, 0.1f), 1.0f, 0.02f);
  EXPECT_NEAR(mask(0.3f, 0.1f), 0.0f, 0.02f);

  shape->setShape(Shape::Rectangle);
  shape->setExtent({0.6f, 0.2f});
  EXPECT_NEAR(distance(0.2f, 0.0f), -0.1f, 0.02f);
  EXPECT_NEAR(distance(0.0f, 0.2f), 0.1f, 0.02f);
  EXPECT_NEAR(mask(0.28f, 0.08f), 1.0f, 0.02f);
  shape->setRounding(1.0f);
  EXPECT_NEAR(mask(0.28f, 0.08f), 0.0f, 0.02f) << "off with its corners";
  shape->setRounding(0.0f);
  shape->setAngle(90.0f);
  EXPECT_NEAR(distance(0.2f, 0.0f), 0.1f, 0.02f) << "it stands";

  // A triangle on its side: its corner on top is as far as the circle goes, its
  // side below half as far.
  shape->setShape(Shape::Polygon);
  shape->setExtent({0.8f, 0.8f});
  shape->setAngle(0.0f);
  shape->setSides(3.0f);
  EXPECT_NEAR(mask(0.0f, 0.35f), 1.0f, 0.02f);
  EXPECT_NEAR(mask(0.0f, 0.45f), 0.0f, 0.02f);
  EXPECT_NEAR(mask(0.0f, -0.15f), 1.0f, 0.02f);
  EXPECT_NEAR(mask(0.0f, -0.25f), 0.0f, 0.02f);
  EXPECT_NEAR(distance(0.0f, -0.4f), 0.2f, 0.02f);
  EXPECT_NEAR(distance(0.0f, 0.5f), 0.1f, 0.02f) << "from the corner";
  shape->setRounding(1.0f);
  EXPECT_NEAR(mask(0.0f, 0.35f), 0.0f, 0.02f);
  EXPECT_NEAR(distance(0.0f, 0.3f), 0.1f, 0.02f) << "the circle in it";

  // A star of five: a point on top, and below a corner between two, half as
  // far from the middle.
  shape->setShape(Shape::Star);
  shape->setSides(5.0f);
  shape->setInner(0.5f);
  shape->setRounding(0.0f);
  EXPECT_NEAR(mask(0.0f, 0.3f), 1.0f, 0.02f);
  EXPECT_NEAR(distance(0.0f, 0.5f), 0.1f, 0.02f) << "from the point";
  EXPECT_NEAR(distance(0.0f, 0.0f), -0.2f, 0.02f);
  EXPECT_NEAR(distance(0.0f, -0.2f), 0.0f, 0.02f) << "the corner";
  EXPECT_NEAR(mask(0.0f, -0.15f), 1.0f, 0.02f);
  EXPECT_NEAR(mask(0.0f, -0.25f), 0.0f, 0.02f);
  // Two points down, beside that corner.
  EXPECT_NEAR(mask(0.19f, -0.27f), 1.0f, 0.02f);
  EXPECT_NEAR(mask(-0.19f, -0.27f), 1.0f, 0.02f);
  shape->setRounding(1.0f);
  EXPECT_NEAR(distance(0.0f, 0.3f), 0.123f, 0.02f) << "as far as its sides";
}

// Of a regular grid, in space and flat, it is known what they are.
TEST_F(PhShaderGraphRender, ACellKnowsItsMiddleAndItsEdge) {
  Drawing drawing;
  auto *voronoi = drawing.add<PhShaderVoronoiNode>();
  voronoi->setScale(1.0f);
  voronoi->setIrregularity(0.0f);
  auto *flat = drawing.add<PhShaderVector2Node>();
  flat->setValue({3.8f, -1.5f});
  drawing.wire(flat, "out", voronoi, "position");
  EXPECT_NEAR(at(drawing, voronoi, "distance").r, 0.3f, 0.02f);
  EXPECT_NEAR(at(drawing, voronoi, "edge").r, 0.2f, 0.02f);
  // In space it is as far off the middle in z as well.
  drawing.graph.removeNode(flat);
  auto *space = drawing.add<PhShaderVector3Node>();
  space->setValue({3.8f, -1.5f, 7.1f});
  drawing.wire(space, "out", voronoi, "position");
  EXPECT_NEAR(at(drawing, voronoi, "distance").r, 0.5f, 0.02f);
  EXPECT_NEAR(at(drawing, voronoi, "edge").r, 0.1f, 0.02f);
  const float cell = at(drawing, voronoi, "cell").r;
  space->setValue({3.1f, -1.1f, 7.9f});
  EXPECT_NEAR(at(drawing, voronoi, "cell").r, cell, 0.01f) << "the same one";

  // Astray, it is a matter of the numbers; that they are some, and differ.
  voronoi->setIrregularity(1.0f);
  float least = 1.0f;
  float most = 0.0f;
  for (int i = 0; i < 6; ++i) {
    space->setValue({1.37f * i, 0.71f * i, -2.3f * i});
    const float random = at(drawing, voronoi, "cell").r;
    least = std::min(least, random);
    most = std::max(most, random);
  }
  EXPECT_GT(most - least, 0.2f);
}

TEST_F(PhShaderGraphRender, CellsGoRoundAndAreBack) {
  Drawing drawing;
  auto *voronoi = drawing.add<PhShaderVoronoiNode>();
  voronoi->setScale(1.0f);
  auto *flat = drawing.add<PhShaderVector2Node>();
  drawing.wire(flat, "out", voronoi, "position");
  float moved = 0.0f;
  for (int i = 0; i < 5; ++i) {
    SCOPED_TRACE(i);
    flat->setValue({1.37f * i, -0.71f * i});
    const auto distance = [&](float turn) {
      voronoi->setTurn(turn);
      return at(drawing, voronoi, "distance").r;
    };
    const float before = distance(0.0f);
    EXPECT_NEAR(distance(0.001f), before, 0.02f) << "from where it is";
    EXPECT_NEAR(distance(1.0f), before, 0.02f);
    EXPECT_NEAR(distance(-3.0f), before, 0.02f);
    moved = std::max(moved, std::abs(distance(0.3f) - before));
  }
  EXPECT_GT(moved, 0.1f);
}

TEST_F(PhShaderGraphRender, ATileKnowsWhereItIs) {
  Drawing drawing;
  auto *tiles = drawing.add<PhShaderTilesNode>();
  using Layout = PhShaderTilesNode::Layout;
  auto *uv = drawing.add<PhShaderVector2Node>();
  drawing.wire(uv, "out", tiles, "uv");
  tiles->setCount(4.0f);
  tiles->setRatio(2.0f);
  tiles->setGap(0.2f);
  const auto within = [&](float x, float y) {
    uv->setValue({x, y});
    const PhColor read = at(drawing, tiles, "uv");
    return PhVector2f(read.r, read.g);
  };
  const auto expect = [&](const PhVector2f &is, float x, float y) {
    EXPECT_NEAR(is.x(), x, 0.01f);
    EXPECT_NEAR(is.y(), y, 0.01f);
  };
  // Half as wide as the map, and a quarter as high.
  tiles->setLayout(Layout::Grid);
  expect(within(0.1f, 0.05f), 0.2f, 0.2f);
  expect(within(0.6f, 0.3f), 0.2f, 0.2f);
  // The second row half a brick on.
  tiles->setLayout(Layout::Bricks);
  expect(within(0.1f, 0.05f), 0.2f, 0.2f);
  expect(within(0.6f, 0.3f), 0.7f, 0.2f);
  EXPECT_NEAR(at(drawing, tiles, "edge").r, 0.2f, 0.01f) << "above it";
  EXPECT_NEAR(at(drawing, tiles, "mask").r, 1.0f, 0.01f);
  uv->setValue({0.6f, 0.26f}); // in the joint
  EXPECT_NEAR(at(drawing, tiles, "edge").r, 0.04f, 0.01f);
  EXPECT_NEAR(at(drawing, tiles, "mask").r, 0.0f, 0.01f);
  const float one = at(drawing, tiles, "cell").r;
  uv->setValue({0.45f, 0.45f});
  EXPECT_NEAR(at(drawing, tiles, "cell").r, one, 0.01f) << "the same brick";

  // A honeycomb: from the middle of one it is half a cell to the next, and in a
  // corner of three it is on the edge of all.
  tiles->setLayout(Layout::Hexagons);
  tiles->setCount(1.0f);
  expect(within(1.0f, 0.0f), 0.5f, 0.5f);
  EXPECT_NEAR(at(drawing, tiles, "edge").r, 0.5f, 0.01f);
  expect(within(0.5f, 0.8660254f), 0.5f, 0.5f);
  EXPECT_NEAR(at(drawing, tiles, "edge").r, 0.5f, 0.01f);
  uv->setValue({0.5f, 0.2886751f});
  EXPECT_NEAR(at(drawing, tiles, "edge").r, 0.0f, 0.01f);
}

TEST_F(PhShaderGraphRender, ALineOfTruchetGoesOnInTheNextSquare) {
  Drawing drawing;
  auto *truchet = drawing.add<PhShaderTruchetNode>();
  truchet->setCount(1.0f);
  auto *uv = drawing.add<PhShaderVector2Node>();
  drawing.wire(uv, "out", truchet, "uv");
  for (int cell = 0; cell < 4; ++cell) {
    // It crosses every edge in the middle, whichever way it turns.
    uv->setValue({cell + 0.5f, 0.0f});
    EXPECT_NEAR(at(drawing, truchet, "distance").r, 0.0f, 0.01f);
    EXPECT_NEAR(at(drawing, truchet, "mask").r, 1.0f, 0.01f);
    uv->setValue({float(cell), 0.5f});
    EXPECT_NEAR(at(drawing, truchet, "distance").r, 0.0f, 0.01f);
    // And goes by the middle of the square on both sides.
    uv->setValue({cell + 0.5f, 0.5f});
    EXPECT_NEAR(at(drawing, truchet, "distance").r, 0.2071f, 0.01f);
    EXPECT_NEAR(at(drawing, truchet, "mask").r, 0.0f, 0.01f);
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
