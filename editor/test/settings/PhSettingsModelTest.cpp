#include "settings/PhSettingsModel.hpp"

#include "PhEditor.hpp"
#include "settings/PhEditorUiState.hpp"
#include "settings/PhTagColors.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <device/rfid/PhRfidSettings.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhRegistrationBlock.hpp>
#include <settings/PhGraphSettings.hpp>
#include <settings/PhSettingsMeta.hpp>
#include <settings/PhSettingsServer.hpp>
#include <settings/PhViewportSettings.hpp>

#include <QSignalSpy>
#include <QVariantList>
#include <QVariantMap>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

// What a plugin for lamps might have to set.
struct LampsSettings : PhSettings {
  float brightness = 1.0f;
};
struct LampColorsSettings : PhSettings {
  bool warm = false;
};

// What is chosen among what there is now.
struct PickedSettings : PhSettings {
  std::vector<std::string> doors;
  std::string door;
  std::string doorOptions() const {
    ++asked;
    return "a\tFront\nb\tBack";
  }
  static inline int asked = 0;
};

PH_REGISTRATION {
  PhType<PickedSettings>("PickedSettings")
      .module("Editor")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Devices")
      .property("doors", &PickedSettings::doors)
      .meta(PhMeta::OptionsMethod, "doorOptions")
      .property("door", &PickedSettings::door)
      .meta(PhMeta::OptionsMethod, "doorOptions")
      .method("doorOptions", &PickedSettings::doorOptions);
}

void declareLamps() {
  PhType<LampsSettings>("LampsSettings")
      .module("Lamps")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Hardware")
      .property("brightness", &LampsSettings::brightness);
  PhType<LampColorsSettings>("LampColorsSettings")
      .module("Lamps")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Hardware")
      .property("warm", &LampColorsSettings::warm);
}

const auto g_lamps = [] {
  PhRegistrationBlock::Scope scope("Lamps");
  return std::make_unique<PhRegistrationBlock>(&declareLamps);
}();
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

  static QVariantMap row(const PhSettingsModel &model, const QString &section,
                         const QString &name) {
    for (const QVariant &row : model.properties(section))
      if (row.toMap().value("name").toString() == name)
        return row.toMap();
    return {};
  }

  // The section as it is drawn now, or empty.
  static QVariantMap shown(const PhSettingsModel &model,
                           const QString &section) {
    for (const QVariant &page : model.shown())
      for (const QVariant &each : page.toMap().value("sections").toList())
        if (each.toMap().value("name").toString() == section)
          return each.toMap();
    return {};
  }

  static QVariantMap page(const PhSettingsModel &model, const QString &id) {
    for (const QVariant &page : model.pages())
      if (page.toMap().value("id").toString() == id)
        return page.toMap();
    return {};
  }

  static QStringList titles(const QVariant &list) {
    QStringList out;
    for (const QVariant &each : list.toList())
      out << each.toMap().value("title").toString();
    return out;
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
  EXPECT_FALSE(row(model, "GraphSettings", "wires").isEmpty());
  model.commit("GraphSettings", "wires", 1);
  EXPECT_EQ(graph->wires, PhGraphWires::Curved);
  EXPECT_NE(read(PhSettingsDomain::Editor).find("wires"), std::string::npos);
  model.resetSection("GraphSettings");
  EXPECT_EQ(graph->wires, PhGraphWires::Straight);
}

TEST_F(PhSettingsModelTest, AListSettingIsEditedRowByRowAndSaved) {
  const QString section = "RfidSettings";
  const QVariantMap table = row(model, section, "keys");
  EXPECT_FALSE(table.value("readonly").toBool());
  EXPECT_TRUE(table.value("resizable").toBool());

  model.appendListElement(section, "keys");
  ASSERT_EQ(keys->keys.size(), 1u);
  model.setListElementKey(section, "keys", 0, "door");
  model.setListElementValue(section, "keys", 0, QStringLiteral("A0A1A2A3A4A5"));
  ASSERT_EQ(keys->keys.count("door"), 1u);
  EXPECT_EQ(keys->keys.at("door"), "A0A1A2A3A4A5");
  // Saved as it is edited, as a scalar setting is.
  EXPECT_NE(read(PhSettingsDomain::Runtime).find("A0A1A2A3A4A5"),
            std::string::npos);

  model.removeListElementAt(section, "keys", 0);
  EXPECT_TRUE(keys->keys.empty());
  EXPECT_EQ(read(PhSettingsDomain::Runtime).find("A0A1A2A3A4A5"),
            std::string::npos);
}

