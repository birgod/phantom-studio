// The Cue Grid panel on an asset: chosen, edited and played with the mouse and
// the keys, and undone.

#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "cuegrid/PhCueGridModel.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <command/PhCommandServer.hpp>
#include <resource/control/PhCueGridResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhAudioPlayerLayerComponent.hpp>
#include <scene/composite/components/PhSwitcherLayerComponent.hpp>

#include <QGuiApplication>
#include <QMouseEvent>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <memory>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

// What the panel asks the editor for, with one thing that can be dragged.
class Host : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString dragKey READ dragKey CONSTANT)
  Q_PROPERTY(QString activeDrag READ activeDrag CONSTANT)
public:
  QString dragKey() const { return "application/x-phantom-dragitem"; }
  QString activeDrag() const { return {}; }
  Q_INVOKABLE QString objectChoiceForDrop(const QString &dragged,
                                          const QStringList &choices) const {
    return choices.contains(dragged) ? dragged : QString();
  }
  Q_INVOKABLE QString thumbnailForResource(const QString &, int) const {
    return {};
  }
  Q_INVOKABLE QString makeObjectDrag(const QString &, const QString &,
                                     const QString &, const QString &) const {
    return {};
  }
};

class PhCueGridPanelTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    commands = PhEngine::instance().findSubsystem<PhCommandServer>();
    ASSERT_NE(commands, nullptr);
    model.setCommandServer(commands);
    grid = std::make_shared<PhCueGridResource>();
    PhCueLayout layout;
    layout.tracks = {{"Movie", {}}, {"Sound", {}}};
    for (const char *name : {"Intro", "Verse", "End"}) {
      PhCueRow row;
      row.name = name;
      PhCueCell cell;
      cell.kind = PhCueCellKind::Play;
      cell.name = row.name + " movie";
      cell.target = "nowhere";
      row.cells = {cell, {}};
      layout.rows.push_back(row);
    }
    grid->setLayout(layout);
    grid->load();
    model.setGrid(grid);
    model.setActive(true);

    ASSERT_TRUE(theme.load("dark"));
    // What the controls' style reads it as.
    qmlRegisterSingletonType<QObject>(
        "Phantom", 1, 0, "Theme",
        [this](QQmlEngine *, QJSEngine *) -> QObject * {
          QQmlEngine::setObjectOwnership(&theme, QQmlEngine::CppOwnership);
          return &theme;
        });
    PhIconProvider::install(&engine);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("editor", &host);
    engine.rootContext()->setContextProperty("cueGridModel", &model);
    connect = QObject::connect(&engine, &QQmlEngine::warnings,
                               [this](const QList<QQmlError> &all) {
                                 for (const QQmlError &one : all)
                                   if (!one.toString().contains("phicon"))
                                     warnings << one.toString();
                               });
    QQmlComponent component(&engine, QUrl("qrc:/src/cuegrid/CueGridPanel.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    panel.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(panel, nullptr) << component.errorString().toStdString();
    panel->setParentItem(window.contentItem());
    panel->setSize({1100, 420});
    window.resize(1100, 420);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    settle();
  }
  void TearDown() override {
    panel.reset();
    commands->clear();
    EXPECT_TRUE(warnings.isEmpty()) << warnings.join('\n').toStdString();
  }

  void settle() {
    for (int i = 0; i < 4; ++i)
      QCoreApplication::processEvents();
  }
  QQuickItem *box(const QString &name) const {
    return under(panel.get(), name);
  }
  static QQuickItem *under(QQuickItem *item, const QString &name) {
    if (item->objectName() == name)
      return item;
    for (QQuickItem *child : item->childItems())
      if (QQuickItem *found = under(child, name))
        return found;
    return nullptr;
  }
  QPoint middleOf(const QString &name) const {
    const QQuickItem *item = box(name);
    EXPECT_NE(item, nullptr) << name.toStdString();
    return item ? item->mapToScene({item->width() / 2, item->height() / 2})
                      .toPoint()
                : QPoint();
  }
  void click(const QString &name) {
    QTest::mouseClick(&window, Qt::LeftButton, {}, middleOf(name));
    settle();
  }
  void key(Qt::Key key) {
    QTest::keyClick(&window, key);
    settle();
  }
  void type(const QString &name, const QString &text) {
    QQuickItem *field = box(name);
    ASSERT_NE(field, nullptr);
    field->forceActiveFocus();
    field->setProperty("text", text);
    QTest::keyClick(&window, Qt::Key_Return);
    settle();
  }
  void drag(const QString &from, const QString &to,
            Qt::KeyboardModifiers modifiers = {}) {
    const QPoint a = middleOf(from), b = middleOf(to);
    QTest::mousePress(&window, Qt::LeftButton, modifiers, a);
    for (const QPoint &p : {(a + b) / 2, b}) {
      QMouseEvent move(QEvent::MouseMove, p, window.mapToGlobal(p),
                       Qt::NoButton, Qt::LeftButton, modifiers);
      QCoreApplication::sendEvent(&window, &move);
    }
    QTest::mouseRelease(&window, Qt::LeftButton, modifiers, b);
    settle();
  }
  PhCueCell cell(int track, int row) const {
    const PhCueCell *at = grid->layout()->cell(track, row);
    return at ? *at : PhCueCell{};
  }

  PhCommandServer *commands = nullptr;
  std::shared_ptr<PhCueGridResource> grid;
  PhTheme theme;
  Host host;
  PhCueGridModel model;
  QStringList warnings;
  QMetaObject::Connection connect;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> panel;
};

} // namespace

