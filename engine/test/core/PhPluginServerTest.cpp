#include <PhPluginServer.hpp>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

fs::path testPath(const char *name) {
  const auto path = fs::temp_directory_path() / name;
  std::error_code error;
  fs::remove_all(path, error);
  return path;
}

} // namespace

TEST(PhPluginServerTest, MissingDirectoryIsOptional) {
  const auto path = testPath("phantom-missing-plugin-directory-test");
  PhPluginServer server;

  EXPECT_NO_THROW(server.loadPluginsFromDirectory(path.string()));
}

TEST(PhPluginServerTest, EmptyDirectoryIsAccepted) {
  const auto path = testPath("phantom-empty-plugin-directory-test");
  ASSERT_TRUE(fs::create_directories(path));
  PhPluginServer server;

  EXPECT_NO_THROW(server.loadPluginsFromDirectory(path.string()));

  std::error_code error;
  fs::remove_all(path, error);
}

TEST(PhPluginServerTest, InvalidDirectoryPathIsSkipped) {
  const auto path = testPath("phantom-plugin-directory-file-test");
  {
    std::ofstream file(path);
    ASSERT_TRUE(file.good());
    file << "not a directory";
  }
  PhPluginServer server;

  EXPECT_NO_THROW(server.loadPluginsFromDirectory(path.string()));

  std::error_code error;
  fs::remove(path, error);
}
