// The points a wire is led through on the canvas: made, dragged and taken away
// with the mouse, one step to undo each, and going along with its nodes.

#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "graph/PhGraphModel.hpp"
#include "settings/PhGraphSettings.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <command/PhCommandServer.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStyleHints>
#include <QTest>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

class PhGraphWirePointsTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    auto &core = PhEngine::instance();
    projectBefore = PhFilePath::projectRoot();
    assetsBefore = PhFilePath::assetsRoot();
    root = fs::temp_directory_path() / "PhGraphWirePointsTest";
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    PhFilePath::setProjectRoot(root);
    PhFilePath::setAssetsRoot(root / "assets");
    ASSERT_TRUE(
        core.getSubsystem<PhAssetServer>().createAsset("GraphResource", path));
    const std::string scene =
        core.getSubsystem<PhSceneServer>().openSceneAsset(path);
    ASSERT_FALSE(scene.empty());
    // As the editor opens one.
    core.getSubsystem<PhSceneServer>()
        .findRuntimeForSceneId(scene)
        ->setThreaded(true);
    commands = core.findSubsystem<PhCommandServer>();
    model.setCommandServer(commands);
    model.setSceneId(scene);

    model.addNode("ValueNode", 60, 100);
    model.addNode("LogNode", 700, 300);
    // A new graph has nodes of its own, out of the way here.
    ASSERT_TRUE(eventually([&] {
      return !node("ValueNode").isEmpty() && !node("LogNode").isEmpty();
    }));
    QStringList others;
    for (const QVariant &each : model.nodes())
      if (const QVariantMap other = each.toMap();
          other.value("type") != "ValueNode" &&
          other.value("type") != "LogNode")
        others << other.value("id").toString();
    model.removeNodes(others);
    ASSERT_TRUE(eventually([&] {
      return model.nodes().size() == 2 && model.connections().isEmpty();
    }));
    value = node("ValueNode");
    log = node("LogNode");
    model.connectPorts(pin(value, "outputs"), pin(log, "inputs"));
    ASSERT_TRUE(eventually([&] { return model.connections().size() == 1; }));
    commands->clear();

    ASSERT_TRUE(theme.load("dark"));
    // What the controls' style reads it as.
    qmlRegisterSingletonType<QObject>(
        "Phantom", 1, 0, "Theme",
        [this](QQmlEngine *, QJSEngine *) -> QObject * {
          QQmlEngine::setObjectOwnership(&theme, QQmlEngine::CppOwnership);
          return &theme;
        });
    engine = std::make_unique<QQmlEngine>();
    engine->addImageProvider("phicon", new PhIconProvider);
    engine->rootContext()->setContextProperty("theme", &theme);
    engine->rootContext()->setContextProperty("graphModel", &model);
    engine->rootContext()->setContextProperty("documentSceneId",
                                              QString::fromStdString(scene));
    QQmlComponent component(engine.get(),
                            QUrl("qrc:/src/graph/GraphPanel.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    panel.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(panel, nullptr) << component.errorString().toStdString();
    panel->setParentItem(window.contentItem());
    panel->setSize({1200, 700});
    window.resize(1200, 700);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    settle();
    world = panel->findChild<QQuickItem *>("world");
    ASSERT_NE(world, nullptr);
    world->setPosition({0, 0});
    world->setScale(1);
    settle();
  }
  void TearDown() override {
    panel.reset();
    engine.reset();
    model.setSceneId({});
    commands->clear();
    PhEngine::instance().getSubsystem<PhSceneServer>().unregisterScene(path);
    PhFilePath::setProjectRoot(projectBefore);
    PhFilePath::setAssetsRoot(assetsBefore);
    std::error_code error;
    fs::remove_all(root, error);
  }

  static bool eventually(const std::function<bool()> &done) {
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
      if (timer.elapsed() > 8000)
        return false;
      PhEngine::instance().update();
      QCoreApplication::processEvents();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
  }
  static void settle() {
    for (int i = 0; i < 20; ++i) {
      PhEngine::instance().update();
      QCoreApplication::processEvents();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }

  QVariantMap node(const QString &type) const {
    for (const QVariant &node : model.nodes())
      if (node.toMap().value("type").toString() == type)
        return node.toMap();
    return {};
  }
  static QString pin(const QVariantMap &node, const QString &side) {
    return node.value(side).toList().front().toMap().value("id").toString();
  }

  QVariantMap wire() const { return model.connections().front().toMap(); }
  // Where the wire goes on its way.
  QList<QPointF> way() const {
    QList<QPointF> points;
    if (!model.connections().isEmpty())
      for (const QVariant &point : wire().value("points").toList())
        points.append({point.toMap().value("x").toDouble(),
                       point.toMap().value("y").toDouble()});
    return points;
  }
  bool goes(const QList<QPointF> &points) {
    return eventually([&] {
      const auto now = way();
      if (now.size() != points.size())
        return false;
      for (qsizetype i = 0; i < now.size(); ++i)
        if ((now[i] - points[i]).manhattanLength() > 1.5)
          return false;
      return true;
    });
  }
  void lead(const QList<QPointF> &points) {
    QVariantList list;
    for (const QPointF &point : points)
      list.append(QVariantMap{{"x", point.x()}, {"y", point.y()}});
    model.setConnectionPoints(wire().value("id").toString(), list);
    ASSERT_TRUE(goes(points));
    settle();
  }

  QPointF center(const QString &port) const {
    QVariant at;
    QMetaObject::invokeMethod(panel.get(), "portCenter",
                              Q_RETURN_ARG(QVariant, at),
                              Q_ARG(QVariant, port));
    if (at.canConvert<QJSValue>())
      at = at.value<QJSValue>().toVariant();
    return {at.toMap().value("x").toDouble(), at.toMap().value("y").toDouble()};
  }
  QPointF middle() const {
    return (center(pin(value, "outputs")) + center(pin(log, "inputs"))) / 2;
  }

  void draw(PhGraphWires wires) {
    PhSettingsServer::section<PhGraphSettings>()->wires = wires;
    PhEngine::instance().getSubsystem<PhSettingsServer>().notifyChanged(
        PhTypeRegistry::getType<PhGraphSettings>(), "wires");
    settle();
  }

  void doubleClick(const QPointF &at) {
    QTest::mouseClick(&window, Qt::LeftButton, {}, at.toPoint());
    QTest::mouseDClick(&window, Qt::LeftButton, {}, at.toPoint());
    settle();
    // The next click is not to be the third of these.
    QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() +
                 50);
  }
  void drag(const QPointF &from, const QPointF &to) {
    QTest::mousePress(&window, Qt::LeftButton, {}, from.toPoint());
    for (int i = 1; i <= 4; ++i)
      QTest::mouseMove(&window, (from + (to - from) * i / 4).toPoint());
    QTest::mouseRelease(&window, Qt::LeftButton, {}, to.toPoint());
    settle();
  }

  const std::string path = "assets://Wires.asset";
  fs::path root;
  fs::path projectBefore;
  fs::path assetsBefore;
  PhCommandServer *commands = nullptr;
  PhTheme theme;
  PhGraphModel model;
  QVariantMap value;
  QVariantMap log;
  QQuickWindow window;
  std::unique_ptr<QQmlEngine> engine;
  std::unique_ptr<QQuickItem> panel;
  QQuickItem *world = nullptr;
};

