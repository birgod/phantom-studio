#include "PhEditor.hpp"
#include "asset/PhAssetBrowserModel.hpp"
#include "asset/PhAssetTreeModel.hpp"
#include "common/PhIconProvider.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetServer.hpp>

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlPropertyMap>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <fstream>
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
    engine.addImageProvider("phicon", new PhIconProvider);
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

  QQuickItem *item(const char *name) {
    return panel->findChild<QQuickItem *>(name);
  }
  // The licences on the pictures, of those that have one.
  QStringList badges() {
    QStringList seen;
    QList<QQuickItem *> items{panel.get()};
    while (!items.isEmpty()) {
      const QQuickItem *each = items.takeFirst();
      items << each->childItems();
      if (each->objectName() == "licenseBadge" && each->isVisible())
        seen << each->property("license").toString();
    }
    seen.sort();
    return seen;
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

// What is made is named right away, also after another was clicked: the grid
// has the keyboard then.
TEST_F(PhAssetPanelTest, WhatIsNewIsNamedAtOnce) {
  const QString root = model.currentPath();
  const auto editing = [&](const QString &name) {
    // For good, and not for a moment.
    QTest::qWait(100);
    const QQuickItem *item = window.activeFocusItem();
    return item && item->property("cursorPosition").isValid() &&
           item->property("text").toString() == name;
  };
  const auto click = [&](const QString &name) {
    QList<QQuickItem *> items{panel.get()};
    while (!items.isEmpty()) {
      QQuickItem *each = items.takeFirst();
      items << each->childItems();
      if (each->isVisible() && each->property("text").toString() == name) {
        QTest::mouseClick(
            &window, Qt::LeftButton, {},
            each->mapToScene({each->width() / 2, each->height() / 2})
                .toPoint());
        return true;
      }
    }
    return false;
  };
  // By name: a pointer to the signal needs the class's meta object, which the
  // editor's library does not export on Windows.
  const QSignalSpy created(&model, SIGNAL(createdItem(QString, int)));
  ASSERT_TRUE(created.isValid());
  const auto made = [&] {
    return created.isEmpty() ? QString() : created.last()[0].toString();
  };
  const auto make = [&](bool isFolder) {
    if (isFolder)
      model.createFolderInteractive(root);
    else
      model.createAssetInteractive("GraphResource", root);
    // As once the project's folder is seen to have changed.
    model.refresh();
  };
  for (const double zoom : {1.0, 0.0}) {
    SCOPED_TRACE(zoom);
    model.setViewZoom(zoom);
    QTest::qWait(50);
    // The tree is closed until something in it is shown.
    if (zoom > 0.5)
      ASSERT_TRUE(click("Show"));
    make(true);
    EXPECT_TRUE(editing("New Folder"));
    const QString named = zoom > 0.5 ? "Act" : "Bar";
    type(named);
    QTest::keyClick(&window, Qt::Key_Return);
    EXPECT_TRUE(
        QTest::qWaitFor([&] { return model.hasPath(root + "/" + named); }));
    ASSERT_TRUE(click("Show"));
    make(false);
    EXPECT_TRUE(editing(QFileInfo(made()).completeBaseName()));
    type("x");
    QTest::keyClick(&window, Qt::Key_Escape);
    QTest::qWait(100);
    EXPECT_TRUE(model.hasPath(made())) << "Escape leaves the name";
  }
}

// A narrow one, as on a screen that is enlarged, ends where the panel does.
TEST_F(PhAssetPanelTest, ANarrowPanelShowsAllOfItself) {
  const auto *slider = item("zoom");
  ASSERT_NE(slider, nullptr);
  EXPECT_DOUBLE_EQ(slider->width(), 120.0);
  panel->setWidth(230);
  window.grabWindow();
  EXPECT_LT(slider->width(), 120.0);
  EXPECT_GE(slider->width(), 40.0);
  for (const QQuickItem *each = slider->parentItem(); each != panel.get();
       each = each->parentItem())
    EXPECT_LE(each->mapToItem(panel.get(), {each->width(), 0}).x(), 230.0);
}
// What is from an asset site has its licence on its picture, and the selected
// one the way back to its page.
TEST_F(PhAssetPanelTest, WhereAnAssetIsFromIsShown) {
  const QString root = model.currentPath();
  const auto put = [&](const char *name, const PhAssetOrigin &origin) {
    std::ofstream((root + "/" + name + ".png").toStdString()) << "x";
    PhAsset asset;
    asset.id = PhAsset::generateId();
    asset.typeName = "ImageTextureResource";
    asset.source = (root + "/" + name + ".png").toStdString();
    asset.originalName = name;
    asset.origin = origin;
    const QString path = root + "/" + name + ".asset";
    EXPECT_TRUE(asset.save(path.toStdString()));
    return path;
  };
  const QString chair = put("Chair", {.provider = "Site",
                                      .url = "https://example.com/chair",
                                      .authors = {"Ann"},
                                      .license = "CC-BY-NC-SA-4.0",
                                      .isNonCommercial = true});
  const QString sky = put("Sky", {.provider = "Site", .license = "CC0-1.0"});
  const QString own = put("Own", {});
  model.refresh();

  for (const double zoom : {1.0, 0.13}) {
    model.setViewZoom(zoom);
    ASSERT_TRUE(QTest::qWaitFor([&] {
      return badges() == QStringList({"CC BY-NC-SA", "CC0"});
    })) << badges().join(", ").toStdString()
        << " at " << zoom;
    model.previewSelectPath(chair);
    window.grabWindow();
    EXPECT_TRUE(item("originPage")->isVisible());
    EXPECT_EQ(item("originPage")->property("text"), "View on Site");
    EXPECT_EQ(item("originPage")->property("url"), "https://example.com/chair");
    EXPECT_EQ(item("originLicense")->property("text"),
              "CC-BY-NC-SA-4.0, by Ann");
    if (const QString file =
            qEnvironmentVariable(zoom == 1.0 ? "PH_ASSET_PANEL_IMAGE"
                                             : "PH_ASSET_PANEL_IMAGE_SMALL");
        !file.isEmpty()) {
      QTest::qWait(200); // the icons are read beside
      EXPECT_TRUE(window.grabWindow().save(file));
    }
  }
  // Nothing to open.
  model.previewSelectPath(sky);
  EXPECT_TRUE(item("originLicense")->isVisible());
  EXPECT_EQ(item("originLicense")->property("text"), "CC0-1.0");
  EXPECT_FALSE(item("originPage")->isVisible());
  model.previewSelectPath(own);
  EXPECT_FALSE(item("originLicense")->isVisible());
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
