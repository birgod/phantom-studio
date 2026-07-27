// phantom.toml round-trip. The file is small and private to PhEngine.cpp now,
// so this is what keeps its shape honest: everything else a project carries
// moved to the settings layer, and only this has to be readable before any
// subsystem exists.

#include "PhEngine.hpp"
#include "PhFilePath.hpp"
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace {

class PhProjectFileTest : public ::testing::Test {
protected:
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
  ASSERT_TRUE(PhEngine::createProject(tomlPath(), "Rehearsal"));

  const std::string text = readAll();
  EXPECT_NE(text.find("Rehearsal"), std::string::npos);
  EXPECT_NE(text.find("assets"), std::string::npos);

  ASSERT_TRUE(PhEngine::getInstance().load(tomlPath()));
  EXPECT_EQ(PhEngine::getInstance().getProjectName(), "Rehearsal");
  EXPECT_EQ(PhEngine::getInstance().getProjectRoot(),
            PhFilePath::toUtf8(fs::absolute(_dir)));
}

TEST_F(PhProjectFileTest, LoadingFailsWithoutAProjectFile) {
  EXPECT_FALSE(
      PhEngine::getInstance().load((_dir / "absent.toml").string()));
}

TEST_F(PhProjectFileTest, KeepsTheDefaultsWhenTheFileOmitsThem) {
  {
    std::ofstream out(tomlPath());
    out << "[phantom]\n"; // no name, no [paths]
  }

  ASSERT_TRUE(PhEngine::getInstance().load(tomlPath()));
  EXPECT_EQ(PhEngine::getInstance().getProjectName(), "MyProject")
      << "an incomplete project file must still open, on defaults";
}

} // namespace
