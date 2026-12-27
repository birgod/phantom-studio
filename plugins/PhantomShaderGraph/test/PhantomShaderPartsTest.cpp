#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <command/PhCommandServer.hpp>
#include <command/graph/PhGroupNodesCommand.hpp>
#include <command/graph/PhUngroupNodesCommand.hpp>
#include <core/PhImage.hpp>
#include <core/PhProviderServer.hpp>
#include <graph/PhGroupNode.hpp>
#include <graph/nodes/graph/PhCommentNode.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <graph/nodes/graph/PhGraphOutputNode.hpp>
#include <graph/nodes/graph/PhGraphPartNode.hpp>
#include <graph/run/PhGraphConversion.hpp>
#include <graph/run/PhGraphRunServer.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/graph/PhParticleGraphResource.hpp>
#include <resource/graph/PhShaderFunctionResource.hpp>
#include <scene/3d/PhMaterial3dPreview.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerShaderPreview.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhPrefabLayerComponent.hpp>
#include <scene/prefab/PhPartLibrary.hpp>
#include <scene/prefab/PhPrefabUse.hpp>
#include "PhShaderGraphTesting.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderSurfaceNode.hpp"
#include "PhShaderTextureNodes.hpp"

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A graph drawn in parts: groups, functions other graphs have too, comments,
// and what is on a pin of any of them.
namespace {

using namespace std::chrono_literals;
using Lines = std::vector<std::string>;

struct Group {
  PhGroupNode *node = nullptr;
  PhGraphInputNode *in = nullptr;
  PhGraphOutputNode *out = nullptr;
};

template <typename T> T *childOf(PhContainerNode &group) {
  for (auto *node : group.container().nodes())
    if (auto *found = dynamic_cast<T *>(node))
      return found;
  return nullptr;
}

Group group(Drawing &drawing, const Lines &takes, const Lines &gives,
            PhGroupNode *within = nullptr) {
  auto made = std::make_shared<PhGroupNode>();
  Group group;
  group.node = static_cast<PhGroupNode *>(within ? within->addNode(made)
                                                 : drawing.graph.addNode(made));
  group.in = childOf<PhGraphInputNode>(*group.node);
  group.out = childOf<PhGraphOutputNode>(*group.node);
  group.in->setParameters(takes);
  group.out->setResults(gives);
  return group;
}

template <typename T> T *add(PhGroupNode *group) {
  return static_cast<T *>(group->addNode(std::make_shared<T>()));
}

// "<" is an input, ">" an output.
std::string pins(const PhGraphNode &node) {
  std::string all;
  for (const auto *port : node.inputs())
    all += "<" + port->name() + ":" + port->dataType() + " ";
  for (const auto *port : node.outputs())
    all += ">" + port->name() + ":" + port->dataType() + " ";
  return all;
}

// The colour a group is given, doubled in it.
struct Doubled : Drawing {
  PhShaderSurfaceNode *surface = add<PhShaderSurfaceNode>();
  PhShaderColorNode *color = add<PhShaderColorNode>();
  Group part = group(*this, {"value (float3)"}, {"result (float3)"});
  PhShaderMathNode *sum = ::add<PhShaderMathNode>(part.node);

  Doubled() {
    sum->setOperation(PhShaderMathNode::Operation::Add);
    surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
    color->setValue(PhColor(0.25f, 0.5f, 0.125f, 1.0f));
    wire(color, "color", part.node, "value");
    wire(part.in, "value", sum, "a");
    wire(part.in, "value", sum, "b");
    wire(sum, "out", part.out, "result");
    wire(part.node, "result", surface, "baseColor");
  }
};

} // namespace

TEST(PhShaderParts, AGroupHasOnlyThePinsItDeclares) {
  Drawing drawing;
  const Group part = group(
      drawing, {"amount (float) = 0.5", "tint (color)", "map (texture2d)"},
      {"result (float3)"});
  EXPECT_EQ(pins(*part.node),
            "<amount:float <tint:float4 <map:texture2d >result:float3 ");
  EXPECT_EQ(pins(*part.in), ">amount:float >tint:float4 >map:texture2d ");
  EXPECT_EQ(pins(*part.out), "<result:float3 ");
  part.node->setMode(PhGraphMode::Started);
  EXPECT_EQ(part.node->mode(), PhGraphMode::Always);

  // Read again it is the same.
  PhGraph again;
  again.setFamily(PhShaderGraphResource::kFamily);
  ASSERT_TRUE(PhGraphArchive::loadGraph(again, drawing.model()));
  const auto *read = again.findNodeRecursive(part.node->id());
  ASSERT_TRUE(read);
  EXPECT_EQ(pins(*read), pins(*part.node));
}