// A list is chosen from what there is, as a single value is, and a chosen row
// comes with its value in it.
TEST_F(PhSettingsModelTest, AListIsChosenFromWhatThereIs) {
  const QVariantMap doors = row(model, "PickedSettings", "doors");
  EXPECT_EQ(doors.value("typeName").toString(), "list");
  EXPECT_EQ(doors.value("options").toStringList(), QStringList({"a", "b"}));
  EXPECT_EQ(doors.value("optionLabels").toStringList(),
            QStringList({"Front", "Back"}));
  EXPECT_EQ(model.property("PickedSettings", "door"),
            row(model, "PickedSettings", "door"));
  EXPECT_TRUE(model.property("PickedSettings", "gate").isEmpty());

  const auto *picked = PhSettingsServer::section<PickedSettings>();
  ASSERT_NE(picked, nullptr);
  model.appendListElement("PickedSettings", "doors", QStringLiteral("b"));
  model.appendListElement("PickedSettings", "doors");
  EXPECT_EQ(picked->doors, (std::vector<std::string>{"b", ""}));
  model.resetSection("PickedSettings");
}

// ⚠️ What can be chosen may be asked of a server: every provider would be, at
// the first letter typed.
TEST_F(PhSettingsModelTest, ASearchDoesNotAskWhatCanBeChosen) {
  PickedSettings::asked = 0;
  model.setQuery("doors");
  EXPECT_FALSE(shown(model, "PickedSettings").isEmpty());
  EXPECT_EQ(PickedSettings::asked, 0);
}

// A slider drag applies every step, and writes the file and refreshes the rows
// once, when it ends -- not once per pixel.
TEST_F(PhSettingsModelTest, AGestureIsSavedWhenItEnds) {
  QSignalSpy changed(&model, SIGNAL(sectionChanged(QString)));

  model.beginEdit();
  model.commit("ViewportSettings", "orbitSensitivity", 0.0321);
  EXPECT_FLOAT_EQ(viewport->orbitSensitivity, 0.0321f);
  EXPECT_EQ(changed.count(), 0);
  EXPECT_EQ(read(PhSettingsDomain::Editor).find("0.0321"), std::string::npos);

  model.endEdit();
  ASSERT_EQ(changed.count(), 1);
  EXPECT_EQ(changed[0][0].toString(), "ViewportSettings");
  EXPECT_NE(read(PhSettingsDomain::Editor).find("orbitSensitivity"),
            std::string::npos);
}

// By what they are about, not by whose they are; the plugins after the rest.
TEST_F(PhSettingsModelTest, SectionsAreGatheredIntoPages) {
  // After them those of the plugins that are here.
  EXPECT_EQ(titles(model.pages()).first(11),
            QStringList({"General", "Editing", "Project", "Rendering", "Audio",
                         "Output & Show", "Devices", "AI", "Export",
                         "Credentials", "Manage Plugins"}));
  EXPECT_EQ(model.currentPage(), "General");
  EXPECT_EQ(titles(page(model, "General").value("sections")),
            QStringList({"Appearance", "Launch", "Log", "Status Bar"}));
  EXPECT_EQ(titles(page(model, "Rendering").value("sections")),
            QStringList({"GPU", "Memory"}));
  // One that is kept here and is not for anybody to browse.
  for (const QVariant &page : model.pages())
    for (const QVariant &section : page.toMap().value("sections").toList())
      EXPECT_NE(section.toMap().value("name").toString(), "EditorUiState");
}

TEST_F(PhSettingsModelTest, ASectionAskedForIsGoneTo) {
  QSignalSpy asked(&model, SIGNAL(sectionAsked(QString)));
  model.setQuery("msaa");
  model.showSection("ShowGroupSettings");
  EXPECT_EQ(model.query(), "");
  EXPECT_EQ(model.currentPage(), "Output & Show");
  ASSERT_EQ(asked.count(), 1);
  EXPECT_EQ(asked[0][0].toString(), "ShowGroupSettings");
  EXPECT_FALSE(shown(model, "ShowGroupSettings").isEmpty());

  model.showSection("NoSuchSettings");
  EXPECT_EQ(model.currentPage(), "Output & Show");
  EXPECT_EQ(asked.count(), 1);
}

// By the name that is shown or the one in the file, by what it says it does,
// by what can be chosen, and by what it is under.
TEST_F(PhSettingsModelTest, ASearchFindsSettingsOnAllPages) {
  const auto rows = [&](const QString &query, const QString &section) {
    model.setQuery(query);
    return shown(model, section).value("rows").toStringList();
  };
  EXPECT_TRUE(
      rows("orbit sens", "ViewportSettings").contains("orbitSensitivity"));
  EXPECT_FALSE(rows("orbit sens", "ViewportSettings").contains("invertZoom"));
  EXPECT_TRUE(rows("ORBITSENSITIVITY", "ViewportSettings")
                  .contains("orbitSensitivity"));
  EXPECT_TRUE(rows("curved", "GraphSettings").contains("wires"));
  EXPECT_TRUE(rows("pin to pin", "GraphSettings").contains("wires"));
  // All of a section that is called so.
  EXPECT_EQ(rows("viewport", "ViewportSettings").size(),
            model.properties("ViewportSettings").size());
  // One with a page of its own, which counts as one.
  EXPECT_FALSE(rows("master gain", "AudioMixSettings").isEmpty());
  EXPECT_EQ(model.found().value("Audio").toInt(), 1);
  EXPECT_FALSE(model.found().contains("Credentials"));

  // Where a word begins, and not inside another ("compress").
  EXPECT_TRUE(rows("press", "GpuSettings").isEmpty());
  model.setQuery("quetzalcoatl");
  EXPECT_TRUE(model.shown().isEmpty());
  model.setQuery(" ");
  EXPECT_EQ(model.shown().size(), 1);
  EXPECT_FALSE(shown(model, "EditorSettings").contains("rows"));
}

