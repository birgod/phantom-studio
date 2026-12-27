#include "scripting/PhScriptLibraryProject.hpp"

#include "scripting/PhScriptLibraryDomain.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <thread>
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

// An export carries the assets and the build, and a script kept inside its
// asset is written out only when something there runs it: one after another,
// and the build is of them all along.
TEST_F(PhScriptLibraryProjectTest, ABuildStandsBeforeItsStagedScriptsAreThere) {
  FakeProject project(root / "here");
  write(root / "here" / "assets" / "a.fk", "one");
  ASSERT_TRUE(project.stageSource("asset:1", "first"));
  ASSERT_TRUE(project.stageSource("asset:2", "second"));
  ASSERT_TRUE(project.build().success);

  const fs::path moved = root / "there";
  fs::create_directories(moved / ".phantom" / "fake");
  fs::copy(root / "here" / "assets", moved / "assets",
           fs::copy_options::recursive);
  fs::copy(fs::path(project.buildRoot()) / "bin",
           moved / ".phantom" / "fake" / "bin");
  FakeProject there(moved);
  EXPECT_TRUE(there.prebuiltMatches());
  ASSERT_TRUE(there.stageSource("asset:1", "first"));
  EXPECT_TRUE(there.prebuiltMatches());
  ASSERT_TRUE(there.stageSource("asset:2", "second"));
  EXPECT_TRUE(there.prebuiltMatches());

  // Other text than was built, or a script the build never had, is a change.
  ASSERT_TRUE(there.stageSource("asset:2", "edited"));
  EXPECT_FALSE(there.prebuiltMatches());
  ASSERT_TRUE(there.stageSource("asset:2", "second"));
  ASSERT_TRUE(there.stageSource("asset:3", "third"));
  EXPECT_FALSE(there.prebuiltMatches());
  there.unstageSource("asset:3");
  EXPECT_TRUE(there.prebuiltMatches());

  // A script of the assets that is gone still is one.
  fs::remove(moved / "assets" / "a.fk");
  EXPECT_FALSE(there.prebuiltMatches());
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

// A script read while a build that began without it is still running waits for
// one that has it, rather than taking that build's answer for its own.
TEST_F(PhScriptLibraryProjectTest, AScriptReadDuringABuildIsInTheNextOne) {
  // Its answer is how many scripts it was given.
  class Counting : public FakeProject {
  public:
    using FakeProject::FakeProject;
    BuildResult build() override {
      const size_t scripts = scriptsUnder(assetRoot()).size();
      if (++builds == 1)
        go.get_future().wait();
      return {.diagnostic = std::to_string(scripts)};
    }
    std::atomic<int> builds = 0;
    std::promise<void> go;
  };
  auto owned = std::make_unique<Counting>(root);
  Counting &project = *owned;
  PhScriptLibraryDomain domain(std::move(owned));
  const auto scriptOf = [&](const std::string &name) {
    PhScriptModuleSource source;
    source.id = name;
    source.code = name;
    source.path = (root / "assets" / (name + ".fk")).string();
    write(source.path, source.code);
    return source;
  };
  domain.stageModule(scriptOf("early"));
  ASSERT_FALSE(domain.prepareBuild(false));
  while (project.builds == 0)
    std::this_thread::yield();
  const PhScriptModuleSource late = scriptOf("late");
  project.go.set_value();
  // With the one there from the start.
  EXPECT_EQ(domain.loadModule(late).diagnostic, "3");
  EXPECT_EQ(project.builds, 2);
}