TEST(PhShaderParts, AGroupIsWhatIsInIt) {
  const auto source = written(Doubled());
  EXPECT_EQ(text(source.issues), "");
  Drawing flat;
  auto *surface = flat.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  auto *color = flat.add<PhShaderColorNode>();
  color->setValue(PhColor(0.25f, 0.5f, 0.125f, 1.0f));
  auto *sum = flat.add<PhShaderMathNode>();
  flat.wire(color, "color", sum, "a");
  flat.wire(color, "color", sum, "b");
  flat.wire(sum, "out", surface, "baseColor");
  // As many as it declares, where the other keeps all there are.
  EXPECT_NE(source.code, written(flat).code);
  EXPECT_EQ(source.program.values.size(), 0u);
}

TEST(PhShaderParts, WiresGoStraightThroughGroupsInGroups) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *color = drawing.add<PhShaderColorNode>();
  const Group outer = group(drawing, {"a (color)"}, {"b (color)"});
  const Group inner = group(drawing, {"c (color)"}, {"d (color)"}, outer.node);
  drawing.wire(color, "color", outer.node, "a");
  drawing.wire(outer.in, "a", inner.node, "c");
  drawing.wire(inner.in, "c", inner.out, "d");
  drawing.wire(inner.node, "d", outer.out, "b");
  drawing.wire(outer.node, "b", surface, "baseColor");
  Drawing plain;
  auto *same = plain.add<PhShaderSurfaceNode>();
  auto *wired = plain.add<PhShaderColorNode>();
  plain.wire(wired, "color", same, "baseColor");
  const auto source = written(drawing);
  EXPECT_EQ(text(source.issues), "");
  EXPECT_EQ(std::ranges::count(source.code, '\n'),
            std::ranges::count(written(plain).code, '\n'));
}

TEST(PhShaderParts, WhatIsNotWiredIsWhatTheGroupDeclares) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  const Group part = group(drawing, {"amount (float) = 0.375", "none (float)"},
                           {"result (float)", "other (float)"});
  drawing.wire(part.in, "amount", part.out, "result");
  drawing.wire(part.in, "none", part.out, "other");
  drawing.wire(part.node, "result", surface, "roughness");
  drawing.wire(part.node, "other", surface, "metalness");
  EXPECT_EQ(text(written(drawing).issues), "");
  EXPECT_NE(written(drawing).code.find("3.75000000e-01"), std::string::npos);
  // One set on the node goes before it.
  part.node->findInput("amount")->setValue(PhVariant(0.625));
  EXPECT_NE(written(drawing).code.find("6.25000000e-01"), std::string::npos);
  EXPECT_EQ(written(drawing).code.find("3.75000000e-01"), std::string::npos);
}

TEST(PhShaderParts, WhatIsWrongIsSaidOfTheNode) {
  // Two groups each wired into the other, with a node in one or none in either.
  for (const bool bare : {false, true}) {
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    const Group one = group(drawing, {"a (float)"}, {"b (float)"});
    const Group two = group(drawing, {"a (float)"}, {"b (float)"});
    if (bare) {
      drawing.wire(one.in, "a", one.out, "b");
    } else {
      auto *sum = add<PhShaderMathNode>(one.node);
      drawing.wire(one.in, "a", sum, "a");
      drawing.wire(sum, "out", one.out, "b");
    }
    drawing.wire(two.in, "a", two.out, "b");
    drawing.wire(one.node, "b", two.node, "a");
    drawing.wire(two.node, "b", one.node, "a");
    drawing.wire(one.node, "b", surface, "baseColor");
    const auto issues = written(drawing).issues;
    ASSERT_FALSE(issues.empty()) << bare;
    EXPECT_NE(issues[0].message.find("circle"), std::string::npos)
        << text(issues);
    EXPECT_FALSE(issues[0].node.empty());
  }
}

TEST(PhShaderParts, TheGraphItselfEndsInItsOutput) {
  Doubled drawing;
  auto *another = add<PhShaderSurfaceNode>(drawing.part.node);
  const auto issues = written(drawing).issues;
  ASSERT_EQ(issues.size(), 1u);
  EXPECT_EQ(issues[0].node, another->id());
}

