#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhProviderServer.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <render/PhColorLut.hpp>
#include <render/PhShaderGraphInputs.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/color/PhColorLutResource.hpp>
#include <resource/graph/PhCompiledGraphResource.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <resource/graph/PhParticleGraphResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

// The part of a shader graph that is the engine's: when it is compiled, what is
// kept, and what is drawn meanwhile. The compiler here is a stand-in; the real
// one is the Shader Graph plugin's, tested there.
namespace {

// "Compiles" the graph's `look` value: "bad" does not compile, and "steps" has
// three passes that are the same.
class FakeCompiler : public PhShaderGraphCompiler {
public:
  std::string built = "1";
  mutable std::atomic<int> generated = 0;
  mutable std::atomic<int> compiled = 0;

  std::string name() const override { return "fake"; }
  std::string version() const override { return built; }
  Source generate(const PhArchive &model, const std::string &) const override {
    ++generated;
    Source source;
    source.code = model.value("look", "");
    source.key = source.code + "-" + built;
    if (source.code == "wrong")
      source.issues = {{"node", "makes no sense"}};
    if (source.code == "steps") {
      source.passes.assign(3, {"step", "step-" + built});
      source.program.passes.resize(3);
    }
    source.program.usesTime = true;
    source.program.shading = source.code == "solid"
                                 ? PhShaderGraphProgram::Shading::Solid
                                 : PhShaderGraphProgram::Shading::Unlit;
    source.program.values = {
        {"tint", "color", "What it is tinted", {0.25f, 0.5f, 0.75f, 1.0f}},
        {"wear", "float", "", {0.125f}}};
    source.program.textures = {{"picture", "texture2d", "", {}}};
    if (source.code == "graded")
      source.program.textures.push_back(
          {"grade", PhShaderGraphParameter::kLut, "", {}});
    if (source.code == "coded") {
      source.program.tellsFrame = true;
      source.program.values = {
          {"amount", "float", "", {0.5f}, -1.0f, 2.0f},
          {"mode", "float", "", {3.0f}, 0.0f, 0.0f, {{"Hard", 3.0f}}},
          {"on", "bool", "", {1.0f}}};
      source.program.passes = {{.width = "WIDTH / 2", .height = "16"}};
      source.passes = {{source.code + " pass", source.key + "-pass"}};
    }
    return source;
  }
  PointSource readPoints(const std::string &) const override { return {}; }
  std::vector<PhShaderGraphIssue> compile(const std::string &code,
                                          const std::string &path,
                                          Stage) const override {
    ++compiled;
    if (code == "bad")
      return {{"node", "does not compile"}};
    std::ofstream(PhFilePath::fromUtf8(path)) << code;
    return {};
  }
};

// A kind of its own, to see what is asked of what draws with it.
class DrawnGraph : public PhCompiledGraphResource {
public:
  static inline std::mutex mutex;
  static inline std::vector<std::string> prepared;
  static inline std::vector<std::string> dropped;
  static inline std::atomic<bool> fails = false;

  DrawnGraph()
      : PhCompiledGraphResource({.prepare =
                                     [](const PhShaderGraphProgram &program) {
                                       if (fails)
                                         throw std::runtime_error("no luck");
                                       std::lock_guard lock(mutex);
                                       prepared.push_back(program.shader);
                                     },
                                 .drop =
                                     [](const std::string &shader) {
                                       std::lock_guard lock(mutex);
                                       dropped.push_back(shader);
                                     }}) {}
};

PhArchive look(const std::string &name) {
  return PhArchive::object({{"look", name}});
}

class PhShaderGraphResourceTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  fs::path root;
  fs::path rootBefore;
  std::shared_ptr<FakeCompiler> compiler = std::make_shared<FakeCompiler>();
  PhProviderServer *providers = nullptr;

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    root = fs::temp_directory_path() /
           (std::string("ph-shader-graph-resource-") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root);
    rootBefore = PhFilePath::projectRoot();
    PhFilePath::setProjectRoot(root);
    providers = PhEngine::instance().findSubsystem<PhProviderServer>();
    // The plugin's own, where it is built, would be asked first.
    while (!providers->getNames("shaderGraph").empty())
      providers->remove("shaderGraph",
                        providers->getNames("shaderGraph").front());
    providers->add<PhShaderGraphCompiler>(compiler);
  }
  void TearDown() override {
    if (!providers)
      return;
    providers->remove("shaderGraph", "fake");
    PhFilePath::setProjectRoot(rootBefore);
    std::error_code error;
    fs::remove_all(root, error);
  }

  static void built(PhCompiledGraphResource &graph) {
    ASSERT_TRUE(graph.waitBuilt(10s));
  }
};

