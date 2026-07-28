#include <PhPluginServer.hpp>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path testPath(const char *name) {
  const auto path = fs::temp_directory_path() / name;
  std::error_code error;
  fs::remove_all(path, error);
  return path;
}

// The real test plugins (PhTestPluginA / PhTestPluginB) are built into their
// own directory and report what was called on them through this file, which is
// the only channel that survives the library boundary being exercised.
class PluginLifecycle : public ::testing::Test {
protected:
  void SetUp() override {
    _log = fs::temp_directory_path() / "phantom-plugin-lifecycle.log";
    std::error_code error;
    fs::remove(_log, error);
#ifdef _WIN32
    _putenv_s("PH_TEST_PLUGIN_LOG", _log.string().c_str());
#else
    setenv("PH_TEST_PLUGIN_LOG", _log.c_str(), 1);
#endif
  }

  void TearDown() override {
    std::error_code error;
    fs::remove(_log, error);
#ifdef _WIN32
    _putenv_s("PH_TEST_PLUGIN_LOG", "");
#else
    unsetenv("PH_TEST_PLUGIN_LOG");
#endif
  }

  std::vector<std::string> events() const {
    std::vector<std::string> lines;
    std::ifstream file(_log);
    for (std::string line; std::getline(file, line);)
      if (!line.empty())
        lines.push_back(line);
    return lines;
  }

  int count(const std::string &event) const {
    const auto log = events();
    return static_cast<int>(std::count(log.begin(), log.end(), event));
  }

  fs::path _log;
};

} // namespace

TEST(PhPluginServerTest, MissingDirectoryIsOptional) {
  const auto path = testPath("phantom-missing-plugin-directory-test");
  PhPluginServer server;

  EXPECT_NO_THROW(server.loadPluginsFromDirectory(path.string()));
  EXPECT_EQ(server.loadedPluginCount(), 0u);
}

TEST(PhPluginServerTest, EmptyDirectoryIsAccepted) {
  const auto path = testPath("phantom-empty-plugin-directory-test");
  ASSERT_TRUE(fs::create_directories(path));
  PhPluginServer server;

  EXPECT_NO_THROW(server.loadPluginsFromDirectory(path.string()));
  EXPECT_EQ(server.loadedPluginCount(), 0u);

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

TEST(PhPluginServerTest, LifecycleCallsWithoutPluginsAreNoOps) {
  PhPluginServer server;

  EXPECT_NO_THROW(server.initializePlugins());
  EXPECT_NO_THROW(server.finalizePlugins());
  EXPECT_NO_THROW(server.unloadPlugin("NothingWasLoaded"));
}

// Loading is only dlopen + createPlugin(): PhEngine needs the module's types in
// the registry while the subsystems start, but no plugin code may run against a
// half-built engine.
TEST_F(PluginLifecycle, LoadingDoesNotInitialize) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);

  EXPECT_EQ(server.loadedPluginCount(), 2u);
  EXPECT_TRUE(events().empty());
}

TEST_F(PluginLifecycle, PluginsInitializeInLoadOrder) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();

  EXPECT_EQ(events(), (std::vector<std::string>{"A:init", "B:init"}));
}

TEST_F(PluginLifecycle, AnInitializedPluginIsNotInitializedAgain) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();
  server.initializePlugins();

  EXPECT_EQ(count("A:init"), 1);
}

// A plugin that never initialized must not be finalized, and teardown runs in
// reverse load order.
TEST_F(PluginLifecycle, OnlyInitializedPluginsAreFinalized) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();
  server.finalizePlugins();

  EXPECT_EQ(events(), (std::vector<std::string>{"A:init", "B:init", "A:fini"}));
}

TEST_F(PluginLifecycle, FinalizingTwiceIsSafe) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();
  server.finalizePlugins();
  server.finalizePlugins();

  EXPECT_EQ(count("A:fini"), 1);
}

// Regression: the plugin instance has to be destroyed before its library is
// unmapped, or the shared_ptr deleter calls destroyPlugin in freed code. The
// failing plugin is the one that used to take that path.
TEST_F(PluginLifecycle, TearingDownAfterAFailedInitializeIsSafe) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();

  EXPECT_NO_THROW(server.finalize());
  EXPECT_EQ(server.loadedPluginCount(), 0u);
}

TEST_F(PluginLifecycle, UnloadFinalizesAnInitializedPlugin) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);
  server.initializePlugins();

  server.unloadPlugin("TestA");

  EXPECT_EQ(server.loadedPluginCount(), 1u);
  EXPECT_EQ(count("A:fini"), 1);
}

// Bundles are keyed by the id in their manifest, and a second bundle claiming a
// loaded id is ignored rather than resolved by comparing versions.
TEST_F(PluginLifecycle, PluginsAreIdentifiedByTheirManifest) {
  PhPluginServer server;
  server.loadPluginsFromDirectory(PH_TEST_PLUGIN_DIR);

  EXPECT_TRUE(server.isLoaded("TestA"));
  EXPECT_TRUE(server.isLoaded("TestB"));
  ASSERT_EQ(server.manifests().size(), 2u);
  EXPECT_EQ(server.manifests()[0].id, "TestA");

  const auto *manifest = server.manifestOf("TestA");
  ASSERT_NE(manifest, nullptr);
  EXPECT_EQ(manifest->version, "1.0.0");
  EXPECT_FALSE(server.bundleDir("TestA").empty());

  server.loadBundle(server.bundleDir("TestA"));
  EXPECT_EQ(server.loadedPluginCount(), 2u);
}

// A directory that is not a bundle is not a plugin: discovery keys on
// plugin.toml, so a stray shared object is never mapped.
TEST(PhPluginServerTest, DirectoryWithoutAManifestIsNotAPlugin) {
  const auto path = testPath("phantom-plugin-bundleless-test");
  ASSERT_TRUE(fs::create_directories(path / "NotAPlugin"));
  PhPluginServer server;

  server.loadPluginsFromDirectory(path.string());
  EXPECT_EQ(server.loadedPluginCount(), 0u);

  std::error_code error;
  fs::remove_all(path, error);
}
