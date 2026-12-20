#include <plugin/PhPluginServer.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariantCast.hpp>
#include <resource/device/PhDepthCameraResource.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#include <gtest/gtest.h>

// The other test compiles the plugin's sources; this one has none of them, and
// takes the bundle as it ships: copied somewhere else, loaded the way the
// editor loads it, so it has to find the SDK from nothing but what is beside
// it.

namespace fs = std::filesystem;
using namespace std::chrono_literals;

TEST(PhantomAzureKinectBundle, RunsFromWhereverItIsCopied) {
  const fs::path root =
      fs::temp_directory_path() /
      ("PhantomAzureKinectBundleTest-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  const fs::path bundle = root / "AzureKinect";
  fs::create_directories(root);
  fs::copy(PH_AZURE_KINECT_BUNDLE, bundle,
           fs::copy_options::recursive | fs::copy_options::copy_symlinks);

  // Off until a user turns it on, which there is no user here to do.
  {
    std::ifstream in(bundle / "plugin.toml");
    std::stringstream manifest;
    manifest << in.rdbuf();
    std::string text = manifest.str();
    const std::string off = "default_enabled = false";
    const size_t at = text.find(off);
    ASSERT_NE(at, std::string::npos);
    text.replace(at, off.size(), "default_enabled = true");
    in.close();
    std::ofstream(bundle / "plugin.toml") << text;
  }

  {
    PhPluginServer server;
    server.loadPluginsFromDirectory(root.string());
    const PhPluginInfo *info = server.pluginInfo("AzureKinect");
    ASSERT_NE(info, nullptr);
    ASSERT_TRUE(server.isLoaded("AzureKinect")) << info->statusMessage;
    server.initializePlugins();

    PhTypeInfo *type = PhTypeRegistry::findType("AzureKinectDeviceResource");
    ASSERT_NE(type, nullptr);
    {
      const auto camera =
          PhVariantCast::convert<std::shared_ptr<PhDepthCameraResource>>(
              type->create())
              .value_or(nullptr);
      ASSERT_NE(camera, nullptr);

      // Through the module to the SDK and back.
      const std::string connected = camera->deviceOptions();
      camera->enable();
      std::this_thread::sleep_for(300ms);
      if (connected.empty()) {
        EXPECT_FALSE(camera->isStreaming());
        EXPECT_EQ(camera->status().message, "no camera connected");
      }
      camera->disable();
    }
    server.finalizePlugins();
    server.unloadPlugin("AzureKinect");
    EXPECT_FALSE(server.isLoaded("AzureKinect"));
  }

  std::error_code ignored;
  fs::remove_all(root, ignored);
}