bool PhShaderGraphResourceTest::_engineReady = false;

} // namespace

TEST_F(PhShaderGraphResourceTest, AnEditIsCompiledAndDescribed) {
  PhShaderGraphResource graph;
  EXPECT_EQ(graph.program(), nullptr);
  graph.setModel(look("red"));
  built(graph);
  ASSERT_TRUE(graph.program()) << graph.status().message;
  EXPECT_EQ(graph.status().severity, PhSeverity::Ok);
  EXPECT_TRUE(graph.program()->shader.starts_with("project://.phantom/"));

  const auto parameters = graph.parameters().getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(parameters);
  ASSERT_EQ(parameters->size(), 2u);
  const auto tint = (*parameters)[0].getAs<std::map<std::string, PhVariant>>();
  EXPECT_EQ(tint->at("name").toString(), "tint");
  EXPECT_EQ(tint->at("default").getAs<std::vector<PhVariant>>()->size(), 4u);
}

// It is there long after the edit: a scene that stands still, which is drawn
// again when something was rebuilt, would go on showing what was before.
TEST_F(PhShaderGraphResourceTest, WhatIsBuiltIsCountedOnceItIsThere) {
  const auto graph = std::make_shared<PhShaderGraphResource>();
  graph->setModel(look("red"));
  built(*graph);
  PhEngine::instance().update();
  graph->setModel(look("blue"));
  built(*graph);
  const uint64_t before = PhResource::rebuildCount();
  PhEngine::instance().update();
  EXPECT_GT(PhResource::rebuildCount(), before);
}

TEST_F(PhShaderGraphResourceTest, WhatDrewBeforeGoesOnWhileAnEditDoesNot) {
  PhShaderGraphResource graph;
  graph.setModel(look("red"));
  built(graph);
  const auto red = graph.program();
  ASSERT_TRUE(red);
  for (const char *broken : {"wrong", "bad"}) {
    graph.setModel(look(broken));
    built(graph);
    EXPECT_EQ(graph.program(), red);
    ASSERT_EQ(graph.issues().size(), 1u);
    EXPECT_EQ(graph.issues()[0].node, "node");
    EXPECT_EQ(graph.status().severity, PhSeverity::Error);
  }
  graph.setModel(look("red"));
  built(graph);
  EXPECT_TRUE(graph.issues().empty());
  EXPECT_EQ(compiler->compiled, 2) << "red is there already";
}

TEST_F(PhShaderGraphResourceTest, PassesThatAreTheSameAreCompiledOnce) {
  PhShaderGraphResource graph;
  graph.setModel(look("steps"));
  built(graph);
  const auto program = graph.program();
  ASSERT_TRUE(program) << graph.status().message;
  EXPECT_EQ(compiler->compiled, 2) << "a step, and what is drawn";
  ASSERT_EQ(program->passes.size(), 3u);
  for (const auto &pass : program->passes)
    EXPECT_EQ(pass.shader, program->passes[0].shader);
  EXPECT_NE(program->shader, program->passes[0].shader);
}

