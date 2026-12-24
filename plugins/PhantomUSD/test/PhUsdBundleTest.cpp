#include <plugin/PhPluginServer.hpp>

#include <algorithm>
#include <filesystem>
#include <string>

#include <gtest/gtest.h>

// The built bundle loaded as the engine loads it, from a folder it was copied
// to: what it needs has to be in it.

namespace fs = std::filesystem;

namespace {

class PhUsdBundle : public ::testing::Test {
protected:
  void SetUp() override {
    fs::remove_all(_root);
    fs::create_directories(_root);
  }
  void TearDown() override {
    std::error_code error;
    fs::remove_all(_root, error);
  }

  std::string copyOf(const char *id) {
    fs::copy(fs::path(PH_PLUGINS_FOLDER) / id, _root / id,
             fs::copy_options::recursive);
    return (_root / id).string();
  }

  static PhPluginState stateOf(const PhPluginServer &plugins, const char *id) {
    for (const auto &info : plugins.plugins())
      if (info.id == id)
        return info.state;
    return PhPluginState::Failed;
  }

  const fs::path _root = fs::temp_directory_path() / "ph-usd-bundle";
};

} // namespace

TEST_F(PhUsdBundle, CarriesTheSchemasAndComesBackAfterItWentAway) {
  PhPluginServer plugins;
  const std::string bundle = copyOf("USD");
  for (int round = 0; round < 2; ++round) {
    ASSERT_TRUE(plugins.loadBundle(bundle)) << round;
    plugins.initializePlugins();
    EXPECT_EQ(stateOf(plugins, "USD"), PhPluginState::Active) << round;
    plugins.unloadPlugin("USD");
  }
}

#ifdef PH_HAS_OPEN3D
// Both carry a libtbb of one name, and the process holds the first.
TEST_F(PhUsdBundle, LivesWithOpen3D) {
  PhPluginServer plugins;
  ASSERT_TRUE(plugins.loadBundle(copyOf("Open3D")));
  ASSERT_TRUE(plugins.loadBundle(copyOf("USD")));
  plugins.initializePlugins();
  EXPECT_EQ(stateOf(plugins, "Open3D"), PhPluginState::Active);
  EXPECT_EQ(stateOf(plugins, "USD"), PhPluginState::Active);
}
#endif
