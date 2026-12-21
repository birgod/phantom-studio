#include <graph/PhAbsentGraphNode.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphNode.hpp>
#include <resource/graph/PhGraphResource.hpp>
#include <serialization/PhArchiveFile.hpp>

#include <filesystem>
#include <fstream>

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
