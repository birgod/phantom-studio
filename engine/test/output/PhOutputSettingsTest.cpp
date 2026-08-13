#include "PhDisplay.hpp"
#include "PhEngine.hpp"
#include "PhNode2d.hpp"
#include "PhOutputServer.hpp"
#include "PhOutputSettings.hpp"
#include "PhScene2d.hpp"
#include "PhSceneServer.hpp"
#include "PhSettingsServer.hpp"
#include "PhTypeRegistry.hpp"
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>

// Outputs are defined by settings, not by whatever happened to be running when
// the editor last closed. These pin the two halves of that: the definition
// survives a save/load unchanged, and binding it to a live scene is late and
// repeatable -- an output whose scene is closed is waiting, not lost.
//
// A stub target keeps this headless: nothing here needs a screen, and the
// question is which outputs exist and with what parameters, not what they look
// like.
namespace {

// Records what it was created with, so a test can ask what the settings
// actually produced.
struct StubState {
  int openCount = 0;
  PhOutputTargetParams params;
};

StubState *gStub = nullptr;

class StubTarget : public PhOutputTarget {
public:
  explicit StubTarget(const PhOutputTargetParams &params) : _params(params) {}

  bool open() override {
    if (gStub) {
      gStub->openCount++;
      gStub->params = _params;
    }
    return true;
  }
  void close() override {}
  void present(PhLayerCompositor &, const std::vector<PhCompositeLayer> &)
      override {}
  std::string describe() const override { return "Stub"; }

private:
  PhOutputTargetParams _params;
};

class PhOutputSettingsTest : public ::testing::Test {
protected:
  static bool _engineReady;
  PhOutputServer *_outputs = nullptr;
  PhSceneServer *_scenes = nullptr;
  PhOutputSettings *_settings = nullptr;
  PhOutputBindings *_bindings = nullptr;
  StubState _stub;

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
    _outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>();
    _scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
    _settings = PhSettingsServer::section<PhOutputSettings>();
    _bindings = PhSettingsServer::section<PhOutputBindings>();
    ASSERT_NE(_outputs, nullptr);
    ASSERT_NE(_scenes, nullptr);
    ASSERT_NE(_settings, nullptr);
    ASSERT_NE(_bindings, nullptr);

    gStub = &_stub;
    _outputs->registerTargetType({"stub", "Stub Target", false},
                                 [](const PhOutputTargetParams &params) {
                                   return std::make_unique<StubTarget>(params);
                                 });
    _settings->outputs.clear();
    _bindings->bindings.clear();
    _outputs->clear();
  }

  void TearDown() override {
    if (!_engineReady)
      return;
    _outputs->clear();
    _settings->outputs.clear();
    _bindings->bindings.clear();
    _outputs->unregisterTargetType("stub");
    gStub = nullptr;
  }

  // A canvas-less 2D scene is enough: binding resolves an object id, it does
  // not render one.
  std::shared_ptr<PhScene2d> openScene(const std::string &assetPath,
                                       std::string &outObjectId) {
    auto scene = std::make_shared<PhScene2d>();
    auto *node = new PhNode2d("Canvas");
    scene->getRootNode()->addChild(node);
    outObjectId = node->getId();
    EXPECT_TRUE(_scenes->registerScene(assetPath, scene));
    return scene;
  }

  PhOutputConfig makeConfig(const std::string &name, const std::string &scene,
                            const std::string &objectId) {
    PhOutputConfig config;
    config.name = name;
    config.targetType = "stub";
    config.source.scene = scene;
    config.source.objectId = objectId;
    return config;
  }
};

bool PhOutputSettingsTest::_engineReady = false;

} // namespace

