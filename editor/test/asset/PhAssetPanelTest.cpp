#include "PhEditor.hpp"
#include "asset/PhAssetBrowserModel.hpp"
#include "asset/PhAssetTreeModel.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>

#include <QDir>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlPropertyMap>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>
#include <memory>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

// The panel as the editor shows it, on a project of two folders.
class PhAssetPanelTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    ASSERT_TRUE(dir.isValid());
    const QString root = dir.filePath("project");
    for (const char *name : {"/Board", "/Show"})
      QDir().mkpath(root + name);
    model.setAssetServer(PhEngine::instance().findSubsystem<PhAssetServer>());
    model.setRootPath(root);

    ASSERT_TRUE(theme.load("dark"));
    // What the controls' style reads it as.
    qmlRegisterSingletonType<QObject>(
        "Phantom", 1, 0, "Theme",
        [this](QQmlEngine *, QJSEngine *) -> QObject * {
          QQmlEngine::setObjectOwnership(&theme, QQmlEngine::CppOwnership);
          return &theme;
        });
    state.insert("projectOpen", true);
    QQmlContext *context = engine.rootContext();
    context->setContextProperty("theme", &theme);
    context->setContextProperty("editorState", &state);
    context->setContextProperty("assetModel", &model);
    context->setContextProperty("assetTreeModel", &tree);
    QQmlComponent component(&engine, QUrl("qrc:/src/asset/AssetPanel.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    panel.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(panel, nullptr) << component.errorString().toStdString();
    panel->setParentItem(window.contentItem());
    panel->setSize({360, 400});
    window.resize(360, 400);
    window.show();
    window.requestActivate();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
  }

  // The field has the focus after a click on it at the panel's top.
  void clickSearch() {
    QTest::mouseClick(&window, Qt::LeftButton, {}, {100, 16});
  }
  void type(const QString &text) {
    for (const QChar c : text)
      QTest::keyClick(&window, c.toLatin1());
  }

  QTemporaryDir dir;
  PhTheme theme;
  PhAssetBrowserModel model;
  PhAssetTreeModel tree{&model};
  QQmlPropertyMap state;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> panel;
};

} // namespace

// The list is made anew once typing pauses. The list took the keyboard then,
// and what was typed next went nowhere.
TEST_F(PhAssetPanelTest, SearchingGoesOnAfterAPause) {
  for (const double zoom : {1.0, 0.0}) {
    model.setViewZoom(zoom);
    model.setSearchText("");
    clickSearch();
    type("sh");
    ASSERT_TRUE(QTest::qWaitFor([&] { return model.searchText() == "sh"; }));
    type("ow");
    EXPECT_TRUE(QTest::qWaitFor([&] { return model.searchText() == "show"; }))
        << "zoom " << zoom;
  }
}

// Asked for from the menu: the name's editor opens on the item alone, takes
// the keyboard and renames it.
TEST_F(PhAssetPanelTest, AnItemIsRenamedInPlace) {
  const QString root = model.currentPath();
  // The row after "..".
  emit model.renameRequested(1);
  ASSERT_TRUE(QTest::qWaitFor([&] {
    const QQuickItem *item = window.activeFocusItem();
    return item && item->property("text").toString() == "Board";
  }));
  type("Stage");
  QTest::keyClick(&window, Qt::Key_Return);
  EXPECT_TRUE(QTest::qWaitFor([&] { return model.hasPath(root + "/Stage"); }));
  EXPECT_FALSE(model.hasPath(root + "/Board"));

  model.setViewZoom(0.0);
  emit model.renameRequestedPath(root + "/Show");
  ASSERT_TRUE(QTest::qWaitFor([&] {
    const QQuickItem *item = window.activeFocusItem();
    return item && item->property("text").toString() == "Show";
  }));
  type("Act");
  QTest::keyClick(&window, Qt::Key_Return);
  EXPECT_TRUE(QTest::qWaitFor([&] { return model.hasPath(root + "/Act"); }));
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