TEST_F(PhShaderGraphResourceTest, OpenedAgainItIsNotCompiledAgain) {
  const std::string file = PhFilePath::toUtf8(root / "Red.shadergraph");
  std::string id;
  {
    PhShaderGraphResource graph;
    graph.setModel(look("red"));
    built(graph);
    ASSERT_TRUE(graph.saveSource(file));
    id = graph.id();
  }
  // As the asset server opens one: its source, then its id, then the load.
  const auto open = [&](PhShaderGraphResource &graph) {
    graph.loadSource(file);
    graph.setId(id);
    graph.load();
    built(graph);
  };
  {
    PhShaderGraphResource graph;
    open(graph);
    ASSERT_TRUE(graph.program());
    EXPECT_EQ(graph.program()->values.size(), 2u);
    EXPECT_EQ(graph.program()->values[0].value[2], 0.75f);
    EXPECT_EQ(graph.program()->textures[0].name, "picture");
    EXPECT_TRUE(graph.program()->usesTime);
    EXPECT_EQ(graph.program()->shading, PhShaderGraphProgram::Shading::Unlit);
    EXPECT_EQ(compiler->generated, 1);
  }
  // By another compiler it is another shader.
  compiler->built = "2";
  {
    PhShaderGraphResource graph;
    open(graph);
    EXPECT_EQ(compiler->compiled, 2);
  }
  // Without one, the shader there is does.
  providers->remove("shaderGraph", "fake");
  PhShaderGraphResource shipped;
  open(shipped);
  EXPECT_TRUE(shipped.program());
  EXPECT_EQ(shipped.status().severity, PhSeverity::Ok);
  PhShaderGraphResource never;
  never.setModel(look("green"));
  built(never);
  EXPECT_FALSE(never.program());
  EXPECT_EQ(never.status().severity, PhSeverity::Error);
}

// What a shader of code says of itself, by the compiler and from the file.
TEST_F(PhShaderGraphResourceTest, WhatAShaderAsksForIsKeptWithIt) {
  const std::string file = PhFilePath::toUtf8(root / "Coded.shadergraph");
  std::string id;
  const auto asks = [](const PhShaderGraphResource &graph) {
    const auto program = graph.program();
    ASSERT_TRUE(program) << graph.status().message;
    EXPECT_TRUE(program->tellsFrame);
    ASSERT_EQ(program->passes.size(), 1u);
    EXPECT_EQ(program->passes[0].width, "WIDTH / 2");
    EXPECT_EQ(program->passes[0].height, "16");

    using Members = std::map<std::string, PhVariant>;
    const auto list = graph.parameters().getAs<std::vector<PhVariant>>();
    ASSERT_TRUE(list);
    ASSERT_GE(list->size(), 3u);
    const auto amount = (*list)[0].getAs<Members>();
    EXPECT_EQ(amount->at("min").toDouble(), -1.0);
    EXPECT_EQ(amount->at("max").toDouble(), 2.0);
    EXPECT_FALSE(amount->contains("choices"));
    const auto mode = (*list)[1].getAs<Members>();
    EXPECT_FALSE(mode->contains("min"));
    const auto choices = mode->at("choices").getAs<std::vector<PhVariant>>();
    ASSERT_EQ(choices->size(), 1u);
    EXPECT_EQ(choices->front().getAs<Members>()->at("name").toString(), "Hard");
    EXPECT_EQ(choices->front().getAs<Members>()->at("value").toDouble(), 3.0);
    EXPECT_TRUE((*list)[2].getAs<Members>()->at("default").toBool());
  };
  {
    PhShaderGraphResource graph;
    graph.setModel(look("coded"));
    built(graph);
    asks(graph);
    ASSERT_TRUE(graph.saveSource(file));
    id = graph.id();
  }
  const int before = compiler->generated;
  PhShaderGraphResource graph;
  graph.loadSource(file);
  graph.setId(id);
  graph.load();
  built(graph);
  asks(graph);
  EXPECT_EQ(compiler->generated, before) << "from the file";
}

TEST_F(PhShaderGraphResourceTest, KeepsTheLastTwoShaders) {
  PhShaderGraphResource graph;
  for (const char *name : {"red", "green", "blue", "white"}) {
    graph.setModel(look(name));
    built(graph);
  }
  size_t shaders = 0;
  for (const auto &entry : fs::directory_iterator(
           PhFilePath::resolve(graph.program()->shader).parent_path()))
    shaders += entry.path().filename() != "shader.json";
  EXPECT_EQ(shaders, 2u);
}

TEST_F(PhShaderGraphResourceTest, AMaterialKeepsItsValuesByName) {
  auto graph = std::make_shared<PhShaderGraphResource>();
  graph->setModel(look("red"));
  built(*graph);
  PhGraphMaterial3dResource material;
  material.setGraph(PhRef<PhShaderGraphResource>(graph));
  material.setValue("wear", PhVariant(0.5));
  material.setValue("gone", PhVariant(1.0));
  auto values = material.values().getAs<std::map<std::string, PhVariant>>();
  EXPECT_EQ(values->size(), 2u) << "one the graph does not have is kept";
  material.setValue("wear", PhVariant());
  values = material.values().getAs<std::map<std::string, PhVariant>>();
  EXPECT_FALSE(values->contains("wear"));

  EXPECT_EQ(material.textures().size(), 1u);
  auto texture = std::make_shared<PhImageTextureResource>();
  material.setTexture("picture", texture);
  EXPECT_EQ(material.textures().at("picture"), texture);
}