// The definition survives a round trip through TOML, nested value objects and
// all. Layout lives two levels down (config -> layout -> blend), which is
// exactly where a serializer that only handles flat scalars would quietly drop
// it.
TEST_F(PhOutputSettingsTest, ConfigSurvivesSaveAndLoad) {
  PhOutputConfig config = makeConfig("Projector L", "scenes/show.scene", "n1");
  config.targetName = "Wall";
  config.layout.cropW = 0.5f;
  config.layout.dstX = 0.25f;
  config.layout.blend.widthR = 0.2f;
  config.layout.blend.gammaR = 1.8f;
  _settings->outputs.push_back(config);

  const auto path = std::filesystem::temp_directory_path() /
                    "ph_output_settings_roundtrip.toml";
  ASSERT_TRUE(PhSettingsServer::section<PhOutputSettings>());
  auto *server = PhEngine::getInstance().getSubsystem<PhSettingsServer>();
  ASSERT_NE(server, nullptr);
  ASSERT_TRUE(server->saveFile(PhSettingsScope::Project,
                               PhSettingsDomain::Runtime, path.string()));

  _settings->outputs.clear();
  ASSERT_TRUE(server->loadFile(PhSettingsScope::Project,
                               PhSettingsDomain::Runtime, path.string()));

  ASSERT_EQ(_settings->outputs.size(), 1u);
  const PhOutputConfig &restored = _settings->outputs.front();
  EXPECT_EQ(restored.name, "Projector L");
  EXPECT_EQ(restored.targetType, "stub");
  EXPECT_EQ(restored.targetName, "Wall");
  EXPECT_EQ(restored.source.scene, "scenes/show.scene");
  EXPECT_EQ(restored.source.objectId, "n1");
  EXPECT_FLOAT_EQ(restored.layout.cropW, 0.5f);
  EXPECT_FLOAT_EQ(restored.layout.dstX, 0.25f);
  EXPECT_FLOAT_EQ(restored.layout.blend.widthR, 0.2f);
  EXPECT_FLOAT_EQ(restored.layout.blend.gammaR, 1.8f);
  // Untouched values come back as defaults rather than as zeroes.
  EXPECT_FLOAT_EQ(restored.layout.cropH, 1.0f);
  EXPECT_FLOAT_EQ(restored.layout.blend.gammaL, 2.2f);

  std::filesystem::remove(path);
}

// The machine-local half has to survive a restart too, or an output that was
// put on the second screen comes back on the primary one -- which is what
// "restored to the wrong display" looks like from the outside.
TEST_F(PhOutputSettingsTest, BindingSurvivesSaveAndLoad) {
  PhOutputBinding binding;
  binding.output = "Projector L";
  binding.display = 3;
  binding.fullscreen = true;
  binding.width = 1920;
  binding.height = 1080;
  binding.deviceId = "card0";
  _bindings->bindings.push_back(binding);

  const auto path =
      std::filesystem::temp_directory_path() / "ph_output_bindings.toml";
  auto *server = PhEngine::getInstance().getSubsystem<PhSettingsServer>();
  ASSERT_NE(server, nullptr);
  ASSERT_TRUE(server->saveFile(PhSettingsScope::User, PhSettingsDomain::Runtime,
                               path.string()));

  _bindings->bindings.clear();
  ASSERT_TRUE(server->loadFile(PhSettingsScope::User, PhSettingsDomain::Runtime,
                               path.string()));

  ASSERT_EQ(_bindings->bindings.size(), 1u);
  const PhOutputBinding &restored = _bindings->bindings.front();
  EXPECT_EQ(restored.output, "Projector L");
  EXPECT_EQ(restored.display, 3u) << "the display it was put on";
  EXPECT_TRUE(restored.fullscreen);
  EXPECT_EQ(restored.width, 1920);
  EXPECT_EQ(restored.height, 1080);
  EXPECT_EQ(restored.deviceId, "card0");

  std::filesystem::remove(path);
}

// A stored SDL_DisplayID is only valid for the run that wrote it. When the ids
// have been renumbered, the screen's name is what still identifies it, so an
// output put on a projector comes back on that projector rather than on the
// primary screen.
TEST_F(PhOutputSettingsTest, BindingFollowsTheDisplayNameWhenIdsChange) {
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  if (displays.empty())
    GTEST_SKIP() << "no displays to bind to";

  std::string objectId;
  auto scene = openScene("scenes/screens.scene", objectId);
  _settings->outputs.push_back(
      makeConfig("Main", "scenes/screens.scene", objectId));

  const PhDisplayInfo &target = displays.back();
  PhOutputBinding binding;
  binding.output = "Main";
  // The id a previous run wrote, which now belongs to nothing.
  binding.display = 9999;
  binding.displayName = target.name;
  _bindings->bindings.push_back(binding);

  _outputs->syncFromSettings();
  ASSERT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.params.display, target.id)
      << "a stale id must not silently mean the primary screen";

  _outputs->clear();
  _scenes->unregisterScene("scenes/screens.scene");
}

