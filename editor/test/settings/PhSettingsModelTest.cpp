#include "settings/PhSettingsModel.hpp"

#include "PhEditor.hpp"
#include "settings/PhEditorUiState.hpp"
#include <PhEngine.hpp>
#include <device/rfid/PhRfidSettings.hpp>
#include <os/PhFilePath.hpp>
#include <settings/PhGraphSettings.hpp>
#include <settings/PhSettingsServer.hpp>
#include <settings/PhViewportSettings.hpp>

#include <QVariantList>
#include <QVariantMap>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);
} // namespace

// The settings window draws the same rows as the property panel and has to
// commit them the same way. It used to hand the rows nothing but a scalar
// commit, so every list setting -- the MCP tool list, the RFID chip ports, the
// RFID keys -- showed with no way to add, change or remove a row.
namespace {

namespace fs = std::filesystem;

class PhSettingsModelTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static fs::path _root;

  static void SetUpTestSuite() {
    // Before initialize(): the settings server reads the User scope as it comes
    // up, and every edit here writes it back -- never to this machine's own.
    _root =
        fs::temp_directory_path() /
        ("ph_settings_model_test_" + std::to_string(std::random_device{}()));
    fs::remove_all(_root);
    fs::create_directories(_root / "user");
    fs::create_directories(_root / "assets");
    PhFilePath::setUserRoot(_root / "user");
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
    keys = PhSettingsServer::section<PhRfidSettings>();
    viewport = PhSettingsServer::section<PhViewportSettings>();
    ASSERT_NE(keys, nullptr);
    ASSERT_NE(viewport, nullptr);
    keys->keys.clear();
  }

  // The User scope's file for a domain, wherever this run keeps it.
  static std::string read(PhSettingsDomain domain) {
    std::ifstream in(PhFilePath::fromUtf8(
        PhSettingsServer::standardPath(PhSettingsScope::User, domain)));
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
  }

  static QVariantMap row(const PhSettingsModel &model, const QString &name) {
    for (const QVariant &row : model.properties())
      if (row.toMap().value("name").toString() == name)
        return row.toMap();
    return {};
  }

  PhSettingsModel model;
  PhRfidSettings *keys = nullptr;
  PhViewportSettings *viewport = nullptr;
};

bool PhSettingsModelTest::_engineReady = false;
fs::path PhSettingsModelTest::_root;

TEST_F(PhSettingsModelTest, AChoiceIsMadeByItsRowAndSaved) {
  auto *graph = PhSettingsServer::section<PhGraphSettings>();
  ASSERT_NE(graph, nullptr);
  model.setCurrentSection("GraphSettings");
  EXPECT_FALSE(row(model, "wires").isEmpty());
  model.commit("wires", 1);
  EXPECT_EQ(graph->wires, PhGraphWires::Curved);
  EXPECT_NE(read(PhSettingsDomain::Editor).find("wires"), std::string::npos);
  model.resetCurrentSection();
  EXPECT_EQ(graph->wires, PhGraphWires::Straight);
}

TEST_F(PhSettingsModelTest, AListSettingIsEditedRowByRowAndSaved) {
  model.setCurrentSection("RfidSettings");
  const QVariantMap table = row(model, "keys");
  EXPECT_FALSE(table.value("readonly").toBool());
  EXPECT_TRUE(table.value("resizable").toBool());

  model.appendListElement("keys");
  ASSERT_EQ(keys->keys.size(), 1u);
  model.setListElementKey("keys", 0, "door");
  model.setListElementValue("keys", 0, QStringLiteral("A0A1A2A3A4A5"));
  ASSERT_EQ(keys->keys.count("door"), 1u);
  EXPECT_EQ(keys->keys.at("door"), "A0A1A2A3A4A5");
  // Saved as it is edited, as a scalar setting is.
  EXPECT_NE(read(PhSettingsDomain::Runtime).find("A0A1A2A3A4A5"),
            std::string::npos);

  model.removeListElementAt("keys", 0);
  EXPECT_TRUE(keys->keys.empty());
  EXPECT_EQ(read(PhSettingsDomain::Runtime).find("A0A1A2A3A4A5"),
            std::string::npos);
}

// A slider drag applies every step, and writes the file and refreshes the rows
// once, when it ends -- not once per pixel.
TEST_F(PhSettingsModelTest, AGestureIsSavedWhenItEnds) {
  model.setCurrentSection("ViewportSettings");
  const qulonglong before = model.revision();

  model.beginEdit();
  model.commit("orbitSensitivity", 0.0321);
  EXPECT_FLOAT_EQ(viewport->orbitSensitivity, 0.0321f);
  EXPECT_EQ(model.revision(), before);
  EXPECT_EQ(read(PhSettingsDomain::Editor).find("0.0321"), std::string::npos);

  model.endEdit();
  EXPECT_EQ(model.revision(), before + 1);
  EXPECT_NE(read(PhSettingsDomain::Editor).find("orbitSensitivity"),
            std::string::npos);
}

// The dragged label column is this user's, kept with the rest of the editor's
// own state rather than in any project.
TEST_F(PhSettingsModelTest, TheChosenLabelWidthIsKept) {
  const double before = model.labelRatio();
  model.setLabelRatio(0.3);
  ASSERT_NE(phUiState(), nullptr);
  EXPECT_DOUBLE_EQ(phUiState()->settingsLabelRatio, 0.3);
  EXPECT_DOUBLE_EQ(PhSettingsModel().labelRatio(), 0.3);
  model.setLabelRatio(before);
}

} // namespace
