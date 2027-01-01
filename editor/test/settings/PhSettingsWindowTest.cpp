// The settings window's page: its pages and blocks, the search, and the two
// tabs of the plugins.

#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "settings/PhSettingsModel.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <ai/PhMcpSettings.hpp>
#include <asset/PhAssetServer.hpp>
#include <os/PhFilePath.hpp>
#include <scene/PhLaunchSettings.hpp>
#include <settings/PhSettingsServer.hpp>
#include <settings/PhViewportSettings.hpp>

#include <QGuiApplication>
#include <QJSValue>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <algorithm>
#include <filesystem>
#include <functional>
#include <memory>
#include <random>
#include <string>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

// As PhPluginModel, with two plugins and no release to ask.
class Plugins : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantList plugins READ plugins CONSTANT)
  Q_PROPERTY(QVariantList available READ available CONSTANT)
  Q_PROPERTY(bool reopenRequired MEMBER _no CONSTANT)
  Q_PROPERTY(bool restartRequired MEMBER _no CONSTANT)
  Q_PROPERTY(bool projectOpen MEMBER _yes CONSTANT)
  Q_PROPERTY(QString catalogState MEMBER state NOTIFY changed)
  Q_PROPERTY(QString catalogMessage MEMBER _none CONSTANT)
  Q_PROPERTY(bool catalogSameBuild MEMBER _yes CONSTANT)
  Q_PROPERTY(QString installing MEMBER _none CONSTANT)
  Q_PROPERTY(double installProgress MEMBER _progress CONSTANT)
  Q_PROPERTY(QString installMessage MEMBER _none CONSTANT)
  Q_PROPERTY(bool installFailed MEMBER _no CONSTANT)
public:
  QVariantList plugins() const { return {plugin("Lamps"), plugin("Bells")}; }
  QVariantList available() const {
    return {QVariantMap{{"id", "Horns"},
                        {"name", "Horns"},
                        {"version", "1.0.0"},
                        {"description", ""},
                        {"category", "Audio"},
                        {"size", 1048576},
                        {"installedVersion", ""}}};
  }
  Q_INVOKABLE void fetchAvailable() {
    ++fetched;
    state = "ready";
    emit changed();
  }
  QString state;
  int fetched = 0;

signals:
  void changed();

private:
  static QVariantMap plugin(const QString &id) {
    return {{"id", id},
            {"name", id},
            {"version", "1.0.0"},
            {"author", ""},
            {"description", ""},
            {"category", "Hardware"},
            {"state", "Active"},
            {"statusMessage", ""},
            {"enabled", true},
            {"neededBy", QStringList()},
            {"reopenRequired", false},
            {"restartRequired", false},
            {"keptOffHere", false},
            {"quarantined", false},
            {"icon", ""},
            {"bundleDir", ""},
            {"depends", QStringList()},
            {"licenses", QVariantList()},
            {"providedTypes", QStringList()},
            {"projectVersion", ""},
            {"versionFits", true}};
  }
  bool _no = false;
  bool _yes = true;
  QString _none;
  double _progress = -1.0;
};

// As the editor, without a plugin's widgets, and with somebody who chooses.
class Editor : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString dragKey MEMBER _key CONSTANT)
  Q_PROPERTY(QString activeDrag MEMBER _none CONSTANT)
public:
  Q_INVOKABLE QString widgetUrl(const QString &) const { return {}; }
  Q_INVOKABLE QString thumbnailForResource(const QString &, int) const {
    return {};
  }
  Q_INVOKABLE QString makeObjectDrag(const QString &, const QString &,
                                     const QString &, const QString &) const {
    return {};
  }
  Q_INVOKABLE QVariantMap openDialog(const QString &, const QString &,
                                     const QVariantMap &props) {
    offered.clear();
    for (const QVariant &each : props.value("candidates").toList())
      offered << each.toMap().value("name").toString();
    return chosen.isEmpty() ? QVariantMap() : QVariantMap{{"id", chosen}};
  }
  Q_INVOKABLE void showChoiceMenu(const QStringList &labels, int current,
                                  QJSValue done, QQuickItem *) {
    offered = labels;
    marked = current;
    done.call({QJSValue(static_cast<int>(labels.indexOf(chosen)))});
  }
  QString chosen;
  QStringList offered;
  int marked = -1;

private:
  QString _key = "application/x-phantom-dragitem";
  QString _none;
};

class PhSettingsWindowTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static fs::path _root;

  static void SetUpTestSuite() {
    // Never this machine's own settings.
    _root =
        fs::temp_directory_path() /
        ("ph_settings_window_test_" + std::to_string(std::random_device{}()));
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
    ASSERT_TRUE(theme.load("dark"));
    qmlRegisterSingletonType<QObject>(
        "Phantom", 1, 0, "Theme",
        [this](QQmlEngine *, QJSEngine *) -> QObject * {
          QQmlEngine::setObjectOwnership(&theme, QQmlEngine::CppOwnership);
          return &theme;
        });
    model = std::make_unique<PhSettingsModel>();
    PhIconProvider::install(&engine);
    QObject::connect(&engine, &QQmlEngine::warnings, &engine,
                     [this](const QList<QQmlError> &all) {
                       for (const QQmlError &one : all)
                         warnings << one.toString();
                     });
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("editor", &editor);
    engine.rootContext()->setContextProperty("settingsModel", model.get());
    engine.rootContext()->setContextProperty("pluginModel", &plugins);
    QQmlComponent component(&engine,
                            QUrl("qrc:/src/settings/SettingsWindow.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    page.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(page, nullptr) << component.errorString().toStdString();
    page->setParentItem(window.contentItem());
    page->setSize({960, 400});
    window.resize(960, 400);
    window.show();
    window.requestActivate();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    settle();
  }
  void TearDown() override {
    page.reset();
    EXPECT_TRUE(warnings.isEmpty()) << warnings.join('\n').toStdString();
  }

  void settle() {
    for (int i = 0; i < 4; ++i) {
      QCoreApplication::processEvents();
      window.grabWindow(); // lays the page out
    }
  }
  static QQuickItem *under(QQuickItem *item, const QString &name) {
    if (item->objectName() == name)
      return item;
    for (QQuickItem *child : item->childItems())
      if (QQuickItem *found = under(child, name))
        return found;
    return nullptr;
  }
  QQuickItem *box(const QString &name) const { return under(page.get(), name); }
  QQuickItem *inBlock(const QString &section, const QString &name) const {
    QQuickItem *block = box("block:" + section);
    return block ? under(block, name) : nullptr;
  }
  bool seen(const QString &name) const {
    const QQuickItem *item = box(name);
    return item && item->isVisible();
  }
  void click(QQuickItem *item) {
    ASSERT_NE(item, nullptr);
    const QPointF at =
        item->mapToScene({item->width() / 2, item->height() / 2});
    QTest::mouseClick(&window, Qt::LeftButton, {}, at.toPoint());
    settle();
  }
  void searchFor(const QString &text) {
    box("search")->setProperty("text", text);
    QTRY_COMPARE(model->query(), text);
    settle();
  }
  // How many rows of a section are drawn.
  int rows(const QString &section) const {
    const QQuickItem *block = box("block:" + section);
    return block ? block->property("rows").toList().size() : -1;
  }
  // How far down the view a block begins.
  double top(const QString &name) const {
    return box(name)->mapToItem(box("body"), {0, 0}).y();
  }

  PhTheme theme;
  Editor editor;
  Plugins plugins;
  QStringList warnings;
  std::unique_ptr<PhSettingsModel> model;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> page;
};

bool PhSettingsWindowTest::_engineReady = false;
fs::path PhSettingsWindowTest::_root;

} // namespace

TEST_F(PhSettingsWindowTest, APageStacksItsSections) {
  EXPECT_NE(box("block:EditorSettings"), nullptr);
  EXPECT_NE(box("block:LogSettings"), nullptr);
  EXPECT_EQ(box("block:ViewportSettings"), nullptr);

  click(box("page:Editing"));
  EXPECT_EQ(model->currentPage(), "Editing");
  EXPECT_EQ(box("block:EditorSettings"), nullptr);
  EXPECT_NE(box("block:ViewportSettings"), nullptr);
  EXPECT_NE(box("block:GraphSettings"), nullptr);
}

TEST_F(PhSettingsWindowTest, ABlockIsResetByItself) {
  auto *viewport = PhSettingsServer::section<PhViewportSettings>();
  ASSERT_NE(viewport, nullptr);
  const float usual = viewport->orbitSensitivity;
  model->setCurrentPage("Editing");
  model->commit("ViewportSettings", "orbitSensitivity", usual * 2);
  settle();
  model->showSection("ViewportSettings"); // the last of the page
  QTest::qWait(350);
  settle();
  click(inBlock("ViewportSettings", "reset"));
  EXPECT_FLOAT_EQ(viewport->orbitSensitivity, usual);
}