TEST_F(PhCueGridPanelTest, ACellIsNamedAndTheNameUndone) {
  click("cell0_1");
  type("cellName", "Chorus");
  EXPECT_EQ(cell(0, 1).name, "Chorus");
  commands->undo();
  EXPECT_EQ(cell(0, 1).name, "Verse movie");
  QTRY_COMPARE_WITH_TIMEOUT(box("cellName")->property("text").toString(),
                            QStringLiteral("Verse movie"), 2000);
  EXPECT_EQ(
      model.rows()[1].toMap()["cells"].toList()[0].toMap()["name"].toString(),
      QStringLiteral("Verse movie"));
}

TEST_F(PhCueGridPanelTest, ACellIsCarriedToAnotherPlaceOrCopied) {
  drag("cell0_0", "cell1_2");
  EXPECT_TRUE(cell(0, 0).isEmpty());
  EXPECT_EQ(cell(1, 2).name, "Intro movie");
  drag("cell1_2", "cell1_0", Qt::AltModifier);
  EXPECT_EQ(cell(1, 0).name, "Intro movie");
  EXPECT_EQ(cell(1, 2).name, "Intro movie");
  commands->undo();
  commands->undo();
  EXPECT_EQ(cell(0, 0).name, "Intro movie");
  EXPECT_TRUE(cell(1, 0).isEmpty());
}

TEST_F(PhCueGridPanelTest, ARowIsAddedBelowTheChosenOneAndTakenAway) {
  click("row0");
  click("addRow");
  ASSERT_EQ(grid->layout()->rows.size(), 4u);
  EXPECT_EQ(grid->layout()->rows[1].name, "Row 4");
  // It is the chosen one now.
  type("rowName", "Break");
  type("tempo", "96");
  EXPECT_EQ(grid->layout()->rows[1].name, "Break");
  EXPECT_DOUBLE_EQ(grid->layout()->rows[1].tempo, 96.0);
  click("behind");
  EXPECT_EQ(grid->layout()->rows[2].name, "Break");
  click("remove");
  EXPECT_EQ(grid->layout()->rows.size(), 3u);
}

TEST_F(PhCueGridPanelTest, ATrackIsAddedAndMoved) {
  click("addTrack");
  ASSERT_EQ(grid->layout()->tracks.size(), 3u);
  type("trackName", "Light");
  EXPECT_EQ(grid->layout()->tracks[2].name, "Light");
  click("before");
  EXPECT_EQ(grid->layout()->tracks[1].name, "Light");
}

TEST_F(PhCueGridPanelTest, TheKeysChooseAndClear) {
  click("cell0_0");
  key(Qt::Key_Down);
  key(Qt::Key_Delete);
  EXPECT_TRUE(cell(0, 1).isEmpty());
  EXPECT_FALSE(cell(0, 0).isEmpty());
}

TEST_F(PhCueGridPanelTest, WhatPlaysIsAskedForAndShown) {
  EXPECT_TRUE(box("idle")->isVisible());
  // Nobody plays it: nothing is kept for later.
  click("launchRow1");
  const auto stage = grid->play();
  ASSERT_NE(stage, nullptr);
  PhCueGridState state;
  state.isRunning = true;
  state.tracks.resize(2);
  state.tracks[0].row = 0;
  state.tracks[0].waiting = 1;
  state.tracks[0].isReady = false;
  state.tracks[0].progress = 0.5;
  state.row = 0;
  state.waitingRow = 1;
  stage->show(state);
  QTRY_VERIFY_WITH_TIMEOUT(!box("idle")->isVisible(), 2000);
  EXPECT_TRUE(box("cell0_0")->property("plays").toBool());
  EXPECT_TRUE(box("cell0_1")->property("waits").toBool());

  EXPECT_TRUE(stage->take().empty());
  click("launch0_2");
  click("launchRow1");
  click("stop0");
  click("next");
  click("stopAll");
  const auto asked = stage->take();
  ASSERT_EQ(asked.size(), 5u);
  EXPECT_EQ(asked[0].ask, PhCueGridStage::Ask::Cell);
  EXPECT_EQ(asked[0].track, 0);
  EXPECT_EQ(asked[0].row, 2);
  EXPECT_EQ(asked[1].ask, PhCueGridStage::Ask::Row);
  EXPECT_EQ(asked[1].row, 1);
  EXPECT_EQ(asked[2].ask, PhCueGridStage::Ask::StopTrack);
  EXPECT_EQ(asked[3].ask, PhCueGridStage::Ask::NextRow);
  EXPECT_EQ(asked[4].ask, PhCueGridStage::Ask::StopAll);
}

TEST_F(PhCueGridPanelTest, WhatACellCanPlayIsAPlayerOrALayerOfASwitcher) {
  PhSceneComposite scene;
  PhLayer *sound = scene.createLayer("Sound");
  sound->addComponent(std::make_shared<PhAudioPlayerLayerComponent>());
  scene.createLayer("Only a layer");
  PhLayer *switcher = scene.createLayer("Switcher");
  switcher->addComponent(std::make_shared<PhSwitcherLayerComponent>());
  PhLayer *title = switcher->createChild("Title");
  PhLayer *deeper = title->createChild("Deeper");
  ASSERT_NE(deeper, nullptr);
  QMap<QString, QString> found;
  for (const QVariant &target : PhCueGridModel::targetsOf(scene))
    found[target.toMap()["id"].toString()] = target.toMap()["name"].toString();
  EXPECT_EQ(found.size(), 2);
  EXPECT_EQ(found[QString::fromStdString(sound->id())], "Sound");
  EXPECT_EQ(found[QString::fromStdString(title->id())], "Title");
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

#include "PhCueGridPanelTest.moc"
