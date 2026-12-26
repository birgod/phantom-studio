#include "PhEditorExtensions.hpp"

#include "PhEditor.hpp"
#include "PhEditorPlugin.hpp"
#include "common/PhEngineBridge.hpp"
#include "settings/PhViewportSettings.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginManifest.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QUrl>
#include <filesystem>
#include <fstream>
#include <random>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);
} // namespace

// What a plugin adds to the editor: a C++ editor module of its own, QML from
// its bundle that looks like the editor (PhantomEditor) and reaches the engine
// the way an agent does (editor.engine).
namespace {

namespace fs = std::filesystem;

class PhEditorExtensionsTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static fs::path _root;

  static void SetUpTestSuite() {
    _root =
        fs::temp_directory_path() /
        ("ph_editor_extensions_test_" + std::to_string(std::random_device{}()));
    fs::remove_all(_root);
    fs::create_directories(_root / "user");
    fs::create_directories(_root / "assets");
    fs::create_directories(_root / "bundle" / "qml");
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

  static fs::path bundle() { return _root / "bundle"; }

  static void write(const fs::path &file, const std::string &text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file) << text;
  }

  static QVariantMap contribution(const PhEditorExtensions &extensions,
                                  const QString &kind) {
    for (const QVariant &each : extensions.contributions())
      if (each.toMap()["kind"] == kind)
        return each.toMap();
    return {};
  }
};

bool PhEditorExtensionsTest::_engineReady = false;
fs::path PhEditorExtensionsTest::_root;

TEST_F(PhEditorExtensionsTest, AModuleRunsWithTheEditorAndEndsBeforeItGoes) {
  auto &editor = PhEditor::instance();
  editor.setProperty("phTestEditorModule", QVariant());
  {
    PhEditorExtensions extensions;
    extensions.loadPlugin(editor, "Test", "Test", bundle().string(),
                          "api = \"" + std::to_string(PH_EDITOR_API_EPOCH) +
                              "\"\n[module]\n\"" +
                              PhPluginManifest::platformTag() + "\" = '" +
                              PH_TEST_EDITOR_MODULE + "'\n");
    const QVariantMap module = contribution(extensions, "module");
    EXPECT_EQ(module["error"].toString(), "");
    EXPECT_EQ(editor.property("phTestEditorModule").toString(), "initialized");
  }
  EXPECT_EQ(editor.property("phTestEditorModule").toString(), "finalized");
}

TEST_F(PhEditorExtensionsTest, AnotherEditorApiIsRefusedWithTheReason) {
  write(bundle() / "qml" / "Picker.qml", "import QtQuick\nItem {}\n");
  PhEditorExtensions extensions;
  extensions.loadPlugin(
      PhEditor::instance(), "Test", "Test", bundle().string(),
      "api = \"0\"\nwidgets = { picker = \"qml/Picker.qml\" }\n");
  EXPECT_TRUE(extensions.widgetUrl("picker").isEmpty());
  EXPECT_NE(contribution(extensions, "extensions")["error"].toString(), "");
}

TEST_F(PhEditorExtensionsTest, AWidgetIsTheBundlesFileAndAMissingOneSaysSo) {
  write(bundle() / "qml" / "Picker.qml", "import QtQuick\nItem {}\n");
  PhEditorExtensions extensions;
  extensions.loadPlugin(PhEditor::instance(), "Test", "Test", bundle().string(),
                        "api = \"" + std::to_string(PH_EDITOR_API_EPOCH) +
                            "\"\nwidgets = { picker = \"qml/Picker.qml\", gone "
                            "= \"qml/Gone.qml\" "
                            "}\n");
  EXPECT_EQ(extensions.widgetUrl("picker"),
            QUrl::fromLocalFile(QString::fromStdString(
                                    (bundle() / "qml" / "Picker.qml").string()))
                .toString());
  EXPECT_TRUE(extensions.widgetUrl("gone").isEmpty());
  int refused = 0;
  for (const QVariant &each : extensions.contributions())
    refused += each.toMap()["error"].toString().isEmpty() ? 0 : 1;
  EXPECT_EQ(refused, 1);
}

