#include "scripting/PhScriptLibraryProject.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

void write(const fs::path &path, const std::string &text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

// A language whose compiler writes a file.
class FakeProject : public PhScriptLibraryProject {
public:
  explicit FakeProject(const fs::path &root)
      : PhScriptLibraryProject(root.string(), {.language = "fake",
                                               .displayName = "Fake",
                                               .extension = ".fk",
                                               .generatedSource = "all.fk",
                                               .libraryPath = "out/lib.so"}) {}

  bool canBuild() const override { return true; }
  bool writeApi() override { return true; }
  BuildResult build() override {
    sweepStaged();
    write(stagedRoot() / "all.fk", "generated");
    const Record from = record();
    if (whileBuilding)
      whileBuilding();
    write(libraryPath(), "library");
    keepBuild(from);
    return {.success = true, .libraryPath = libraryPath()};
  }

  std::function<void()> whileBuilding;

protected:
  std::vector<fs::path> buildInputs() const override {
    std::vector<fs::path> inputs = scriptsUnder(assetRoot());
    std::ranges::copy(scriptsUnder(stagedRoot()), std::back_inserter(inputs));
    return inputs;
  }
};

class PhScriptLibraryProjectTest : public ::testing::Test {
protected:
  fs::path root = fs::temp_directory_path() / "PhScriptLibraryProjectTest" /
                  std::to_string(std::random_device{}());

  void SetUp() override { write(root / "assets" / "a.fk", "one"); }
  void TearDown() override {
    std::error_code ec;
    fs::remove_all(root, ec);
  }
};

} // namespace

TEST_F(PhScriptLibraryProjectTest, ABuildStandsUntilAScriptChanges) {
  FakeProject project(root);
  EXPECT_FALSE(project.isUpToDate());
  EXPECT_FALSE(project.prebuiltMatches());

  ASSERT_TRUE(project.build().success);
  EXPECT_TRUE(project.isUpToDate());
  EXPECT_TRUE(project.prebuiltMatches());

  write(root / "assets" / "a.fk", "two");
  EXPECT_FALSE(project.isUpToDate());
  EXPECT_FALSE(project.prebuiltMatches());

  // A script gone is a change too: its classes are still in the library.
  write(root / "assets" / "a.fk", "one");
  EXPECT_TRUE(project.isUpToDate());
  write(root / "assets" / "b.fk", "more");
  EXPECT_FALSE(project.isUpToDate());
  ASSERT_TRUE(project.build().success);
  fs::remove(root / "assets" / "b.fk");
  EXPECT_FALSE(project.isUpToDate());
}

TEST_F(PhScriptLibraryProjectTest, AnEditWhileItBuildsIsNotBuilt) {
  FakeProject project(root);
  project.whileBuilding = [this] { write(root / "assets" / "a.fk", "later"); };
  ASSERT_TRUE(project.build().success);
  EXPECT_FALSE(project.isUpToDate());
  EXPECT_FALSE(project.prebuiltMatches());
}

TEST_F(PhScriptLibraryProjectTest, WhatAnotherSessionStagedIsSwept) {
  {
    FakeProject before(root);
    ASSERT_TRUE(before.stageSource("asset:1", "old"));
    ASSERT_TRUE(before.build().success);
  }
  FakeProject project(root);
  ASSERT_TRUE(project.stageSource("asset:2", "new"));
  // Windows takes "asset:2.fk" for a stream of a file named "asset".
  const fs::path staged = project.stagedPathFor("asset:2");
  EXPECT_EQ(staged.filename(), "asset_2.fk");
  ASSERT_TRUE(project.build().success);
  EXPECT_FALSE(fs::exists(project.stagedPathFor("asset:1")));
  EXPECT_TRUE(fs::exists(staged));
  EXPECT_TRUE(fs::exists(staged.parent_path() / "all.fk"));

  project.unstageSource("asset:2");
  EXPECT_FALSE(fs::exists(staged));
}

TEST_F(PhScriptLibraryProjectTest, APackageComesBackFromTheRecordAsItWas) {
  FakeProject project(root);
  PhScriptPackage plain;
  plain.name = "plain";
  PhScriptPackage full;
  full.name = "full";
  full.version = "1.2";
  full.features = {"x", "y"};
  full.source = "https://example.com/full";
  const std::vector<PhScriptPackage> packages{plain, full};

  EXPECT_TRUE(project.fetchedPackages().empty());
  ASSERT_TRUE(project.setFetched(packages, "lock\n\nname = other\n"));
  EXPECT_EQ(project.fetchedPackages(), packages);
  project.clearFetched();
  EXPECT_TRUE(project.fetchedText().empty());
}
