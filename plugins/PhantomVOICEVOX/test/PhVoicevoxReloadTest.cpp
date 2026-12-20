#include <graph/nodes/ai/PhVoiceNode.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {
// The built bundle, alone in a root of its own: loading a bundle discovers its
// siblings.
fs::path bundleAlone() {
  const fs::path built = PH_TEST_VOICEVOX_BUNDLE;
  const fs::path root = fs::temp_directory_path() / "ph-voicevox-reload";
  fs::remove_all(root);
  fs::create_directories(root / "VOICEVOX");
  // Not the dictionary (103 MB): the core stops for it once past the runtime.
  fs::copy(built / "bin", root / "VOICEVOX" / "bin",
           fs::copy_options::recursive);
  fs::copy_file(built / "plugin.toml", root / "VOICEVOX" / "plugin.toml");
  return root / "VOICEVOX";
}
} // namespace

// The core is a Rust library, and a Rust library mapped a second time after
// being unmapped crashes the process. The plugin pins it; this loads the
// built bundle, has the core run, unloads it and does it all again. Its own
// executable: one that compiles the plugin's sources in already has its types.
TEST(PhVoicevoxReload, UnloadingAndLoadingAgainRunsTheCoreBothTimes) {
  const fs::path bundle = bundleAlone();

  for (int round = 0; round < 2; ++round) {
    PhPluginServer plugins;
    ASSERT_TRUE(plugins.loadBundle(bundle.string())) << round;
    plugins.initializePlugins();
    {
      // Into the core through the plugin's voice node: it loads the runtime
      // the bundle ships, and stops at the dictionary this copy lacks. The
      // node (the module's code) is gone before the module is.
      PhGraphScene scene;
      auto *voice = dynamic_cast<PhVoiceNode *>(
          scene.graph().createNode("VoicevoxCoreVoiceNode"));
      ASSERT_NE(voice, nullptr) << round;
      ASSERT_TRUE(voice->setProperty("voice", PhVariant(std::string("3"))));
      const auto response = voice->synthesizer()->synthesize("こんにちは", {});
      EXPECT_FALSE(response.ok);
      EXPECT_NE(response.errorMessage.find("dictionary"), std::string::npos)
          << round << ": " << response.errorMessage;
    }
    plugins.unloadPlugin("VOICEVOX");
#if defined(__linux__)
    // Whatever becomes of the plugin's module, the core stays. (With GCC the
    // module itself stays too: its STB_GNU_UNIQUE symbols make glibc keep it,
    // so on Linux this is the pin's only witness -- elsewhere it is the fix.)
    std::stringstream maps;
    maps << std::ifstream("/proc/self/maps").rdbuf();
    EXPECT_NE(maps.str().find("libvoicevox_core"), std::string::npos) << round;
#endif
  }
  // ⚠️ Not on Windows, not yet: the pinned core is still mapped from the copy,
  // and a mapped DLL cannot be deleted. The next run's bundleAlone() clears it.
  std::error_code ignored;
  fs::remove_all(bundle.parent_path(), ignored);
}
