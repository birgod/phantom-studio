#include <graph/PhAbsentGraphNode.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGroupNode.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhRegistrationBlock.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <resource/graph/PhGraphResource.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/graph/PhParticleGraphResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include <serialization/PhArchiveFile.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

struct TempDir {
  fs::path path;
  TempDir() {
    path =
        fs::temp_directory_path() /
        ("ph-graph-resource-" +
         std::to_string(::testing::UnitTest::GetInstance()->random_seed()) +
         "-" + ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() { fs::remove_all(path); }
};

size_t nodesIn(const PhArchive &model) {
  const PhArchive *nodes = model.find("nodes");
  return nodes ? nodes->size() : 0;
}

} // namespace

TEST(PhGraphResource, WritesItsModelAndReadsItBack) {
  TempDir dir;
  const std::string file = (dir.path / "Pick.graph").string();

  PhGraph graph;
  auto *math = graph.createNode("MathNode");
  auto *log = graph.createNode("LogNode");
  ASSERT_TRUE(math && log);
  ASSERT_TRUE(graph.connectByPortNames(math, "out", log, "in"));
  PhGraphResource written;
  ASSERT_TRUE(written.setModel(PhGraphArchive::saveGraph(graph)));
  ASSERT_TRUE(written.saveSource(file));
  EXPECT_FALSE(written.isDirty());

  PhGraphResource read;
  ASSERT_TRUE(read.loadSource(file));
  EXPECT_EQ(read.model(), written.model())
      << "the file's id is the graph's too: what its runs are known by";
  EXPECT_EQ(read.model().find(PhArchiveFile::VersionKey), nullptr)
      << "the file's version is the file's, not the model's";
}

// Whoever plays a Graph says how; one edited as a Graph Scene, or a file that
// still says, does not.
TEST(PhGraphResource, AModelHasNoExecution) {
  PhGraph graph;
  graph.setExecution(PhGraphExecution::OneShot);
  PhGraphResource resource;
  ASSERT_TRUE(resource.setModel(PhGraphArchive::saveGraph(graph)));
  EXPECT_EQ(resource.model().find("execution"), nullptr);
}

TEST(PhGraphResource, AnEditIsFollowedBeforeItIsSaved) {
  PhGraph graph;
  graph.createNode("MathNode");
  PhGraphResource resource;
  const uint64_t before = resource.version();
  ASSERT_TRUE(resource.setModel(PhGraphArchive::saveGraph(graph)));
  EXPECT_GT(resource.version(), before);
  EXPECT_TRUE(resource.isDirty());

  const uint64_t edited = resource.version();
  EXPECT_FALSE(resource.setModel(PhGraphArchive::saveGraph(graph)))
      << "the same again is no edit";
  EXPECT_EQ(resource.version(), edited);
}

TEST(PhGraphResource, ANewAssetsEmptyFileIsAnEmptyGraph) {
  TempDir dir;
  const std::string file = (dir.path / "New.graph").string();
  std::ofstream(file).close();

  PhGraphResource graph;
  ASSERT_TRUE(graph.loadSource(file));
  EXPECT_EQ(nodesIn(graph.model()), 0u);
  EXPECT_TRUE(graph.saveSource());
}

TEST(PhGraphResource, AReloadReadsWhatTheFileSaysNow) {
  TempDir dir;
  const std::string file = (dir.path / "Changed.graph").string();
  PhGraph written;
  written.createNode("MathNode");
  PhGraphResource other;
  other.setModel(PhGraphArchive::saveGraph(written));
  ASSERT_TRUE(other.saveSource(file));

  PhGraphResource graph;
  ASSERT_TRUE(graph.loadSource(file));
  graph.load();
  ASSERT_EQ(nodesIn(graph.model()), 1u);

  written.createNode("LogNode");
  other.setModel(PhGraphArchive::saveGraph(written));
  ASSERT_TRUE(other.saveSource(file));
  graph.reload();
  EXPECT_EQ(nodesIn(graph.model()), 2u);
}

TEST(PhGraphResource, ANewFileIsReadyToStart) {
  TempDir dir;
  const std::string file = (dir.path / "Started.graph").string();
  std::ofstream(file) << PhGraphResource::newFile("");
  PhGraphResource graph;
  ASSERT_TRUE(graph.loadSource(file));
  EXPECT_EQ(nodesIn(graph.model()), 3u)
      << "Graph Input, the work standing in, Graph Output";
}

// One whose nodes are the engine's own has them whatever is on.
TEST(PhGraphResource, ANewGeometryGraphIsReadyToWorkWith) {
  const PhArchive file = PhArchive::parse(PhGeometryGraphResource::newFile(""),
                                          PhArchive::Format::YAML);
  EXPECT_TRUE(PhGeometryGraphResource::hasGeometry(file));
  EXPECT_FALSE(PhGeometryGraphResource::hasSolid(file));
  PhGraph graph;
  graph.setFamily(PhGeometryGraphResource::kFamily);
  ASSERT_TRUE(PhGraphArchive::loadGraph(graph, file));
  EXPECT_EQ(graph.nodeCount(), 3u);
  EXPECT_EQ(graph.connectionCount(), 2u);
  for (const auto *node : graph.nodes())
    EXPECT_EQ(dynamic_cast<const PhAbsentGraphNode *>(node), nullptr);
}

// Made before the plugin its nodes are of is on, it has them all the same: what
// stands for them until then, wired as they are.
TEST(PhGraphResource, ANewFileWaitsForThePluginOfItsNodes) {
  using Types = std::vector<std::string>;
  struct New {
    std::string file;
    Types types;
    size_t wires;
  };
  for (const New &made :
       {New{PhShaderGraphResource::newFile(""),
            {"ShaderColorNode", "ShaderSurfaceNode"},
            1},
        New{PhLayerShaderResource::newFile(""),
            {"ShaderPictureNode", "ShaderLayerOutputNode"},
            2},
        New{PhParticleGraphResource::newFile(""),
            {"ShaderParticleNode", "ShaderCurlNoiseNode",
             "ShaderParticleStepNode"},
            2},
        New{PhGeometryGraphResource::newFile("Solid"),
            {"ShaderSolidSphereNode", "ShaderSolidBoxNode",
             "ShaderSolidCombineNode", "ShaderSolidOutputNode"},
            3}}) {
    SCOPED_TRACE(made.types.back());
    PhGraph graph;
    ASSERT_TRUE(PhGraphArchive::loadGraph(
        graph, PhArchive::parse(made.file, PhArchive::Format::YAML)));
    Types types;
    for (const auto *node : graph.nodes()) {
      const auto *absent = dynamic_cast<const PhAbsentGraphNode *>(node);
      ASSERT_NE(absent, nullptr);
      types.push_back(absent->absentType());
    }
    EXPECT_EQ(types, made.types);
    EXPECT_GT(graph.nodes().back()->position().x(), 0.0f);
    ASSERT_EQ(graph.connectionCount(), made.wires);
    for (const auto *wire : graph.connections())
      EXPECT_TRUE(wire->fromPort() && wire->toPort());
    // Opened and saved, it says no more of them than it did.
    const PhArchive saved = PhGraphArchive::saveGraph(graph);
    for (const auto &node : saved.find("nodes")->elements())
      EXPECT_FALSE(node.find("name"));
  }
}

namespace {

// A graph whose first node is a plugin's that is not loaded, wired to the
// second: the file names its type, and no type of that name is registered.
PhArchive graphWithAnAbsentPluginsNode(std::string *absentId) {
  PhGraph graph;
  auto *math = graph.createNode("MathNode");
  auto *log = graph.createNode("LogNode");
  EXPECT_TRUE(math && log && graph.connectByPortNames(math, "out", log, "in"));
  PhArchive model = PhGraphArchive::saveGraph(graph);
  PhArchive &absent = model["nodes"][0];
  absent["__type"] = "PhAbsentPluginNode";
  absent["gain"] = 0.25;
  *absentId = absent.value("id", std::string());
  return model;
}

const PhArchive *nodeNamed(const PhArchive &model, const std::string &id) {
  if (const PhArchive *nodes = model.find("nodes"); nodes && nodes->isArray())
    for (const auto &node : nodes->elements())
      if (node.value("id", std::string()) == id)
        return &node;
  return nullptr;
}

} // namespace

// A project that turns a plugin off still has its nodes in its graphs; opening
// a graph without it and saving must hand them back, wires and all.
TEST(PhGraphArchive, ANodeOfAnAbsentPluginSurvivesASave) {
  std::string id;
  const PhArchive written = graphWithAnAbsentPluginsNode(&id);
  ASSERT_FALSE(id.empty());

  PhGraph graph;
  ASSERT_TRUE(PhGraphArchive::loadGraph(graph, written));
  const PhArchive saved = PhGraphArchive::saveGraph(graph);

  const PhArchive *before = nodeNamed(written, id);
  const PhArchive *after = nodeNamed(saved, id);
  ASSERT_NE(before, nullptr);
  ASSERT_NE(after, nullptr);
  EXPECT_EQ(*after, *before);
  ASSERT_NE(saved.find("connections"), nullptr);
  EXPECT_EQ(*saved.find("connections"), *written.find("connections"));
}

// What every node has is the user's to change on the stand-in too: moved, it
// is saved where it was moved to, with the plugin's values as they were.
TEST(PhGraphArchive, AnAbsentNodeMovedIsSavedWhereItWasMoved) {
  std::string id;
  const PhArchive written = graphWithAnAbsentPluginsNode(&id);
  PhGraph graph;
  ASSERT_TRUE(PhGraphArchive::loadGraph(graph, written));
  auto *absent = dynamic_cast<PhAbsentGraphNode *>(graph.nodes().front());
  ASSERT_NE(absent, nullptr);
  EXPECT_EQ(absent->absentType(), "PhAbsentPluginNode");
  absent->setPosition(PhVector2f(120.0f, 48.0f));

  const PhArchive saved = PhGraphArchive::saveGraph(graph);
  const PhArchive *after = nodeNamed(saved, id);
  ASSERT_NE(after, nullptr);
  EXPECT_EQ(after->value("__type", std::string()), "PhAbsentPluginNode");
  EXPECT_DOUBLE_EQ(after->value("gain", 0.0), 0.25);
  EXPECT_NE(*after->find("position"),
            *nodeNamed(written, id)->find("position"));
}

// A copy of it (duplicate, paste) carries what the file had, under fresh ids.
TEST(PhGraphArchive, AnAbsentNodeGoesWithACopy) {
  std::string id;
  PhGraph graph;
  ASSERT_TRUE(
      PhGraphArchive::loadGraph(graph, graphWithAnAbsentPluginsNode(&id)));
  auto copy = PhGraphArchive::instantiateNode(
      PhGraphArchive::saveNode(*graph.nodes().front()));
  auto *absent = dynamic_cast<PhAbsentGraphNode *>(copy.get());
  ASSERT_NE(absent, nullptr);
  EXPECT_NE(absent->id(), id);
  EXPECT_DOUBLE_EQ(absent->archive().value("gain", 0.0), 0.25);
  EXPECT_EQ(absent->allPorts().size(),
            graph.nodes().front()->allPorts().size());
}

namespace {

// What the plugin of graphWithAnAbsentPluginsNode() makes, once it is on.
class AbsentPluginNode : public PhGraphNode {
public:
  AbsentPluginNode() {
    setName("Of a Plugin");
    addOutput("out", "channels");
  }
  double gain = 0.0;
};

// Turned on for as long as it lives: what it made has to be gone by then.
struct AbsentPlugin {
  AbsentPlugin() {
    PhRegistrationBlock::Scope scope("AbsentPlugin");
    const PhRegistrationBlock registration([] {
      PhType<AbsentPluginNode>("PhAbsentPluginNode")
          .constructor<>()
          .base<PhGraphNode>()
          .property("gain", &AbsentPluginNode::gain);
    });
    EXPECT_EQ(PhRegistrationBlock::run("AbsentPlugin"), "");
  }
  ~AbsentPlugin() { PhRegistrationBlock::withdraw("AbsentPlugin"); }
};

} // namespace

// Turned on while the graph is open, the plugin gets its node back: the same
// node to the wires, the file and whoever knows it by its id. The others are
// left alone, playing as they were.
TEST(PhGraphArchive, ANodeOfAPluginTurnedOnComesBack) {
  std::string id;
  const PhArchive written = graphWithAnAbsentPluginsNode(&id);
  auto graph = std::make_unique<PhGraph>();
  ASSERT_TRUE(PhGraphArchive::loadGraph(*graph, written));
  graph->loadNode();
  graph->startNode();
  auto *log = graph->nodes()[1];
  graph->nodes()[0]->setPosition(PhVector2f(120.0f, 48.0f));
  PhArchive moved = PhGraphArchive::saveGraph(*graph);
  // Of the node the file was made with, not of the plugin's; and written last,
  // where the plugin's node has it first.
  moved["nodes"][0].remove("operation");
  moved["nodes"][0].remove("match");
  moved["nodes"][0].remove("gain");
  EXPECT_EQ(PhGraphArchive::reviveAbsentNodes(*graph), 0u) << "still off";

  const AbsentPlugin plugin;
  EXPECT_EQ(PhGraphArchive::reviveAbsentNodes(*graph), 1u);
  ASSERT_EQ(graph->nodeCount(), 2u);
  auto *node = dynamic_cast<AbsentPluginNode *>(graph->nodes()[0]);
  ASSERT_NE(node, nullptr) << "in the place the file had it";
  EXPECT_EQ(node->id(), id);
  EXPECT_DOUBLE_EQ(node->gain, 0.25);
  EXPECT_FLOAT_EQ(node->position().x(), 120.0f);
  EXPECT_TRUE(node->isStarted());
  EXPECT_EQ(graph->nodes()[1], log);
  EXPECT_TRUE(log->isStarted());

  ASSERT_EQ(graph->connectionCount(), 1u);
  EXPECT_EQ(graph->connections()[0]->fromPort(), node->findOutput("out"));
  EXPECT_EQ(graph->connections()[0]->toPort()->node(), log);
  graph->updateNode(0.01);
  PhArchive saved = PhGraphArchive::saveGraph(*graph);
  saved["nodes"][0].remove("gain");
  EXPECT_EQ(saved, moved) << "nothing to save";
  EXPECT_EQ(PhGraphArchive::reviveAbsentNodes(*graph), 0u);

  graph.reset();
}

// What the file did not say of it is as the plugin has it, not as it was for
// what stood in; what was changed meanwhile is as it was changed.
TEST(PhGraphArchive, ANodeOfAPluginTurnedOnBeginsAsThePluginHasIt) {
  std::string id;
  PhArchive written = graphWithAnAbsentPluginsNode(&id);
  written["nodes"][0].remove("name");
  written["nodes"][0].remove("position");
  auto graph = std::make_unique<PhGraph>();
  ASSERT_TRUE(PhGraphArchive::loadGraph(*graph, written));
  graph->nodes()[0]->setPosition(PhVector2f(120.0f, 48.0f));
  const AbsentPlugin plugin;
  EXPECT_EQ(PhGraphArchive::reviveAbsentNodes(*graph), 1u);
  EXPECT_EQ(graph->nodes()[0]->id(), id);
  EXPECT_EQ(graph->nodes()[0]->name(), "Of a Plugin");
  EXPECT_FLOAT_EQ(graph->nodes()[0]->position().x(), 120.0f);
  graph.reset();
}

TEST(PhGraphArchive, ANodeInAGroupOfAPluginTurnedOnComesBack) {
  auto graph = std::make_unique<PhGraph>();
  auto *group = static_cast<PhGroupNode *>(
      graph->addNode(std::make_shared<PhGroupNode>()));
  auto *math = graph->createNodeInGroup(group->id(), "MathNode");
  auto *log = graph->createNodeInGroup(group->id(), "LogNode");
  ASSERT_TRUE(math && log);
  ASSERT_NE(
      group->container().connect(math->findOutput("out"), log->findInput("in")),
      nullptr);
  const std::string id = math->id();
  PhArchive model = PhGraphArchive::saveGraph(*graph);
  // Behind the two ends of the group.
  PhArchive &inside = model["nodes"][0]["nodes"][2];
  ASSERT_EQ(inside.value("id", std::string()), id);
  inside["__type"] = "PhAbsentPluginNode";
  ASSERT_TRUE(PhGraphArchive::loadGraph(*graph, model));

  const AbsentPlugin plugin;
  EXPECT_EQ(PhGraphArchive::reviveAbsentNodes(*graph), 1u);
  group = dynamic_cast<PhGroupNode *>(graph->nodes()[0]);
  ASSERT_NE(group, nullptr);
  ASSERT_EQ(group->container().nodeCount(), 4u);
  auto *node = dynamic_cast<AbsentPluginNode *>(group->container().nodes()[2]);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->id(), id);
  EXPECT_EQ(node->parent(), group);
  EXPECT_EQ(node->graph(), graph.get());
  ASSERT_EQ(group->container().connections().size(), 1u);
  EXPECT_EQ(group->container().connections()[0]->fromPort(),
            node->findOutput("out"));

  graph.reset();
}