// What somebody has entered may be a password: looking for it finds nothing.
TEST_F(PhSettingsModelTest, ASearchDoesNotLookAtWhatWasEntered) {
  keys->keys["zanzibar"] = "B0B1B2B3B4B5";
  for (const char *query : {"zanzibar", "B0B1B2B3B4B5"}) {
    model.setQuery(query);
    EXPECT_TRUE(model.shown().isEmpty()) << query;
  }
}

// A plugin's sections are on a page of its own, and the page about the same
// says so. They come and go with it, and what is drawn meanwhile stays.
TEST_F(PhSettingsModelTest, APluginHasAPageWhileItIsThere) {
  ASSERT_EQ(PhRegistrationBlock::run("Lamps"), "");
  model.showSection("PluginSettings");
  QSignalSpy drawn(&model, SIGNAL(shownChanged()));
  model.refresh();
  EXPECT_EQ(drawn.count(), 0);

  const QVariantMap lamps = page(model, "plugin:Lamps");
  EXPECT_EQ(lamps.value("plugin").toString(), "Lamps");
  EXPECT_TRUE(lamps.value("ofPlugins").toBool());
  // The one named after it needs no name of its own.
  EXPECT_EQ(titles(lamps.value("sections")),
            QStringList({"General", "Lamp Colors"}));
  EXPECT_TRUE(
      titles(page(model, "Devices").value("related")).contains("Lamps"));
  EXPECT_FALSE(titles(page(model, "AI").value("related")).contains("Lamps"));

  // Running on for now, and not the project's.
  model.setCurrentPage("plugin:Lamps");
  PhRegistrationBlock::setAside("Lamps", true);
  model.refresh();
  EXPECT_TRUE(page(model, "plugin:Lamps").isEmpty());
  EXPECT_EQ(model.currentPage(), "General");
  PhRegistrationBlock::setAside("Lamps", false);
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

TEST_F(PhSettingsModelTest, TheColorOfATagIsTheProjects) {
  PhTheme dark;
  PhTheme light;
  ASSERT_TRUE(dark.load("dark"));
  ASSERT_TRUE(light.load("light"));
  PhTagColors colors(dark);
  QSignalSpy changed(&colors, &PhTagColors::changed);
  EXPECT_TRUE(colors.all().isEmpty());

  // Whatever can be written in a tag.
  const QString tag = "R&B.boss = \"1\"";
  colors.set(tag, "red");
  colors.set("goal", "teal");
  EXPECT_EQ(changed.size(), 2);
  EXPECT_EQ(colors.all().value(tag).toString(), dark.color("tag.red").name());
  EXPECT_NE(colors.all().value(tag), PhTagColors(light).all().value(tag))
      << "a name: each theme has its own shade";
  colors.set("goal", "");
  EXPECT_EQ(colors.all().size(), 1);

  // Every one offered is in both themes, and the one it has is marked.
  for (const PhTheme *theme : {&dark, &light}) {
    const QVariantList choices = PhTagColors(*theme).choices(tag);
    ASSERT_EQ(choices.size(), 9);
    for (const QVariant &each : choices) {
      const QVariantMap choice = each.toMap();
      const QString name = choice.value("name").toString();
      EXPECT_EQ(choice.value("color").toString().isEmpty(), name.isEmpty())
          << name.toStdString();
      EXPECT_EQ(choice.value("isCurrent").toBool(), name == "red");
    }
  }

  // As another who opens the project finds it.
  auto &settings = PhEngine::instance().getSubsystem<PhSettingsServer>();
  auto *section = PhSettingsServer::section<PhTagSettings>();
  ASSERT_NE(section, nullptr);
  section->colors = {{"stale", "blue"}};
  changed.clear();
  settings.loadScope(PhSettingsScope::Project);
  EXPECT_GE(changed.size(), 1);
  EXPECT_EQ(colors.all().keys(), QStringList{tag});

  // Not a row of the settings window: it is given where the tag is.
  EXPECT_TRUE(shown(model, "TagSettings").isEmpty());
  colors.set(tag, "");
  EXPECT_TRUE(colors.all().isEmpty());
}

} // namespace