TEST_F(PhGraphWirePointsTest, ADoubleClickOnTheWireGivesItAPoint) {
  EXPECT_TRUE(way().isEmpty());
  // Not in its middle, where it is taken away.
  const QPointF from = center(pin(value, "outputs"));
  const QPointF at = from + (middle() - from) / 2;
  doubleClick(at);
  EXPECT_TRUE(goes({at}));
  commands->undo();
  EXPECT_TRUE(goes({}));
  commands->redo();
  EXPECT_TRUE(goes({at}));
}

// A headline from a feed, a page that was read: a name and a value are shown as
// they are, and not as the page would.
TEST_F(PhGraphWirePointsTest, WhatIsShownOfANodeIsShownAsItIs) {
  model.setNodeProperty(value.value("id").toString(), "name",
                        "<b>Late</b> news");
  const auto plain = [&](const std::function<bool(const QQuickItem &)> &is) {
    QList<QQuickItem *> items{panel.get()};
    int shown = 0;
    while (!items.isEmpty()) {
      const QQuickItem *each = items.takeFirst();
      items << each->childItems();
      if (!is(*each))
        continue;
      ++shown;
      EXPECT_EQ(each->property("textFormat").toInt(), int(Qt::PlainText));
    }
    return shown;
  };
  EXPECT_TRUE(eventually([&] {
    return plain([](const QQuickItem &item) {
             return item.property("text").toString() == "<b>Late</b> news";
           }) == 1;
  }));
  EXPECT_GE(plain([](const QQuickItem &item) {
              return item.objectName() == "outLabel";
            }),
            1);
}