TEST_F(PhSettingsWindowTest, ASearchDrawsWhatItFinds) {
  EXPECT_TRUE(seen("searchIcon"));
  searchFor("orbit sensitivity");
  // Where the way out of the search is now.
  EXPECT_FALSE(seen("searchIcon"));
  EXPECT_EQ(rows("ViewportSettings"), 1);
  EXPECT_EQ(box("block:GraphSettings"), nullptr);
  // A part of the section, so there is no reset for all of it.
  EXPECT_FALSE(inBlock("ViewportSettings", "reset")->isVisible());

  searchFor("quetzalcoatl");
  EXPECT_TRUE(seen("nothingFound"));

  click(box("clearSearch"));
  EXPECT_EQ(model->query(), "");
  EXPECT_FALSE(seen("nothingFound"));
  EXPECT_NE(box("block:EditorSettings"), nullptr);
}

TEST_F(PhSettingsWindowTest, KeysFindAndLeaveTheSearch) {
  ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
  QTest::keyClick(&window, Qt::Key_F, Qt::ControlModifier);
  EXPECT_TRUE(box("search")->hasActiveFocus());
  for (const char key : {'o', 'r', 'b', 'i', 't'})
    QTest::keyClick(&window, key);
  QTRY_COMPARE(model->query(), QString("orbit"));
  QTest::keyClick(&window, Qt::Key_Escape);
  EXPECT_EQ(model->query(), "");
  EXPECT_EQ(box("search")->property("text").toString(), "");
}

// One with a page of its own is gone to rather than drawn among the results.
TEST_F(PhSettingsWindowTest, AResultWithItsOwnPageLeadsThere) {
  searchFor("plugins this project uses");
  ASSERT_NE(inBlock("PluginSettings", "open"), nullptr);
  EXPECT_EQ(box("installedTab"), nullptr);
  click(inBlock("PluginSettings", "open"));
  EXPECT_EQ(model->currentPage(), "Plugins");
  EXPECT_EQ(box("search")->property("text").toString(), "");
  EXPECT_NE(box("installedTab"), nullptr);
}

TEST_F(PhSettingsWindowTest, ASectionAskedForIsScrolledTo) {
  model->showSection("StatusBarSettings");
  QTest::qWait(350);
  settle();
  const double at = top("block:StatusBarSettings");
  EXPECT_GE(at, 0);
  EXPECT_LT(at, box("body")->height() / 2);
  EXPECT_LT(top("block:EditorSettings"), 0);
}

// A row that can only be typed into is no way to name an asset.
TEST_F(PhSettingsWindowTest, TheScenesAtLaunchAreChosen) {
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  for (const char *name : {"Main", "Spare"})
    ASSERT_TRUE(assets.createAsset(
        "GraphScene",
        PhFilePath::toUtf8(_root / "assets" / (std::string(name) + ".asset"))));
  auto *launch = PhSettingsServer::section<PhLaunchSettings>();
  ASSERT_NE(launch, nullptr);
  launch->scenes = {"assets://Gone.asset"};
  model->setCurrentPage("Project");
  settle();
  const auto add = [&](const char *scene) {
    editor.chosen = scene;
    click(inBlock("LaunchSettings", "addRow"));
  };

  add("assets://Spare.asset");
  EXPECT_EQ(editor.offered, QStringList({"Main", "Spare"}));
  EXPECT_EQ(launch->scenes, (std::vector<std::string>{"assets://Gone.asset",
                                                      "assets://Spare.asset"}));
  // Those that are in it already are not offered again, and leaving the dialog
  // adds nothing.
  add("");
  EXPECT_EQ(editor.offered, QStringList({"Main"}));
  EXPECT_EQ(launch->scenes.size(), 2u);

  // One that is gone says so, and stays until another is put in its place.
  QStringList names;
  QList<QQuickItem *> fields;
  const std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
    if (const QVariant name = item->property("valueName"); name.isValid()) {
      names << name.toString();
      fields << item;
    }
    for (QQuickItem *child : item->childItems())
      collect(child);
  };
  collect(box("block:LaunchSettings"));
  ASSERT_EQ(names, QStringList({"assets://Gone.asset (missing)", "Spare"}));
  editor.chosen = "assets://Main.asset";
  ASSERT_TRUE(QMetaObject::invokeMethod(fields[0], "openSearch"));
  settle();
  EXPECT_EQ(launch->scenes, (std::vector<std::string>{"assets://Main.asset",
                                                      "assets://Spare.asset"}));
  launch->scenes.clear();

  // Dropped from the asset browser, which has its file and not that path.
  const PhEditor &real = PhEditor::instance();
  const QString dragged =
      real.makeAssetDrag(QString::fromStdString(PhFilePath::toUtf8(
                             _root / "assets" / "Main.asset")),
                         "GraphScene");
  EXPECT_EQ(real.objectChoiceForDrop(dragged, {"assets://Main.asset"}),
            "assets://Main.asset");
  EXPECT_EQ(real.objectChoiceForDrop(dragged, {"assets://Spare.asset"}), "");
}

