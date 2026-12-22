#include "settings/PhOutputBindingModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <os/PhFilePath.hpp>
#include <output/PhOutputBindings.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QVariantList>
#include <QVariantMap>
#include <filesystem>
#include <random>
#include <string>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);
} // namespace

// The Output settings page shows **every output device the project defines**,
// not the rows that happen to have been saved. That distinction is the whole
// reason it is a page and not a property grid: a device nobody has said
// anything about is the interesting one, and there is no row in
// PhOutputBindings::bindings to render for it.
//
// How a device presents is not here -- that belongs to the show and lives on
// the device asset (see PhWindowOutputResourceTest). What this page edits is
// the one thing true of this computer alone: which piece of hardware fills a
// role.
namespace {

namespace fs = std::filesystem;

class PhOutputBindingModelTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static fs::path _root;

  PhAssetServer *_assets = nullptr;
  PhOutputBindings *_bindings = nullptr;

  static void SetUpTestSuite() {
    // A directory of this process's own. Tests run as parallel processes and
    // each sets the suite up for itself: under one name they shared, one
    // emptied the directory another was in the middle of using.
    _root =
        fs::temp_directory_path() / ("ph_output_binding_model_test_" +
                                     std::to_string(std::random_device{}()));
    fs::remove_all(_root);
    fs::create_directories(_root / "assets");
    // Before initialize(): the settings server reads the User scope as it comes
    // up, and every edit here writes it back. Pointed at a temp directory so a
    // test run never touches the machine's real bindings.
    PhFilePath::setUserRoot(_root / "user");
    fs::create_directories(_root / "user");
    PhFilePath::setProjectRoot(_root);
    PhFilePath::setAssetsRoot(PhFilePath::toUtf8(_root / "assets"));
    _engineReady = PhEngine::instance().initialize();
  }

  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
    fs::remove_all(_root);
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed";
    _assets = PhEngine::instance().findSubsystem<PhAssetServer>();
    _bindings = PhSettingsServer::section<PhOutputBindings>();
    ASSERT_NE(_assets, nullptr);
    ASSERT_NE(_bindings, nullptr);
    _bindings->bindings.clear();
    _bindings->outputEnabled = true;
  }

  void TearDown() override {
    if (!_engineReady)
      return;
    _bindings->bindings.clear();
    // The next test makes devices of the same names.
    _assets->unloadProjectAssets();
    fs::remove_all(_root / "assets");
    fs::create_directories(_root / "assets");
  }

  // A device asset, the way the asset browser's New menu makes one.
  std::string addDevice(const std::string &typeName, const std::string &name) {
    const fs::path path = _root / "assets" / (name + ".asset");
    EXPECT_TRUE(_assets->createAsset(typeName, PhFilePath::toUtf8(path)));
    const PhAsset *asset = _assets->findByPath(PhFilePath::toUtf8(path));
    return asset ? asset->id : std::string();
  }

  QVariantMap deviceRow(const PhOutputBindingModel &model,
                        const std::string &id) {
    for (const QVariant &entry : model.devices()) {
      const QVariantMap row = entry.toMap();
      if (row.value("id").toString().toStdString() == id)
        return row;
    }
    return {};
  }
};

bool PhOutputBindingModelTest::_engineReady = false;
fs::path PhOutputBindingModelTest::_root;

} // namespace

// The premise. Nothing enumerates device kinds by hand: an asset whose type
// derives from PhOutputResource is a device, so a plugin's kind appears here
// the day it is loaded.
TEST_F(PhOutputBindingModelTest, EveryOutputDeviceInTheProjectGetsARow) {
  const std::string id = addDevice("WindowOutputResource", "Projector L");
  ASSERT_FALSE(id.empty());

  PhOutputBindingModel model;
  const QVariantMap row = deviceRow(model, id);
  ASSERT_FALSE(row.isEmpty()) << "the device is not on the page";
  EXPECT_EQ(row.value("name").toString(), QStringLiteral("Projector L"));
  EXPECT_EQ(row.value("typeName").toString(),
            QStringLiteral("WindowOutputResource"));
}

// The row a property grid could never show: no binding has been saved, so
// there is nothing in the list -- and this is precisely the device someone
// needs to find.
TEST_F(PhOutputBindingModelTest, ADeviceNobodyHasPatchedStillGetsARow) {
  const std::string id = addDevice("WindowOutputResource", "Uncast");
  PhOutputBindingModel model;

  ASSERT_TRUE(_bindings->bindings.empty());
  const QVariantMap row = deviceRow(model, id);
  ASSERT_FALSE(row.isEmpty());
  EXPECT_FALSE(row.value("patched").toBool());
}

// Patching a device to a piece of hardware writes this machine's row, keyed on
// the asset so one device says nothing about another.
TEST_F(PhOutputBindingModelTest, PatchingADeviceWritesThisMachinesRow) {
  const std::string left = addDevice("WindowOutputResource", "Left");
  const std::string right = addDevice("WindowOutputResource", "Right");
  PhOutputBindingModel model;

  model.setDeviceId(QString::fromStdString(left), QStringLiteral("card0"));

  EXPECT_EQ(deviceRow(model, left).value("deviceId").toString(),
            QStringLiteral("card0"));
  EXPECT_TRUE(deviceRow(model, left).value("patched").toBool());
  EXPECT_FALSE(deviceRow(model, right).value("patched").toBool());
}

// Reset is how a machine forgets what it was told, rather than being told
// something else.
TEST_F(PhOutputBindingModelTest, ResettingADeviceForgetsThisMachinesAnswer) {
  const std::string id = addDevice("WindowOutputResource", "Projector L");
  PhOutputBindingModel model;

  model.setDeviceId(QString::fromStdString(id), QStringLiteral("card0"));
  ASSERT_TRUE(deviceRow(model, id).value("patched").toBool());

  model.clearBinding(QString::fromStdString(id));
  EXPECT_FALSE(deviceRow(model, id).value("patched").toBool());
  EXPECT_TRUE(_bindings->bindings.empty());
}

// Which controls a row shows comes from the device itself, not from a list of
// type names the editor would have to keep in step with every plugin. A device
// that takes over a screen shows where it lands; one that addresses hardware
// gets the field that patches it.
TEST_F(PhOutputBindingModelTest, ADeviceSaysWhetherItTakesOverAScreen) {
  const std::string id = addDevice("WindowOutputResource", "Projector L");
  PhOutputBindingModel model;
  EXPECT_TRUE(deviceRow(model, id).value("occupiesDisplay").toBool());
}

// The master switch belongs on the page beside the rows it silences, and it is
// this machine's answer like everything else here.
TEST_F(PhOutputBindingModelTest, TheMasterSwitchIsReadAndWrittenHere) {
  PhOutputBindingModel model;
  ASSERT_TRUE(model.outputEnabled());

  model.setOutputEnabled(false);
  EXPECT_FALSE(model.outputEnabled());
  EXPECT_FALSE(_bindings->outputEnabled);

  model.setOutputEnabled(true);
  EXPECT_TRUE(_bindings->outputEnabled);
}