// What draws with a graph is ready for its shader before it is given one, and
// lets go of a shader once another has replaced it -- but not of one an undo
// brought back.
TEST_F(PhShaderGraphResourceTest, AShaderIsPreparedBeforeItIsDrawnWith) {
  DrawnGraph::prepared.clear();
  DrawnGraph::dropped.clear();
  DrawnGraph graph;
  graph.setModel(look("red"));
  built(graph);
  const std::string red = graph.program()->shader;
  EXPECT_EQ(DrawnGraph::prepared, std::vector{red});
  PhEngine::instance().update();
  EXPECT_TRUE(DrawnGraph::dropped.empty());

  graph.setModel(look("green"));
  built(graph);
  const std::string green = graph.program()->shader;
  EXPECT_EQ(DrawnGraph::prepared, (std::vector{red, green}));
  graph.setModel(look("red"));
  built(graph);
  PhEngine::instance().update();
  EXPECT_EQ(DrawnGraph::dropped, std::vector{green});

  // One that cannot be made ready is not drawn with, and does not leave the
  // graph building for good.
  DrawnGraph::fails = true;
  graph.setModel(look("blue"));
  built(graph);
  DrawnGraph::fails = false;
  EXPECT_EQ(graph.program()->shader, red);
  EXPECT_EQ(graph.status().severity, PhSeverity::Error);
}

TEST_F(PhShaderGraphResourceTest, ParticlesAreReadWithTheirGraphAndItsValues) {
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  const std::string path = "assets://Flow.asset";
  ASSERT_TRUE(assets.createAsset("ParticleGraphResource", path));
  const auto graph = std::dynamic_pointer_cast<PhParticleGraphResource>(
      assets.openAsset(path));
  ASSERT_TRUE(graph);
  EXPECT_TRUE(graph->model().find("nodes"));
  PhParticleResource particles;
  particles.setGraph(PhRef<PhParticleGraphResource>(graph));
  particles.setGraphValue("wear", PhVariant(0.5));

  const PhArchiveRefResolver refs = PhAssetServer::referenceResolver();
  const PhArchive file =
      PhReflectionArchive::save(&particles, particles.typeInfo(), &refs);
  PhParticleResource read;
  PhReflectionArchive::load(&read, read.typeInfo(), file, &refs);
  EXPECT_EQ(read.graph().shared(), graph);
  const auto values =
      read.graphValues().getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(values && values->contains("wear"));
  EXPECT_EQ(values->at("wear").toDouble(), 0.5);
  built(*graph);
}

// Three shaders of one text -- as it is seen, for its depth and for how far it
// is -- and it is known as a solid when it is opened again.
TEST_F(PhShaderGraphResourceTest, ASolidIsCompiledAsItIsSeenAndForItsDepth) {
  for (int time = 0; time < 2; ++time) {
    PhGeometryGraphResource graph;
    graph.setId("solid");
    PhArchive model = look("solid");
    model["nodes"] = PhArchive::array(
        {PhArchive::object({{"__type", "ShaderSolidOutputNode"}})});
    graph.setModel(std::move(model));
    built(graph);
    const auto program = graph.program();
    ASSERT_TRUE(program);
    EXPECT_EQ(program->shading, PhShaderGraphProgram::Shading::Solid);
    EXPECT_EQ(compiler->compiled, 3);
  }
}

// Nothing is wrong with one that makes a mesh alone, and a solid taken out of
// one is gone.
TEST_F(PhShaderGraphResourceTest, AGeometryGraphWithoutASolidHasNoShader) {
  PhGeometryGraphResource graph;
  graph.setId("geometry");
  PhArchive model = look("solid");
  graph.setModel(model);
  built(graph);
  EXPECT_EQ(compiler->compiled, 0);
  EXPECT_FALSE(graph.program());
  EXPECT_EQ(graph.status().severity, PhSeverity::Ok);
  PhArchive solid = model;
  solid["nodes"] = PhArchive::array(
      {PhArchive::object({{"__type", "ShaderSolidOutputNode"}})});
  graph.setModel(solid);
  built(graph);
  EXPECT_TRUE(graph.program());
  graph.setModel(model);
  built(graph);
  EXPECT_FALSE(graph.program());
}

