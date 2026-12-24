// The Folder node in a graph that runs: what it lists, and one pulse a file.

#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <graph/PhListValue.hpp>
#include <graph/nodes/image/PhImageLoadNode.hpp>
#include <graph/nodes/os/PhFolderNode.hpp>
#include <os/PhFilePath.hpp>
#include "PhGraphAssetsTest.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Names = std::vector<std::string>;

class PhFolderNodeTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    fs::create_directories(root / "assets" / "photos");
    folder = add<PhFolderNode>(graph);
    folder->setPath("assets://photos");
  }
  // A picture `width` across.
  void picture(const std::string &name, int width,
               std::chrono::seconds ago = 0s) {
    PhImage image(width, 1, PhPixelFormat::RGBA8);
    image.fill(64);
    const fs::path file = root / "assets" / "photos" / name;
    ASSERT_TRUE(PhWriteImage(PhFilePath::toUtf8(file), image));
    if (ago > 0s)
      fs::last_write_time(file, fs::file_time_type::clock::now() - ago);
  }
  bool until(const std::function<bool()> &done) {
    const auto end = std::chrono::steady_clock::now() + 15s;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      graph.update(1.0 / 60.0);
      std::this_thread::sleep_for(2ms);
    }
    return true;
  }
  Names files() const {
    Names names;
    for (const PhVariant &item :
         phItemsOf(folder->findOutput("files")->value()))
      names.push_back(item.toString());
    return names;
  }
  std::string text(const char *output) const {
    return folder->findOutput(output)->value().toString();
  }
  uint64_t pulses(const char *output) const {
    return folder->findOutput(output)->revision();
  }

  PhGraphScene graph;
  PhFolderNode *folder = nullptr;
};

} // namespace

TEST_F(PhFolderNodeTest, ListsItsFilesInTheOrderAskedFor) {
  picture("p2.png", 4, 100s);
  picture("p10.png", 4, 300s);
  picture("p1.png", 4, 200s);
  std::ofstream(root / "assets" / "photos" / "notes.txt") << "x";
  folder->setKind(PhFolderFiles::Images);
  const uint64_t added = pulses("added");
  graph.start();
  ASSERT_TRUE(until([&] { return !files().empty(); }));
  EXPECT_EQ(files(), (Names{"assets://photos/p1.png", "assets://photos/p2.png",
                            "assets://photos/p10.png"}));
  EXPECT_EQ(folder->findOutput("count")->value().toInt32(), 3);
  EXPECT_EQ(folder->status().severity, PhSeverity::Ok);
  folder->setOrder(PhFolderOrder::NewestFirst);
  graph.update(1.0 / 60.0);
  EXPECT_EQ(files().front(), "assets://photos/p2.png");
  folder->setOrder(PhFolderOrder::OldestFirst);
  graph.update(1.0 / 60.0);
  EXPECT_EQ(files().front(), "assets://photos/p10.png");
  EXPECT_EQ(pulses("added"), added);

  folder->setPattern("p1*; nothing");
  ASSERT_TRUE(until([&] { return files().size() == 2; }));
  folder->setPath("assets://nowhere");
  ASSERT_TRUE(
      until([&] { return folder->status().severity == PhSeverity::Error; }));
  folder->setPath("");
  graph.update(1.0 / 60.0);
  EXPECT_TRUE(files().empty());
  EXPECT_EQ(folder->status().severity, PhSeverity::Info);
}

// Several at once are told one at a step, the first first.
TEST_F(PhFolderNodeTest, TellsOfEachThatComes) {
  graph.start();
  ASSERT_TRUE(
      until([&] { return folder->status().severity == PhSeverity::Ok; }));
  picture("c.png", 4, 30s);
  picture("a.png", 4, 20s);
  picture("b.png", 4, 10s);
  Names came;
  uint64_t seen = pulses("added");
  ASSERT_TRUE(until([&] {
    if (const uint64_t now = pulses("added"); now != seen) {
      EXPECT_EQ(now, seen + 1);
      seen = now;
      came.push_back(text("name"));
      EXPECT_EQ(text("file"), "assets://photos/" + text("name"));
    }
    return came.size() == 3;
  }));
  EXPECT_EQ(came, (Names{"c.png", "a.png", "b.png"}));
  const uint64_t removed = pulses("removed");
  fs::remove(root / "assets" / "photos" / "a.png");
  ASSERT_TRUE(until([&] { return pulses("removed") != removed; }));
  EXPECT_EQ(text("name"), "a.png");
  EXPECT_EQ(files().size(), 2u);
}

TEST_F(PhFolderNodeTest, StartsWithThoseThereWhenAskedTo) {
  picture("a.png", 4, 200s);
  picture("b.png", 4, 100s);
  folder->setExistingToo(true);
  for (int run = 0; run < 2; ++run) {
    const uint64_t before = pulses("added");
    graph.start();
    ASSERT_TRUE(until([&] { return pulses("added") == before + 2; })) << run;
    EXPECT_EQ(text("name"), "b.png");
    graph.stop();
    EXPECT_EQ(folder->status().severity, PhSeverity::Info);
  }
}

// The picture that came last is the one shown, also when it is written anew
// under its old name.
TEST_F(PhFolderNodeTest, ShowsThePictureThatCame) {
  auto *load = add<PhImageLoadNode>(graph);
  ASSERT_TRUE(load->exposeProperty("path"));
  wire(graph, folder, "file", load, "path");
  wire(graph, folder, "changed", load, "reload");
  graph.start();
  ASSERT_TRUE(
      until([&] { return folder->status().severity == PhSeverity::Ok; }));
  const auto width = [&] {
    return load->findOutput("width")->value().toInt32();
  };
  picture("visitor.png", 5);
  EXPECT_TRUE(until([&] { return width() == 5; }));
  picture("next.png", 7);
  EXPECT_TRUE(until([&] { return width() == 7; }));
  picture("next.png", 9);
  EXPECT_TRUE(until([&] { return width() == 9; }));
}