// The old persistence dropped an output whose scene was not open. Here the
// config is simply unbound, and binds when the scene arrives.
TEST_F(PhOutputSettingsTest, OutputBindsWhenItsSceneOpens) {
  _settings->outputs.push_back(
      makeConfig("Main", "scenes/later.scene", "canvas-1"));

  _outputs->syncFromSettings();
  EXPECT_EQ(_outputs->outputCount(), 0u) << "no scene yet, so nothing to bind";
  EXPECT_EQ(_settings->outputs.size(), 1u) << "but the definition stays";

  std::string objectId;
  auto scene = openScene("scenes/later.scene", objectId);
  _settings->outputs.front().source.objectId = objectId;

  _outputs->syncFromSettings();
  EXPECT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.openCount, 1);

  _outputs->clear();
  _scenes->unregisterScene("scenes/later.scene");
}

// Closing a scene unbinds its outputs; reopening rebinds them. The definition
// never moves.
TEST_F(PhOutputSettingsTest, ClosingSceneUnbindsButKeepsTheConfig) {
  std::string objectId;
  auto scene = openScene("scenes/show.scene", objectId);
  _settings->outputs.push_back(
      makeConfig("Main", "scenes/show.scene", objectId));

  _outputs->syncFromSettings();
  ASSERT_EQ(_outputs->outputCount(), 1u);

  _scenes->unregisterScene("scenes/show.scene");
  scene.reset();
  _outputs->syncFromSettings();
  EXPECT_EQ(_outputs->outputCount(), 0u);
  EXPECT_EQ(_settings->outputs.size(), 1u);

  std::string reopenedId;
  auto reopened = openScene("scenes/show.scene", reopenedId);
  _settings->outputs.front().source.objectId = reopenedId;
  _outputs->syncFromSettings();
  EXPECT_EQ(_outputs->outputCount(), 1u);

  _outputs->clear();
  _scenes->unregisterScene("scenes/show.scene");
}

// Syncing twice must not open a second target: the sync is what runs whenever
// anything changes, so it has to be idempotent.
TEST_F(PhOutputSettingsTest, RepeatedSyncKeepsOneOutput) {
  std::string objectId;
  auto scene = openScene("scenes/idem.scene", objectId);
  _settings->outputs.push_back(
      makeConfig("Main", "scenes/idem.scene", objectId));

  _outputs->syncFromSettings();
  _outputs->syncFromSettings();
  _outputs->syncFromSettings();
  EXPECT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.openCount, 1);

  _outputs->clear();
  _scenes->unregisterScene("scenes/idem.scene");
}

// The machine-specific half reaches the target, while the project-level half
// stays out of it. This is the split that lets the same project open on another
// computer without sending the show to the wrong screen.
TEST_F(PhOutputSettingsTest, BindingSuppliesTheMachineSpecificHalf) {
  std::string objectId;
  auto scene = openScene("scenes/bound.scene", objectId);
  PhOutputConfig config = makeConfig("Main", "scenes/bound.scene", objectId);
  config.targetName = "Program";
  _settings->outputs.push_back(config);

  PhOutputBinding binding;
  binding.output = "Main";
  binding.display = 3;
  binding.fullscreen = true;
  binding.width = 1920;
  binding.height = 1080;
  _bindings->bindings.push_back(binding);

  _outputs->syncFromSettings();
  ASSERT_EQ(_outputs->outputCount(), 1u);
  EXPECT_EQ(_stub.params.display, 3u);
  EXPECT_TRUE(_stub.params.fullscreen);
  EXPECT_EQ(_stub.params.width, 1920);
  EXPECT_EQ(_stub.params.height, 1080);
  // The target name is the project's answer, not the machine's.
  EXPECT_EQ(_stub.params.title, "Program");

  _outputs->clear();
  _scenes->unregisterScene("scenes/bound.scene");
}

// Two outputs naming the same target share one instance -- one stream, two
// layers -- instead of opening it twice.
TEST_F(PhOutputSettingsTest, OutputsNamingOneTargetShareIt) {
  std::string objectId;
  auto scene = openScene("scenes/shared.scene", objectId);

  for (const char *name : {"Left", "Right"}) {
    PhOutputConfig config = makeConfig(name, "scenes/shared.scene", objectId);
    config.targetName = "Program";
    _settings->outputs.push_back(config);
  }

  _outputs->syncFromSettings();
  EXPECT_EQ(_outputs->outputCount(), 2u);
  EXPECT_EQ(_stub.openCount, 1) << "one target, two layers";

  _outputs->clear();
  _scenes->unregisterScene("scenes/shared.scene");
}
