// phantom.toml round trip (PhProject). It holds only what has to be readable
// before any subsystem exists; everything else a project carries is settings.

#include "PhEngine.hpp"
#include "os/PhFilePath.hpp"
#include "PhProject.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

class PhProjectFileTest : public ::testing::Test {
protected:
  // A project opens in a started engine: opening one loads its settings,
  // scans its assets and describes its scripts.
  static void SetUpTestSuite() {
    if (!PhEngine::getInstance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    _dir = fs::temp_directory_path() /
           ("ph-project-" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(_dir / "assets");
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(_dir, ec);
  }

  std::string tomlPath() const { return (_dir / "phantom.toml").string(); }

  std::string readAll() const {
    std::ifstream in(tomlPath());
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
  }

  fs::path _dir;
};

TEST_F(PhProjectFileTest, CreatesAReadableProject) {
  ASSERT_TRUE(PhProject::create(_dir.string(), "Rehearsal"));

  const std::string text = readAll();
  EXPECT_NE(text.find("Rehearsal"), std::string::npos);
  EXPECT_NE(text.find("assets"), std::string::npos);

  const PhProject *project = PhEngine::getInstance().openProject(tomlPath());
  ASSERT_NE(project, nullptr);
  EXPECT_EQ(project->getName(), "Rehearsal");
  EXPECT_EQ(project->getRoot(), PhFilePath::toUtf8(fs::absolute(_dir)));
  EXPECT_EQ(project->getAssetsRoot(),
            PhFilePath::toUtf8(fs::absolute(_dir) / "assets"));
  // The folder names the project as well as its file does.
  ASSERT_NE(PhEngine::getInstance().openProject(_dir.string()), nullptr);
}

// What is this machine's stays out of version control from the start: the
// editor's session, generated stubs and script builds under .phantom.
TEST_F(PhProjectFileTest, ANewProjectIgnoresWhatIsThisMachines) {
  ASSERT_TRUE(PhProject::create(_dir.string(), "Rehearsal"));
  std::ifstream in(_dir / ".gitignore");
  ASSERT_TRUE(in.is_open());
  std::ostringstream text;
  text << in.rdbuf();
  EXPECT_NE(text.str().find("/.phantom/"), std::string::npos);
  // The project itself is shared.
  EXPECT_EQ(text.str().find("phantom.toml"), std::string::npos);
  EXPECT_EQ(text.str().find("settings.toml"), std::string::npos);
}

// A project made inside a repository keeps the repository's .gitignore.
TEST_F(PhProjectFileTest, AnExistingGitIgnoreIsKept) {
  {
    std::ofstream out(_dir / ".gitignore");
    out << "build/\n";
  }
  ASSERT_TRUE(PhProject::create(_dir.string(), "Rehearsal"));
  std::ifstream in(_dir / ".gitignore");
  std::ostringstream text;
  text << in.rdbuf();
  EXPECT_EQ(text.str(), "build/\n");
}

TEST_F(PhProjectFileTest, LoadingFailsWithoutAProjectFile) {
  EXPECT_EQ(
      PhEngine::getInstance().openProject((_dir / "absent.toml").string()),
      nullptr);
}

TEST_F(PhProjectFileTest, KeepsTheDefaultsWhenTheFileOmitsThem) {
  {
    std::ofstream out(tomlPath());
    out << "[phantom]\n"; // no name, no [paths]
  }

  const PhProject *project = PhEngine::getInstance().openProject(tomlPath());
  ASSERT_NE(project, nullptr);
  EXPECT_EQ(project->getName(), "MyProject")
      << "an incomplete project file must still open, on defaults";
}

} // namespace
