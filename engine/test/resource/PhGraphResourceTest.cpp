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
  const uint64_t before = resource.getVersion();
  ASSERT_TRUE(resource.setModel(PhGraphArchive::saveGraph(graph)));
  EXPECT_GT(resource.getVersion(), before);
  EXPECT_TRUE(resource.isDirty());

  const uint64_t edited = resource.getVersion();
  EXPECT_FALSE(resource.setModel(PhGraphArchive::saveGraph(graph)))
      << "the same again is no edit";
  EXPECT_EQ(resource.getVersion(), edited);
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