// What was a Solid Graph is one of these.
TEST_F(PhShaderGraphResourceTest, ASolidGraphIsReadAsAGeometryGraph) {
  const PhTypeInfo *type = PhTypeRegistry::findType("SolidGraphResource");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->name(), "GeometryGraphResource");
  const std::string file = ::testing::TempDir() + "PhOld.solidgraph";
  std::ofstream(file) << PhGeometryGraphResource::newFile("Solid");
  PhGeometryGraphResource graph;
  ASSERT_TRUE(graph.loadSource(file));
  EXPECT_TRUE(PhGeometryGraphResource::hasSolid(graph.model()));
  fs::remove(file);
}

TEST_F(PhShaderGraphResourceTest, AGraphsUserGivesItsValuesByName) {
  auto graph = std::make_shared<PhShaderGraphResource>();
  graph->setModel(look("red"));
  built(*graph);
  PhShaderGraphInputs inputs;
  EXPECT_FALSE(inputs.given()->program());
  EXPECT_FALSE(inputs.given()->isLive());
  EXPECT_TRUE(inputs.setGraph(graph));
  EXPECT_FALSE(inputs.setGraph(graph));
  EXPECT_TRUE(inputs.given()->isLive()) << "it reads the clock";

  // In the graph's order, its own where none is given.
  const auto before = inputs.given();
  inputs.setValue("wear", PhVariant(0.5));
  using Values = std::vector<std::array<float, 4>>;
  EXPECT_EQ(inputs.given()->valuesFor(*graph->program()),
            (Values{{0.25f, 0.5f, 0.75f, 1.0f}, {0.5f}}));
  EXPECT_EQ(before->valuesFor(*graph->program())[1][0], 0.125f)
      << "a draw under way keeps what it began with";

  const PhShaderGraphParameter picture = graph->program()->textures[0];
  EXPECT_FALSE(inputs.given()->texture(picture));
  auto texture = std::make_shared<PhImageTextureResource>();
  inputs.setTexture("picture", texture);
  EXPECT_EQ(inputs.given()->texture(picture), texture);
  EXPECT_FALSE(inputs.hasLuts());
}

TEST_F(PhShaderGraphResourceTest, ATableIsReadAsOneOfTheTextures) {
  auto graph = std::make_shared<PhShaderGraphResource>();
  graph->setModel(look("graded"));
  built(*graph);
  const PhShaderGraphParameter grade = graph->program()->textures[1];
  PhShaderGraphInputs inputs;
  inputs.setGraph(graph);
  // Each among its own kind.
  EXPECT_TRUE(inputs.hasLuts());
  EXPECT_EQ(inputs.luts(), (PhShaderGraphInputs::Luts{{"grade", nullptr}}));
  EXPECT_EQ(inputs.textures(),
            (PhShaderGraphInputs::Textures{{"picture", nullptr}}));
  // A picture left by that name, of another graph, is none.
  inputs.setTexture("grade", std::make_shared<PhImageTextureResource>());
  EXPECT_FALSE(inputs.given()->texture(grade));

  auto lut = std::make_shared<PhColorLutResource>();
  inputs.setLut("grade", lut);
  EXPECT_FALSE(inputs.given()->texture(grade)) << "nothing is read yet";
  lut->setLut(PhColorLut::identity(3));
  const auto before = inputs.given();
  const auto table = before->texture(grade);
  ASSERT_TRUE(table);
  EXPECT_EQ(table, lut->table()->texture);
  EXPECT_EQ(inputs.given(), before) << "the same as long as nothing changed";

  // One read anew is what is drawn next; a draw under way keeps the other.
  lut->setLut(PhColorLut::identity(5));
  EXPECT_EQ(before->texture(grade), table);
  EXPECT_NE(inputs.given()->texture(grade), table);
  EXPECT_EQ(inputs.given()->texture(grade), lut->table()->texture);

  inputs.setLut("grade", nullptr);
  EXPECT_FALSE(inputs.given()->texture(grade));
}