TEST(PhShaderParts, CommentsAreNoPartOfTheShader) {
  Doubled drawing;
  const std::string before = written(drawing).code;
  drawing.add<PhCommentNode>();
  add<PhCommentNode>(drawing.part.node);
  EXPECT_EQ(written(drawing).code, before);
}

TEST(PhShaderParts, EachKindOfGraphHasThem) {
  for (const char *family :
       {PhShaderGraphResource::kFamily, PhLayerShaderResource::kFamily,
        PhParticleGraphResource::kFamily, PhShaderFunctionResource::kFamily}) {
    const auto kinds = Drawing(family).graph.nodeTypeNames();
    for (const char *kind : {"CommentNode", "GroupNode", "GraphPartNode",
                             "GraphInputNode", "GraphOutputNode"})
      EXPECT_EQ(std::ranges::count(kinds, kind), 1) << family << " " << kind;
    for (const char *kind : {"LogNode", "ForEachNode", "ShaderPreviewNode"})
      EXPECT_EQ(std::ranges::count(kinds, kind), 0) << family << " " << kind;
  }
  // A function ends in its Graph Output, whichever graph it is in.
  const auto kinds =
      Drawing(PhShaderFunctionResource::kFamily).graph.nodeTypeNames();
  EXPECT_EQ(std::ranges::count(kinds, "ShaderSurfaceNode"), 0);
  EXPECT_EQ(std::ranges::count(kinds, "ShaderMathNode"), 1);
}

class PhShaderPartsCross : public ::testing::Test {
protected:
  PhShaderCross compiler{bundle()};
  TempProject project;
  void SetUp() override { ASSERT_TRUE(compiler.isAvailable()) << bundle(); }

  std::string wrong(const Drawing &drawing) {
    return text(compiled(compiler, drawing.model(), drawing.graph.family(),
                         project.path));
  }
};

TEST_F(PhShaderPartsCross, TheCompilerTakesWhatIsInAGroup) {
  EXPECT_EQ(wrong(Doubled()), "");

  // A texture sampled in one.
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  const Group part = group(drawing, {"at (float2)"}, {"color (color)"});
  auto *texture = add<PhShaderTextureNode>(part.node);
  texture->setTexture("wood");
  drawing.wire(part.in, "at", texture, "uv");
  drawing.wire(texture, "color", part.out, "color");
  drawing.wire(drawing.add<PhShaderUvNode>(), "uv", part.node, "at");
  drawing.wire(part.node, "color", surface, "baseColor");
  EXPECT_EQ(wrong(drawing), "");
  ASSERT_EQ(written(drawing).program.textures.size(), 1u);
  EXPECT_EQ(written(drawing).program.textures[0].name, "wood");
}

TEST_F(PhShaderPartsCross, AnyPinCanBeLookedAt) {
  const Doubled drawing;
  const auto shown = [&](const PhGraphPort *port) {
    PhArchive model = drawing.model();
    model[PhShaderGraphCompiler::Preview] = PhArchive(port->id());
    EXPECT_EQ(
        text(compiled(compiler, model, drawing.graph.family(), project.path)),
        "");
    return compiler.generate(model, drawing.graph.family());
  };
  const auto whole = compiler.generate(drawing.model(), "shader");
  const auto color = shown(drawing.color->findOutput("color"));
  const auto inside = shown(drawing.sum->findOutput("out"));
  const auto through = shown(drawing.part.node->findOutput("result"));
  EXPECT_NE(color.key, whole.key);
  EXPECT_NE(color.key, inside.key);
  EXPECT_FALSE(inside.program.readsShape);
  EXPECT_EQ(inside.program.shading, PhShaderGraphProgram::Shading::Unlit);
  // The same each time, so nothing is compiled twice.
  EXPECT_EQ(shown(drawing.color->findOutput("color")).key, color.key);
  EXPECT_FALSE(through.code.empty());

  Drawing shape;
  auto *place = shape.add<PhShaderGeometryNode>();
  PhArchive model = shape.model();
  model[PhShaderGraphCompiler::Preview] =
      PhArchive(place->findOutput("normal")->id());
  EXPECT_TRUE(compiler.generate(model, "shader").program.readsShape);
  model[PhShaderGraphCompiler::Preview] = PhArchive("nowhere");
  EXPECT_FALSE(compiler.generate(model, "shader").issues.empty());
}

