#include <PhAiProvider.hpp>
#include <PhAiServer.hpp>
#include <PhEngine.hpp>
#include <PhPluginServer.hpp>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <memory>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace {
// The built bundle, alone in a root of its own (loading a bundle discovers
// its siblings) and on: the plugin ships off, and turning it on through
// settings would write the person's settings file.
fs::path bundleAlone() {
  const fs::path built = PH_TEST_VOICEVOX_BUNDLE;
  const fs::path root = fs::temp_directory_path() / "ph-voicevox-reload";
  fs::remove_all(root);
  fs::create_directories(root / "VOICEVOX");
  // Not the dictionary (103 MB): the core stops for it once past the runtime.
  fs::copy(built / "bin", root / "VOICEVOX" / "bin",
           fs::copy_options::recursive);
  std::stringstream manifest;
  manifest << std::ifstream(built / "plugin.toml").rdbuf();
  std::string text = manifest.str();
  const std::string off = "default_enabled = false";
  if (const auto at = text.find(off); at != std::string::npos)
    text.replace(at, off.size(), "default_enabled = true");
  std::ofstream(root / "VOICEVOX" / "plugin.toml") << text;
  return root / "VOICEVOX";
}
} // namespace

// The core is a Rust library, and a Rust library mapped a second time after
// being unmapped crashes the process. The plugin pins it; this loads the
// built bundle, has the core run, unloads it and does it all again. Its own
// executable: one that compiles the plugin's sources in already has its types.
TEST(PhVoicevoxReload, UnloadingAndLoadingAgainRunsTheCoreBothTimes) {
  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhAiServer>())
    engine.registerSubsystem(std::make_unique<PhAiServer>());
  auto *ai = engine.getSubsystem<PhAiServer>();
  const fs::path bundle = bundleAlone();

  for (int round = 0; round < 2; ++round) {
    PhPluginServer plugins;
    ASSERT_TRUE(plugins.loadBundle(bundle.string())) << round;
    plugins.initializePlugins();
    PhAiProvider *core = ai->getProvider("voicevox-core");
    ASSERT_NE(core, nullptr) << round;
    // Into the core: it loads the runtime the bundle ships, and stops at the
    // dictionary this copy of the bundle lacks.
    PhAiSpeechRequest request;
    request.voice = "3";
    request.text = "こんにちは";
    const auto response = core->synthesize(request, {});
    EXPECT_FALSE(response.ok);
    EXPECT_NE(response.errorMessage.find("dictionary"), std::string::npos)
        << round << ": " << response.errorMessage;
    plugins.unloadPlugin("VOICEVOX");
    EXPECT_EQ(ai->getProvider("voicevox-core"), nullptr) << round;
#if defined(__linux__)
    // Whatever becomes of the plugin's module, the core stays. (With GCC the
    // module itself stays too: its STB_GNU_UNIQUE symbols make glibc keep it,
    // so on Linux this is the pin's only witness -- elsewhere it is the fix.)
    std::stringstream maps;
    maps << std::ifstream("/proc/self/maps").rdbuf();
    EXPECT_NE(maps.str().find("libvoicevox_core"), std::string::npos) << round;
#endif
  }
  fs::remove_all(bundle.parent_path());
}
