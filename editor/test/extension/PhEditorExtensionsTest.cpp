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
    (PhEditor::attachEngine(&PhEngine::getInstance()), true);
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
    _engineReady = PhEngine::getInstance().initialize();
  }

  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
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
  auto &editor = PhEditor::getInstance();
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
      PhEditor::getInstance(), "Test", "Test", bundle().string(),
      "api = \"0\"\nwidgets = { picker = \"qml/Picker.qml\" }\n");
  EXPECT_TRUE(extensions.widgetUrl("picker").isEmpty());
  EXPECT_NE(contribution(extensions, "extensions")["error"].toString(), "");
}

TEST_F(PhEditorExtensionsTest, AWidgetIsTheBundlesFileAndAMissingOneSaysSo) {
  write(bundle() / "qml" / "Picker.qml", "import QtQuick\nItem {}\n");
  PhEditorExtensions extensions;
  extensions.loadPlugin(PhEditor::getInstance(), "Test", "Test",
                        bundle().string(),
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
  void realizePanel(const PhPanelDescriptor &) override {}
  void realizeWorkbench(const PhWorkbenchDescriptor &desc) override {
    workbenches.push_back(desc);
  }
  void revealAsset(const QString &) override {}
  void revealSceneNode(const QString &, const QString &) override {}
  std::vector<PhWorkbenchDescriptor> workbenches;
};

TEST_F(PhEditorExtensionsTest, AWorkbenchIsTheBundlesQmlUnderThePluginsName) {
  write(bundle() / "qml" / "Survey.qml", "import QtQuick\nItem {}\n");
  auto &editor = PhEditor::getInstance();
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
  qml.rootContext()->setContextProperty("editor", &PhEditor::getInstance());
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
      bridge.call(QVariantMap{{"subsystem", "SceneServer"}}, "getSceneInfos")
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
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);
  ASSERT_TRUE(assets->createFolder(PhFilePath::toUtf8(_root / "assets"),
                                   "Made By A Panel"));
  // Told from the thread that changed it, read on the GUI thread's next turn;
  // several changes in one turn are one move.
  ASSERT_TRUE(assets->createFolder(PhFilePath::toUtf8(_root / "assets"),
                                   "Made By A Panel 2"));
  EXPECT_EQ(bridge.revision(), before);
  QCoreApplication::processEvents();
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
