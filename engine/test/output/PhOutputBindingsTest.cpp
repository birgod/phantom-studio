#include "PhOutputBindings.hpp"
#include "PhEngine.hpp"
#include "PhSettingsServer.hpp"
#include <filesystem>
#include <gtest/gtest.h>

// The only thing settings still hold about an output: where it lands on this
// machine, and whether this machine is sending at all. What goes out and how it
// is arranged is the output scene, which is a project asset -- see
// PhOutputSceneTest.
namespace {

class PhOutputBindingsTest : public ::testing::Test {
protected:
  static bool _engineReady;
  PhOutputBindings *_bindings = nullptr;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed";
    _bindings = PhSettingsServer::section<PhOutputBindings>();
    ASSERT_NE(_bindings, nullptr);
    _bindings->bindings.clear();
    _bindings->outputEnabled = true;
  }

  void TearDown() override {
    if (!_engineReady)
      return;
    _bindings->bindings.clear();
    _bindings->outputEnabled = true;
  }
};

bool PhOutputBindingsTest::_engineReady = false;

} // namespace

// This has to survive a restart, or a screen that was put on the projector
// comes back on the desk monitor -- which is what "restored to the wrong
// display" looks like from the outside.
TEST_F(PhOutputBindingsTest, BindingSurvivesSaveAndLoad) {
  PhOutputBinding binding;
  // Keyed on the screen node's id, so renaming the screen does not move it.
  binding.output = "screen-node-1";
  binding.display = 3;
  binding.fullscreen = true;
  binding.width = 1920;
  binding.height = 1080;
  binding.deviceId = "card0";
  _bindings->bindings.push_back(binding);
  _bindings->outputEnabled = false;

  const auto path =
      std::filesystem::temp_directory_path() / "ph_output_bindings.toml";
  auto *server = PhEngine::getInstance().getSubsystem<PhSettingsServer>();
  ASSERT_NE(server, nullptr);
  ASSERT_TRUE(server->saveFile(PhSettingsScope::User, PhSettingsDomain::Runtime,
                               path.string()));

  _bindings->bindings.clear();
  _bindings->outputEnabled = true;
  ASSERT_TRUE(server->loadFile(PhSettingsScope::User, PhSettingsDomain::Runtime,
                               path.string()));

  ASSERT_EQ(_bindings->bindings.size(), 1u);
  const PhOutputBinding &restored = _bindings->bindings.front();
  EXPECT_EQ(restored.output, "screen-node-1");
  EXPECT_EQ(restored.display, 3u) << "the display it was put on";
  EXPECT_TRUE(restored.fullscreen);
  EXPECT_EQ(restored.width, 1920);
  EXPECT_EQ(restored.height, 1080);
  EXPECT_EQ(restored.deviceId, "card0");
  EXPECT_FALSE(_bindings->outputEnabled)
      << "an operator who turned output off does not want it back on at launch";

  std::filesystem::remove(path);
}

// A screen nobody has bound is a legitimate answer, not a missing entry:
// primary display, windowed.
TEST_F(PhOutputBindingsTest, AnUnboundScreenGetsTheDefaultPlacement) {
  const PhOutputBinding binding = _bindings->forOutput("screen-node-1");
  EXPECT_EQ(binding.output, "screen-node-1");
  EXPECT_EQ(binding.display, 0u);
  EXPECT_FALSE(binding.fullscreen);
}
