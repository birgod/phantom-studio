#include "output/PhOutputBindings.hpp"

#include "PhEngine.hpp"
#include "settings/PhSettingsServer.hpp"

#include <filesystem>

#include <gtest/gtest.h>

// The only thing settings still hold about an output: which piece of hardware
// fills its role on this machine, and whether this machine is sending at all.
// How a device presents -- which screen, fullscreen, how large -- belongs to
// the show and lives on its PhOutputResource, and what goes out through it
// belongs to the output scene. See PhOutputSceneTest.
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

// This has to survive a restart, or a machine forgets which of its two capture
// cards the show was patched to.
TEST_F(PhOutputBindingsTest, BindingSurvivesSaveAndLoad) {
  PhOutputBinding binding;
  // Keyed on the device asset's id, so renaming the device does not move it.
  binding.target = "output-device-1";
  binding.deviceId = "card0";
  _bindings->bindings.push_back(binding);
  _bindings->outputEnabled = false;

  const auto path =
      std::filesystem::temp_directory_path() / "ph_output_bindings.toml";
  auto *server = PhEngine::getInstance().findSubsystem<PhSettingsServer>();
  ASSERT_NE(server, nullptr);
  ASSERT_TRUE(server->saveFile(PhSettingsScope::User, PhSettingsDomain::Runtime,
                               path.string()));

  _bindings->bindings.clear();
  _bindings->outputEnabled = true;
  ASSERT_TRUE(server->loadFile(PhSettingsScope::User, PhSettingsDomain::Runtime,
                               path.string()));

  ASSERT_EQ(_bindings->bindings.size(), 1u);
  const PhOutputBinding &restored = _bindings->bindings.front();
  EXPECT_EQ(restored.target, "output-device-1");
  EXPECT_EQ(restored.deviceId, "card0") << "the card it was patched to";
  EXPECT_FALSE(_bindings->outputEnabled)
      << "an operator who turned output off does not want it back on at launch";

  std::filesystem::remove(path);
}

// A device nobody has patched is a legitimate answer, not a missing entry:
// whichever piece of hardware the target finds first.
TEST_F(PhOutputBindingsTest, AnUnboundDeviceGetsTheDefaultHardware) {
  const PhOutputBinding binding = _bindings->forTarget("output-device-1");
  EXPECT_EQ(binding.target, "output-device-1");
  EXPECT_TRUE(binding.deviceId.empty());
  EXPECT_TRUE(_bindings->bindings.empty())
      << "reading must not record an answer nobody gave";
}

// Writing is a separate act from reading, and forgetting takes the row away
// rather than leaving a blank one behind.
TEST_F(PhOutputBindingsTest, ARecordIsMadeOnDemandAndCanBeForgotten) {
  _bindings->recordFor("output-device-1").deviceId = "card0";
  ASSERT_EQ(_bindings->bindings.size(), 1u);
  EXPECT_EQ(_bindings->forTarget("output-device-1").deviceId, "card0");

  // Idempotent: asking again edits the row that is there.
  _bindings->recordFor("output-device-1").deviceId = "card1";
  EXPECT_EQ(_bindings->bindings.size(), 1u);

  _bindings->forget("output-device-1");
  EXPECT_TRUE(_bindings->bindings.empty());
}