// What the dialog it is chosen in answers, where nothing is no choice.
TEST_F(PhSettingsWindowTest, ADialogForARowDoesNotOfferNothing) {
  const auto answer = [&](bool offersNone, const char *typed) {
    QQmlContext context(engine.rootContext());
    context.setContextProperty(
        "candidates",
        QVariantList{QVariantMap{{"id", "a"}, {"name", "Main"}},
                     QVariantMap{{"id", "b"}, {"name", "Spare"}}});
    context.setContextProperty("currentId", "");
    context.setContextProperty("offersNone", offersNone);
    QQmlComponent component(
        &engine, QUrl("qrc:/src/common/dialogs/ObjectSearchForm.qml"));
    const std::unique_ptr<QObject> form(component.create(&context));
    EXPECT_NE(form, nullptr) << component.errorString().toStdString();
    for (QObject *each : form->findChildren<QObject *>())
      if (each->property("placeholderText").toString() == "Search...")
        each->setProperty("text", typed);
    return form->property("result")
        .value<QJSValue>()
        .toVariant()
        .toMap()
        .value("id", "no answer")
        .toString();
  };
  EXPECT_EQ(answer(true, ""), "");
  EXPECT_EQ(answer(true, "spa"), "b");
  EXPECT_EQ(answer(false, ""), "a");
  EXPECT_EQ(answer(false, "spa"), "b");
  EXPECT_EQ(answer(false, "zzz"), "no answer");
}

TEST_F(PhSettingsWindowTest, TheToolsOfAServerAreChosen) {
  auto *mcp = PhSettingsServer::section<PhMcpSettings>();
  ASSERT_NE(mcp, nullptr);
  model->showSection("McpSettings");
  QTest::qWait(350);
  settle();
  editor.chosen = "object_get";
  click(inBlock("McpSettings", "addRow"));
  EXPECT_TRUE(editor.offered.contains("object_get"));
  EXPECT_EQ(mcp->tools, std::vector<std::string>{"object_get"});
  click(inBlock("McpSettings", "addRow"));
  EXPECT_FALSE(editor.offered.contains("object_get"));
  EXPECT_EQ(mcp->tools.size(), 1u);
  mcp->tools.clear();
}

// What TearDown looks at: no row of any section says it is drawn wrong.
TEST_F(PhSettingsWindowTest, EveryPageOfRowsIsDrawn) {
  int drawn = 0;
  for (const QVariant &each : model->pages()) {
    const QVariantMap one = each.toMap();
    const QVariantList sections = one.value("sections").toList();
    if (std::ranges::any_of(sections, [](const QVariant &section) {
          return !section.toMap().value("page").toString().isEmpty();
        }))
      continue;
    model->setCurrentPage(one.value("id").toString());
    settle();
    ++drawn;
  }
  EXPECT_GE(drawn, 5);
}

// The release is asked what it offers once somebody wants a plugin.
TEST_F(PhSettingsWindowTest, PluginsAreInTwoTabs) {
  click(box("page:Plugins"));
  EXPECT_FALSE(seen("settingsOf:Lamps")) << "it has nothing to set";
  EXPECT_NE(box("settingsOf:Lamps"), nullptr);
  EXPECT_EQ(plugins.fetched, 0);

  click(box("getTab"));
  EXPECT_EQ(plugins.fetched, 1);
  EXPECT_EQ(box("settingsOf:Lamps"), nullptr);
  click(box("installedTab"));
  click(box("getTab"));
  EXPECT_EQ(plugins.fetched, 1);
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

#include "PhSettingsWindowTest.moc"