class PhShaderPartsProject : public ::testing::Test {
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
  fs::path assetsBefore = PhFilePath::assetsRoot();
  PhAssetServer *assets = nullptr;

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    fs::create_directories(project.path / "assets");
    PhFilePath::setAssetsRoot(project.path / "assets");
    assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  }
  void TearDown() override { PhFilePath::setAssetsRoot(assetsBefore); }

  // A function that multiplies what it is given.
  std::shared_ptr<PhShaderFunctionResource> function(const std::string &name,
                                                     float times) {
    const std::string path = "assets://" + name + ".asset";
    EXPECT_TRUE(assets->createAsset("ShaderFunctionResource", path));
    auto made = std::dynamic_pointer_cast<PhShaderFunctionResource>(
        assets->openAsset(path));
    EXPECT_TRUE(made);
    if (made)
      made->setModel(multiplied(times).model());
    PhEngine::instance().update();
    return made;
  }

  static Drawing &multiplied(float times) {
    static std::unique_ptr<Drawing> drawing;
    drawing = std::make_unique<Drawing>(PhShaderFunctionResource::kFamily);
    auto *in = drawing->add<PhGraphInputNode>();
    in->setParameters({"value (float3) = [0.5, 0.25, 0.125]"});
    auto *product = drawing->add<PhShaderMathNode>();
    product->setOperation(PhShaderMathNode::Operation::Multiply);
    product->setB(times);
    auto *out = drawing->add<PhGraphOutputNode>();
    out->setResults({"result (float3)"});
    drawing->wire(in, "value", product, "a");
    drawing->wire(product, "out", out, "result");
    return *drawing;
  }

  // What a surface shows seen from the front.
  static PhColor seen(const std::shared_ptr<PhShaderGraphResource> &graph) {
    auto material = std::make_shared<PhGraphMaterial3dResource>();
    material->setGraph(PhRef<PhShaderGraphResource>(graph));
    PhMaterial3dPreview view;
    view.setFlat(true);
    view.setToneMapping(PhToneMapping::None);
    const auto picture = view.render(material, 32);
    EXPECT_TRUE(picture);
    return picture ? picture->getPixel(16, 16) : PhColor();
  }
  static float linear(float shown) { return std::pow(shown, 2.2f); }
  static bool settled(PhCompiledGraphResource &graph) {
    PhEngine::instance().update();
    return graph.waitBuilt(30s);
  }
};

bool PhShaderPartsProject::_engineReady = false;

TEST_F(PhShaderPartsProject, AFunctionIsFollowedAsItIsEdited) {
  const auto half = function("Half", 0.5f);
  ASSERT_TRUE(half);
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  auto *color = drawing.add<PhShaderColorNode>();
  color->setValue(PhColor(1.0f, 0.5f, 0.25f, 1.0f));
  auto *part = drawing.add<PhGraphPartNode>();
  part->setAsset(half->id());
  EXPECT_EQ(pins(*part), "<value:float3 >result:float3 ");
  EXPECT_EQ(part->status().severity, PhSeverity::Ok) << part->status().message;
  drawing.wire(color, "color", part, "value");
  drawing.wire(part, "result", surface, "baseColor");

  auto graph = std::make_shared<PhShaderGraphResource>();
  graph->setModel(drawing.model());
  ASSERT_TRUE(settled(*graph));
  ASSERT_TRUE(graph->program()) << text(graph->issues());
  EXPECT_NEAR(linear(seen(graph).r), 0.5f, 0.02f);

  half->setModel(multiplied(0.25f).model());
  // The files are looked at every so often.
  const auto before = graph->program();
  const auto end = std::chrono::steady_clock::now() + 10s;
  while (graph->program() == before && std::chrono::steady_clock::now() < end)
    ASSERT_TRUE(settled(*graph));
  EXPECT_NEAR(linear(seen(graph).r), 0.25f, 0.02f);

  // Nothing wired: what the function declares.
  drawing.graph.removeConnection(drawing.graph.connectionsForNode(color)[0]);
  graph->setModel(drawing.model());
  ASSERT_TRUE(settled(*graph));
  EXPECT_NEAR(linear(seen(graph).r), 0.125f, 0.02f);
}