TEST_F(PhGraphWirePointsTest, ADoubleClickBesideItDoesNot) {
  doubleClick(middle() + QPointF(0, 40));
  EXPECT_TRUE(way().isEmpty());
  EXPECT_FALSE(commands->canUndo());
}

TEST_F(PhGraphWirePointsTest, APointIsDraggedInOneStep) {
  lead({{400, 500}});
  commands->clear();
  drag({400, 500}, {460, 560});
  EXPECT_TRUE(goes({{460, 560}}));
  commands->undo();
  EXPECT_TRUE(goes({{400, 500}}));
  EXPECT_FALSE(commands->canUndo());
}

TEST_F(PhGraphWirePointsTest, ADoubleClickOnAPointTakesItAway) {
  lead({{350, 500}, {500, 450}});
  doubleClick({350, 500});
  EXPECT_TRUE(goes({{500, 450}}));
  commands->undo();
  EXPECT_TRUE(goes({{350, 500}, {500, 450}}));
}

TEST_F(PhGraphWirePointsTest, ANewPointGoesBetweenTheTwoItIsBetween) {
  lead({{350, 500}, {500, 500}});
  // Not half way, where the wire is taken away.
  doubleClick({390, 500});
  EXPECT_TRUE(goes({{350, 500}, {390, 500}, {500, 500}}));
}

TEST_F(PhGraphWirePointsTest, ACurvedWireIsLedJustAsWell) {
  draw(PhGraphWires::Curved);
  lead({{400, 500}});
  drag({400, 500}, {420, 520});
  EXPECT_TRUE(goes({{420, 520}}));
  doubleClick({420, 520});
  EXPECT_TRUE(goes({}));
  draw(PhGraphWires::Straight);
}

TEST_F(PhGraphWirePointsTest, PointsGoAlongWithBothNodes) {
  lead({{450, 500}});
  commands->clear();
  // One of them moved, they stay.
  const QPointF header(value.value("x").toDouble() + 100,
                       value.value("y").toDouble() + 12);
  drag(header, header + QPointF(20, 30));
  ASSERT_TRUE(eventually(
      [&] { return node("ValueNode").value("y").toDouble() > 120; }));
  EXPECT_TRUE(goes({{450, 500}}));
  commands->undo();
  ASSERT_TRUE(eventually(
      [&] { return node("ValueNode").value("y").toDouble() < 101; }));
  settle();

  QTest::mouseClick(&window, Qt::LeftButton, Qt::ControlModifier,
                    header.toPoint());
  settle();
  QTest::mouseClick(&window, Qt::LeftButton, {}, header.toPoint());
  QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
  settle();
  drag(header, header + QPointF(20, 30));
  EXPECT_TRUE(goes({{470, 530}}));
  EXPECT_NEAR(node("LogNode").value("y").toDouble(), 330, 1.5);
  commands->undo();
  EXPECT_TRUE(goes({{450, 500}}));
  EXPECT_NEAR(node("LogNode").value("y").toDouble(), 300, 1.5) << "one step";
}

TEST_F(PhGraphWirePointsTest, ALockedNodesWireStaysAsItIs) {
  lead({{400, 500}});
  model.setNodeProperty(value.value("id").toString(), "locked", true);
  ASSERT_TRUE(
      eventually([&] { return node("ValueNode").value("locked").toBool(); }));
  settle();
  drag({400, 500}, {460, 560});
  doubleClick({400, 500});
  model.setConnectionPoints(wire().value("id").toString(), {});
  settle();
  EXPECT_TRUE(goes({{400, 500}}));
}

TEST_F(PhGraphWirePointsTest, AWireTakenAwayComesBackWithItsPoints) {
  lead({{400, 500}});
  model.removeConnection(wire().value("id").toString());
  ASSERT_TRUE(eventually([&] { return model.connections().isEmpty(); }));
  commands->undo();
  EXPECT_TRUE(goes({{400, 500}}));
}

TEST_F(PhGraphWirePointsTest, AGroupTakesThemIn) {
  lead({{400, 500}});
  model.groupNodes({value.value("id").toString(), log.value("id").toString()});
  ASSERT_TRUE(eventually([&] { return node("GroupNode").size() > 0; }));
  model.enterGroup(node("GroupNode").value("id").toString());
  ASSERT_TRUE(eventually([&] { return model.connections().size() == 1; }));
  EXPECT_TRUE(goes({{400, 500}}));
  // They are changed in there just as well.
  settle();
  lead({{420, 520}});
}

} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