// Stands in for the main window: keeps what it is asked to realize.
class RecordingHost : public PhEditorHost {
public:
  QWidget *hostWindow() override { return nullptr; }
  void realizePanel(const PhPanelDescriptor &desc) override {
    panels.push_back(desc);
  }
  void realizeWorkbench(const PhWorkbenchDescriptor &desc) override {
    workbenches.push_back(desc);
  }
  void removePanel(const PhPanelDescriptor &desc) override {
    std::erase_if(panels, [&](const auto &each) { return each.id == desc.id; });
    moduleAsItWent =
        PhEditor::instance().property("phTestEditorModule").toString();
  }
  void removeWorkbench(const PhWorkbenchDescriptor &desc) override {
    std::erase_if(workbenches,
                  [&](const auto &each) { return each.id == desc.id; });
  }
  void revealAsset(const QString &) override {}
  void openAsset(const QString &) override {}
  void revealSceneNode(const QString &, const QString &) override {}
  QStringList panelIds() const {
    QStringList ids;
    for (const auto &panel : panels)
      ids << panel.id;
    return ids;
  }
  std::vector<PhPanelDescriptor> panels;
  std::vector<PhWorkbenchDescriptor> workbenches;
  // What the test module last said of itself when a panel was removed.
  QString moduleAsItWent;
};

// The table's views and the module's alike, and the module's while what they
// read is still there. Used again, the plugin gives them again.
TEST_F(PhEditorExtensionsTest, APluginsViewsGoWithItAndComeBack) {
  write(bundle() / "qml" / "Tool.qml", "import QtQuick\nItem {}\n");
  auto &editor = PhEditor::instance();
  RecordingHost host;
  editor.setHost(&host);
  editor.setProperty("phTestEditorModulePanel", true);
  {
    PhEditorExtensions extensions;
    const std::string table =
        "api = \"" + std::to_string(PH_EDITOR_API_EPOCH) +
        "\"\npanels = [{ id = \"tool\", qml = \"qml/Tool.qml\" }]\n"
        "workbenches = [{ id = \"bench\", qml = \"qml/Tool.qml\" }]\n"
        "[module]\n\"" +
        PhPluginManifest::platformTag() + "\" = '" + PH_TEST_EDITOR_MODULE +
        "'\n";
    const std::string other =
        "api = \"" + std::to_string(PH_EDITOR_API_EPOCH) +
        "\"\npanels = [{ id = \"tool\", qml = \"qml/Tool.qml\" }]\n";
    const QStringList all{"Other.tool", "Test.tool", "Test.module"};
    extensions.loadPlugin(editor, "Other", "Other", bundle().string(), other);
    extensions.loadPlugin(editor, "Test", "Test", bundle().string(), table);
    EXPECT_EQ(host.panelIds(), all);
    EXPECT_EQ(host.workbenches.size(), 1u);
    const auto given = extensions.contributions().size();

    // Set aside: off the window, and what is behind them stays.
    extensions.showViews(editor, "Test", false);
    EXPECT_EQ(host.panelIds(), QStringList{"Other.tool"});
    EXPECT_TRUE(host.workbenches.empty());
    EXPECT_EQ(editor.property("phTestEditorModule").toString(), "initialized");
    extensions.showViews(editor, "Test", true);
    extensions.showViews(editor, "Test", true);
    EXPECT_EQ(host.panelIds(), all);
    EXPECT_EQ(host.workbenches.size(), 1u);

    extensions.unloadPlugin(editor, "Test");
    EXPECT_EQ(host.panelIds(), QStringList{"Other.tool"});
    EXPECT_TRUE(host.workbenches.empty());
    EXPECT_EQ(host.moduleAsItWent, "initialized");
    EXPECT_EQ(editor.property("phTestEditorModule").toString(), "finalized");

    extensions.loadPlugin(editor, "Test", "Test", bundle().string(), table);
    EXPECT_EQ(host.panelIds(), all);
    EXPECT_EQ(host.workbenches.size(), 1u);
    EXPECT_EQ(extensions.contributions().size(), given);
  }
  editor.setProperty("phTestEditorModulePanel", QVariant());
  editor.setHost(nullptr);
}