TEST_F(PhShaderPartsProject, WhatIsWrongInAFunctionIsSaidOfItsNode) {
  const auto broken = function("Broken", 1.0f);
  ASSERT_TRUE(broken);
  Drawing inside(PhShaderFunctionResource::kFamily);
  auto *out = inside.add<PhGraphOutputNode>();
  out->setResults({"result (float3)"});
  auto *one = inside.add<PhShaderMathNode>();
  auto *two = inside.add<PhShaderMathNode>();
  inside.wire(one, "out", two, "a");
  inside.wire(two, "out", one, "a");
  inside.wire(two, "out", out, "result");
  broken->setModel(inside.model());
  PhEngine::instance().update();

  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *part = drawing.add<PhGraphPartNode>();
  part->setAsset(broken->id());
  part->setName("Broken Part");
  drawing.wire(part, "result", surface, "baseColor");
  PhShaderGraphResource graph;
  graph.setModel(drawing.model());
  ASSERT_TRUE(settled(graph));
  ASSERT_FALSE(graph.issues().empty());
  EXPECT_EQ(graph.issues()[0].node, part->id());
  EXPECT_NE(graph.issues()[0].message.find("circle"), std::string::npos)
      << text(graph.issues());
}

// The parts that come with the application, brought in as a person does.
TEST_F(PhShaderPartsProject, WhatTheLibraryDrawsWithIsBuilt) {
  auto &library = PhEngine::instance().getSubsystem<PhPartLibrary>();
  int looks = 0;
  int chosen = 0;
  for (const PhPart &part : library.parts()) {
    if (part.isOwn)
      continue;
    SCOPED_TRACE(part.name);
    std::string error;
    const std::string prefab = library.bring(part.prefab, error);
    ASSERT_NE(prefab, "") << error;
    const std::string folder =
        "Parts/" + PhFilePath::toUtf8(PhFilePath::fromUtf8(part.id).filename());
    for (const auto &entry : fs::directory_iterator(
             project.path / "assets" / PhFilePath::fromUtf8(folder))) {
      const std::string name = PhFilePath::toUtf8(entry.path().filename());
      if (!name.ends_with(" Look.asset"))
        continue;
      ++looks;
      auto look = std::dynamic_pointer_cast<PhLayerShaderResource>(
          assets->openAsset("assets://" + folder + "/" + name));
      ASSERT_TRUE(look) << name;
      ASSERT_TRUE(settled(*look)) << name;
      EXPECT_TRUE(look->program()) << name << ": " << text(look->issues());

      // Whatever can be set where it is used is there, and says what it is.
      auto scene = std::make_shared<PhSceneComposite>();
      auto *layer =
          scene->rootLayer()->addChild(std::make_unique<PhLayer>("Used"));
      ASSERT_TRUE(PhPrefabUse::place(*layer, prefab));
      auto *used = layer->getComponent<PhPrefabLayerComponent>();
      ASSERT_TRUE(used);
      const PhDiagnostic status = used->prefabUse().status();
      EXPECT_EQ(status.severity, PhSeverity::Ok) << status.message;
      const PhVariant described = used->prefabUse().parameters();
      const auto controls = described.getAs<std::vector<PhVariant>>();
      ASSERT_TRUE(controls);
      EXPECT_FALSE(controls->empty());
      for (const PhVariant &control : *controls) {
        const auto one = control.getAs<std::map<std::string, PhVariant>>();
        ASSERT_TRUE(one);
        const std::string called = one->at("name").toString();
        EXPECT_NE(one->at("description").toString(), "") << called;
        if (called != "layout")
          continue;
        // One of a few is chosen by its name.
        ASSERT_TRUE(one->contains("choices"));
        const auto choices = one->at("choices").getAs<std::vector<PhVariant>>();
        ASSERT_TRUE(choices);
        EXPECT_EQ(choices->size(), 3u);
        ++chosen;
      }
    }
  }
  EXPECT_EQ(chosen, 1);
  EXPECT_GE(looks, 8);
}

TEST_F(PhShaderPartsProject, AFunctionIsNotInItself) {
  const auto self = function("Self", 1.0f);
  ASSERT_TRUE(self);
  Drawing inside(PhShaderFunctionResource::kFamily);
  auto *again = inside.add<PhGraphPartNode>();
  again->setAsset(self->id());
  auto *out = inside.add<PhGraphOutputNode>();
  out->setResults({"result (float3)"});
  inside.wire(again, "result", out, "result");
  self->setModel(inside.model());
  PhEngine::instance().update();

  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *part = drawing.add<PhGraphPartNode>();
  part->setAsset(self->id());
  drawing.wire(part, "result", surface, "baseColor");
  PhShaderGraphResource graph;
  graph.setModel(drawing.model());
  ASSERT_TRUE(settled(graph));
  EXPECT_FALSE(graph.issues().empty());
}