TEST_F(PhEditorExtensionsTest, AWorkbenchIsTheBundlesQmlUnderThePluginsName) {
  write(bundle() / "qml" / "Survey.qml", "import QtQuick\nItem {}\n");
  auto &editor = PhEditor::instance();
  RecordingHost host;
  editor.setHost(&host);
  {
    PhEditorExtensions extensions;
    extensions.loadPlugin(
        editor, "Test", "Test", bundle().string(),
        "api = \"" + std::to_string(PH_EDITOR_API_EPOCH) +
            "\"\nworkbenches = [{ id = \"survey\", title = \"Survey\", qml = "
            "\"qml/Survey.qml\", icon = \"map\", needsProject = false }, "
            "{ id = \"gone\", qml = \"qml/Gone.qml\" }]\n");
    int refused = 0;
    for (const QVariant &each : extensions.contributions())
      refused += each.toMap()["error"].toString().isEmpty() ? 0 : 1;
    EXPECT_EQ(refused, 1);
  }
  editor.setHost(nullptr);

  ASSERT_EQ(host.workbenches.size(), 1u);
  const PhWorkbenchDescriptor &survey = host.workbenches.front();
  EXPECT_EQ(survey.id, "Test.survey");
  EXPECT_EQ(survey.title, "Survey");
  EXPECT_EQ(survey.icon, "map");
  EXPECT_FALSE(survey.needsProject);
  EXPECT_EQ(survey.qmlUrl,
            QUrl::fromLocalFile(QString::fromStdString(
                                    (bundle() / "qml" / "Survey.qml").string()))
                .toString());
}

TEST_F(PhEditorExtensionsTest,
       APluginsQmlLooksLikeTheEditorAndReachesTheEngine) {
  if (!_engineReady)
    GTEST_SKIP() << "engine init failed";
  auto *viewport = PhSettingsServer::section<PhViewportSettings>();
  ASSERT_NE(viewport, nullptr);
  viewport->invertZoom = false;

  write(bundle() / "qml" / "Panel.qml", R"(import QtQuick
import PhantomEditor
PhButton {
  text: "Invert"
  property var before: editor.engine.get({ settings: "ViewportSettings" }, "invertZoom")
  property bool written: editor.engine.set({ settings: "ViewportSettings" }, "invertZoom", true)
  property var after: editor.engine.get({ settings: "ViewportSettings" }, "invertZoom")
}
)");
  QQmlEngine qml;
  qml.rootContext()->setContextProperty("editor", &PhEditor::instance());
  qml.rootContext()->setContextProperty("theme", nullptr);
  QQmlComponent component(&qml,
                          QUrl::fromLocalFile(QString::fromStdString(
                              (bundle() / "qml" / "Panel.qml").string())));
  std::unique_ptr<QObject> panel(component.create());
  ASSERT_NE(panel, nullptr) << component.errorString().toStdString();
  EXPECT_EQ(panel->property("before").toBool(), false);
  EXPECT_TRUE(panel->property("written").toBool());
  EXPECT_EQ(panel->property("after").toBool(), true);
  EXPECT_TRUE(viewport->invertZoom) << "written through the settings server";
  viewport->invertZoom = false;
}

TEST_F(PhEditorExtensionsTest, AFailedCallIsUndefinedAndSaysWhy) {
  if (!_engineReady)
    GTEST_SKIP() << "engine init failed";
  PhEngineBridge bridge;
  EXPECT_FALSE(
      bridge.call(QVariantMap{{"subsystem", "NoSuchServer"}}, "anything")
          .isValid());
  EXPECT_FALSE(bridge.error().isEmpty());
  // An answer clears it.
  EXPECT_TRUE(
      bridge.call(QVariantMap{{"subsystem", "SceneServer"}}, "sceneInfos")
          .isValid());
  EXPECT_TRUE(bridge.error().isEmpty());
  // Remote callers cannot reach what the engine calls itself.
  EXPECT_FALSE(
      bridge.call(QVariantMap{{"subsystem", "SceneServer"}}, "finalize")
          .isValid());
}

TEST_F(PhEditorExtensionsTest, TheRevisionMovesWhenTheProjectChanges) {
  if (!_engineReady)
    GTEST_SKIP() << "engine init failed";
  PhEngineBridge bridge;
  const int before = bridge.revision();
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);
  ASSERT_TRUE(assets->createFolder(PhFilePath::toUtf8(_root / "assets"),
                                   "Made By A Panel"));
  // Told from the thread that changed it, read on the GUI thread's next turn;
  // several changes in one turn are one move.
  ASSERT_TRUE(assets->createFolder(PhFilePath::toUtf8(_root / "assets"),
                                   "Made By A Panel 2"));
  EXPECT_EQ(bridge.revision(), before);
  // Not processEvents(): on GLib's loop its first turn may end before it gets
  // to what was queued.
  QCoreApplication::sendPostedEvents();
  EXPECT_EQ(bridge.revision(), before + 1);
}

} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  PhEditor::configureQtQuickControlsStyle();
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