TEST_F(PhShaderPartsProject, AGraphThatPlaysIsNoPartOfAShader) {
  const std::string path = "assets://Plays.asset";
  ASSERT_TRUE(assets->createAsset("GraphResource", path));
  const auto plays = assets->openAsset(path);
  ASSERT_TRUE(plays);
  const auto half = function("Half", 0.5f);
  ASSERT_TRUE(half);
  PhEngine::instance().update();

  Drawing drawing;
  auto *part = drawing.add<PhGraphPartNode>();
  part->setAsset(plays->id());
  EXPECT_EQ(part->status().severity, PhSeverity::Error);
  PhGraph playing;
  auto *other = static_cast<PhGraphPartNode *>(
      playing.addNode(std::make_shared<PhGraphPartNode>()));
  other->setAsset(half->id());
  EXPECT_EQ(other->status().severity, PhSeverity::Error);

  // Each is offered those of its kind.
  EXPECT_NE(part->graphOptions().find("Half"), std::string::npos);
  EXPECT_EQ(part->graphOptions().find("Plays"), std::string::npos);
  EXPECT_NE(other->graphOptions().find("Plays"), std::string::npos);
  EXPECT_EQ(other->graphOptions().find("Half"), std::string::npos);
}

TEST_F(PhShaderPartsProject, NodesAreGroupedTakenOutAndPutBack) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  auto *color = drawing.add<PhShaderColorNode>();
  color->setValue(PhColor(0.25f, 0.5f, 0.25f, 1.0f));
  auto *sum = drawing.add<PhShaderMathNode>();
  sum->setOperation(PhShaderMathNode::Operation::Add);
  drawing.wire(color, "color", sum, "a");
  drawing.wire(color, "color", sum, "b");
  drawing.wire(sum, "out", surface, "baseColor");
  auto &commands = PhEngine::instance().getSubsystem<PhCommandServer>();
  commands.execute(std::make_unique<PhGroupNodesCommand>(
      &drawing.graph, std::string(), Lines{sum->id()}, "Double"));

  PhGroupNode *made = nullptr;
  for (auto *node : drawing.graph.nodes())
    if (auto *found = dynamic_cast<PhGroupNode *>(node))
      made = found;
  ASSERT_TRUE(made);
  // No pulses among its pins.
  for (const auto *port : made->allPorts())
    EXPECT_FALSE(port->isExec()) << port->name();
  const auto look = [](const Drawing &shown) {
    auto graph = std::make_shared<PhShaderGraphResource>();
    graph->setModel(shown.model());
    EXPECT_TRUE(settled(*graph));
    EXPECT_TRUE(graph->program()) << text(graph->issues());
    return graph->program() ? linear(seen(graph).r) : -1.0f;
  };
  EXPECT_NEAR(look(drawing), 0.5f, 0.02f);

  const std::string path = "assets://Double.asset";
  const std::string id =
      phCreateGraphAsset(path, phExtractGraph(*made), drawing.graph.family());
  ASSERT_FALSE(id.empty());
  PhEngine::instance().update();
  EXPECT_TRUE(std::dynamic_pointer_cast<PhShaderFunctionResource>(
      assets->openAsset(path)));
  auto *part = drawing.add<PhGraphPartNode>();
  part->setAsset(id);
  EXPECT_EQ(pins(*part), pins(*made));
  EXPECT_EQ(phWhyNotUnpack(*part), "");

  commands.undo();
  EXPECT_NEAR(look(drawing), 0.5f, 0.02f);
  commands.clear();
}

TEST_F(PhShaderPartsProject, APinIsSeenAsItsNumbers) {
  const Doubled drawing;
  auto graph = std::make_shared<PhShaderGraphResource>();
  PhArchive model = drawing.model();
  model[PhShaderGraphCompiler::Preview] =
      PhArchive(drawing.sum->findOutput("out")->id());
  graph->setModel(model);
  ASSERT_TRUE(settled(*graph));
  ASSERT_TRUE(graph->program()) << text(graph->issues());
  const PhColor both = seen(graph);
  EXPECT_NEAR(linear(both.r), 0.5f, 0.02f);
  EXPECT_NEAR(linear(both.g), 1.0f, 0.02f);
  EXPECT_NEAR(linear(both.b), 0.25f, 0.02f);
  // Nothing of it is left in the project.
  EXPECT_FALSE(fs::exists(project.path / ".phantom" / "shaders"));
}
