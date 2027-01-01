#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "common/PhSelectionModel.hpp"
#include "performance/PhPerformanceModel.hpp"
#include "performance/PhStepChart.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <core/PhStepProfile.hpp>
#include <gpu/PhGpuMeter.hpp>
#include <os/PhFilePath.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include "PhSlowPhysics.hpp"

#include <QApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QWidget>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

namespace fs = std::filesystem;

class Heavy : public PhComponent3d {
public:
  std::atomic<int> ms{0};
  std::atomic<int> oneOffMs{0};
  void onUpdate(double) override {
    std::this_thread::sleep_for(
        std::chrono::milliseconds(ms + oneOffMs.exchange(0)));
  }
};

class PhPerformanceTest : public ::testing::Test {
protected:
  static fs::path _root;

  static void SetUpTestSuite() {
    // This process's own: settings are written there.
    _root = fs::temp_directory_path() /
            ("ph_performance_test_" + std::to_string(std::random_device{}()));
    fs::create_directories(_root);
    PhFilePath::setUserRoot(_root);
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() {
    PhEngine::instance().finalize();
    fs::remove_all(_root);
  }

  // Playing, with a component on each of two nodes.
  std::string play(const std::string &name, bool physics = false) {
    auto scene = std::make_shared<PhScene3d>();
    if (physics)
      PhSlowPhysics::addWorldTo(*scene);
    for (const char *node : {"Wall", "Door, left"}) {
      auto component = std::make_shared<Heavy>();
      scene->rootNode()
          ->addChild(std::make_unique<PhNode3d>(node))
          ->addComponent(component);
      heavy.push_back(component);
    }
    scene->setFrameRate(PhFrameRate::Fps_60);
    auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    const std::string path = "/show/assets/" + name + ".asset";
    EXPECT_TRUE(scenes->registerScene(path, scene));
    EXPECT_TRUE(scenes->loadScene(scene->id()));
    auto runtime = scenes->findRuntimeForSceneId(scene->id());
    runtime->setThreaded(true);
    runtime->start();
    playing.push_back(path);
    return scene->id();
  }
  void TearDown() override {
    model.setActive(false);
    for (const auto &path : playing)
      PhEngine::instance().findSubsystem<PhSceneServer>()->unregisterScene(
          path);
  }

  static QVariant of(const QVariantList &rows, qsizetype row,
                     const char *what) {
    return row < rows.size() ? rows[row].toMap().value(what) : QVariant();
  }

  std::vector<std::string> playing;
  std::vector<std::shared_ptr<Heavy>> heavy;
  PhSelectionModel selection;
  PhPerformanceModel model{&selection};
};

fs::path PhPerformanceTest::_root;

} // namespace

TEST_F(PhPerformanceTest, ItMeasuresWhileThePanelIsSeen) {
  QWidget panel;
  model.follow(&panel);
  EXPECT_FALSE(model.isActive());
  EXPECT_FALSE(PhStepProfile::isWatched());
  panel.show();
  EXPECT_TRUE(model.isActive());
  EXPECT_TRUE(PhStepProfile::isWatched());
  EXPECT_TRUE(PhGpuMeter::isWatched());
  panel.hide();
  EXPECT_FALSE(PhStepProfile::isWatched());
  EXPECT_FALSE(PhGpuMeter::isWatched());
}

TEST_F(PhPerformanceTest, TheHeaviestObjectIsNamedAfterItsNodeAndSelectsIt) {
  const std::string sceneId = play("Stage");
  heavy[0]->ms = 2;
  heavy[1]->ms = 7;
  model.setSceneId(sceneId);
  model.setActive(true);
  QTest::qWait(1200);
  ASSERT_EQ(model.scenes().size(), 1);
  EXPECT_EQ(model.sceneRow(), 0);
  EXPECT_EQ(of(model.scenes(), 0, "name").toString(), "Stage");
  ASSERT_GE(model.costs().size(), 2);
  EXPECT_EQ(of(model.costs(), 0, "name").toString(), "Door, left");
  EXPECT_GE(of(model.costs(), 0, "update").toDouble(), 7.0);
  EXPECT_EQ(of(model.costs(), 1, "name").toString(), "Wall");
  // The update's, and nearly all there is.
  EXPECT_EQ(of(model.parts(), 0, "name").toString(), "Update");
  EXPECT_GE(of(model.parts(), 0, "ms").toDouble(), 9.0);
  EXPECT_EQ(model.summary().value("frame").toString(), "16.7");

  model.selectObject(of(model.costs(), 0, "id").toString());
  EXPECT_EQ(selection.current().kind, PhSelectionModel::Kind::Node);
  EXPECT_EQ(selection.current().sceneId, sceneId);
  EXPECT_EQ(selection.current().activeId(), heavy[1]->node()->id());

  const QStringList lines = model.costsCsv().split('\n');
  EXPECT_TRUE(lines[0].startsWith("name,type,update_ms"));
  EXPECT_TRUE(lines[1].startsWith("\"Door, left\","));
}

TEST_F(PhPerformanceTest, ASlowFrameIsKeptAndCanBeLookedAt) {
  model.setSceneId(play("Stage"));
  model.setActive(true);
  QTest::qWait(700);
  heavy[0]->oneOffMs = 60;
  QTest::qWait(700);
  ASSERT_GE(model.slowSteps().size(), 1);
  // Of those there are, the long one: a busy machine makes others.
  qulonglong number = 0;
  for (const QVariant &row : model.slowSteps())
    if (row.toMap().value("step").toDouble() >= 60.0) {
      number = row.toMap().value("number").toULongLong();
      EXPECT_TRUE(
          row.toMap().value("cause").toString().startsWith("Wall · updating"));
    }
  ASSERT_NE(number, 0u);

  model.pickStep(number);
  EXPECT_TRUE(model.paused());
  EXPECT_GE(model.summary().value("step").toDouble(), 60.0);
  EXPECT_EQ(model.summary().value("level").toInt(), 2);
  EXPECT_EQ(of(model.costs(), 0, "name").toString(), "Wall");
  EXPECT_TRUE(model.stepText(number).contains("Update"));
  // It holds still until it is let go.
  const auto kept = model.steps().back().number;
  QTest::qWait(500);
  EXPECT_EQ(model.steps().back().number, kept);
  model.pickStep(0);
  QTest::qWait(500);
  EXPECT_GT(model.steps().back().number, kept);
}

TEST_F(PhPerformanceTest, APausedSceneLeavesWhatLedToIt) {
  const std::string sceneId = play("Stage");
  heavy[0]->ms = 3;
  model.setSceneId(sceneId);
  model.setActive(true);
  QTest::qWait(900);
  EXPECT_FALSE(model.summary().value("held").toBool());
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  scenes->pauseScene(sceneId);
  QTest::qWait(400);
  const auto kept = model.steps().back().number;
  const QString step = model.summary().value("step").toString();
  EXPECT_TRUE(model.summary().value("held").toBool());
  EXPECT_FALSE(model.paused()) << "goes on by itself";
  scenes->findRuntimeForSceneId(sceneId)->runTaskSync([](PhScene &scene) {
    scene.setName("Edited"); // is drawn again for it
  });
  QTest::qWait(500);
  EXPECT_EQ(model.steps().back().number, kept);
  EXPECT_EQ(model.summary().value("step").toString(), step);

  // Taken on by one frame: that one, and what its objects took.
  heavy[1]->oneOffMs = 40;
  scenes->stepScene(sceneId);
  QTest::qWait(500);
  EXPECT_EQ(model.steps().back().number, kept + 1);
  EXPECT_TRUE(model.summary().value("alone").toBool());
  EXPECT_GE(model.summary().value("step").toDouble(), 40.0);
  EXPECT_EQ(of(model.costs(), 0, "name").toString(), "Door, left");
  EXPECT_GE(of(model.costs(), 0, "update").toDouble(), 40.0);

  scenes->resumeScene(sceneId);
  QTest::qWait(500);
  EXPECT_GT(model.steps().back().number, kept + 5);
  EXPECT_FALSE(model.summary().value("held").toBool());
  EXPECT_FALSE(model.summary().value("alone").toBool());
}

TEST_F(PhPerformanceTest, EveryFrameIsALineOfItsOwn) {
  model.setSceneId(play("Stage"));
  model.setActive(true);
  QTest::qWait(900);
  model.setPaused(true);
  const QStringList lines = model.stepsCsv().split('\n', Qt::SkipEmptyParts);
  ASSERT_EQ(lines.size(), static_cast<qsizetype>(model.steps().size()) + 1);
  ASSERT_GT(lines.size(), 20);
  const QStringList header = lines[0].split(',');
  EXPECT_EQ(header.size(), 18);
  uint64_t number = lines[1].split(',')[0].toULongLong();
  for (qsizetype i = 1; i < lines.size(); ++i) {
    const QStringList cells = lines[i].split(',');
    ASSERT_EQ(cells.size(), header.size());
    EXPECT_EQ(cells[0].toULongLong(), number++) << "one is missing";
  }
}

TEST_F(PhPerformanceTest, AnotherSceneIsAnotherStory) {
  const std::string stage = play("Stage");
  const std::string wall = play("Wall");
  model.setSceneId(stage);
  model.setActive(true);
  QTest::qWait(400);
  ASSERT_EQ(model.scenes().size(), 2);
  const int other = 1 - model.sceneRow();
  model.chooseScene(other);
  EXPECT_EQ(model.sceneRow(), other);
  // The editor goes to another scene: so does the panel.
  model.setSceneId(wall);
  EXPECT_EQ(of(model.scenes(), model.sceneRow(), "name").toString(), "Wall");
  model.setSceneId({});
  EXPECT_EQ(model.sceneRow(), -1);
  EXPECT_TRUE(model.summary().isEmpty());
  EXPECT_TRUE(model.steps().empty());
}

namespace {

// What the panel asks of the editor's state.
class State : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool projectOpen MEMBER open CONSTANT)
public:
  bool open = true;
};

class PhPerformancePanelTest : public PhPerformanceTest {
protected:
  void SetUp() override {
    ASSERT_TRUE(theme.load(qEnvironmentVariable("PH_PANEL_THEME", "dark")));
    qmlRegisterSingletonType<QObject>(
        "Phantom", 1, 0, "Theme",
        [this](QQmlEngine *, QJSEngine *) -> QObject * {
          QQmlEngine::setObjectOwnership(&theme, QQmlEngine::CppOwnership);
          return &theme;
        });
    engine.addImageProvider("phicon", new PhIconProvider);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("editor", &PhEditor::instance());
    engine.rootContext()->setContextProperty("editorState", &state);
    engine.rootContext()->setContextProperty("performanceModel", &model);
    QObject::connect(&engine, &QQmlEngine::warnings, &engine,
                     [this](const QList<QQmlError> &errors) {
                       for (const QQmlError &error : errors)
                         warnings += error.toString() + "\n";
                     });
    QQmlComponent component(&engine,
                            QUrl("qrc:/src/performance/PerformancePanel.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    panel.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(panel, nullptr);
    panel->setParentItem(window.contentItem());
    window.show();
    resize(1280, 200);
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
  }
  void TearDown() override {
    panel.reset();
    PhPerformanceTest::TearDown();
    EXPECT_EQ(warnings.toStdString(), "");
  }

  void resize(int width, int height) {
    window.resize(width, height);
    panel->setSize(QSizeF(width, height));
    settle();
  }
  void settle() {
    QCoreApplication::processEvents();
    // Drawn, which is when a layout puts its items in their places.
    window.grabWindow();
  }
  template <typename T = QQuickItem> T *find(const QString &name) const {
    return qobject_cast<T *>(under(panel.get(), name));
  }
  static QQuickItem *under(QQuickItem *item, const QString &name) {
    if (item->objectName() == name)
      return item;
    for (QQuickItem *child : item->childItems())
      if (QQuickItem *found = under(child, name))
        return found;
    return nullptr;
  }
  void click(QQuickItem *item, QPointF at) {
    QTest::mouseClick(&window, Qt::LeftButton, {},
                      item->mapToScene(at).toPoint());
    settle();
  }
  void save(const char *variable) {
    if (const QString file = qEnvironmentVariable(variable); !file.isEmpty())
      EXPECT_TRUE(window.grabWindow().save(file));
  }

  PhTheme theme;
  State state;
  QString warnings;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> panel;
};

} // namespace

TEST_F(PhPerformancePanelTest, ItShowsAndLeadsOn) {
  model.setSceneId(play("Stage"));
  heavy[0]->ms = 4;
  heavy[1]->ms = 2;
  model.setActive(true);
  for (int i = 0; i < 4; ++i) {
    QTest::qWait(500);
    heavy[0]->oneOffMs = 20 + 5 * i;
  }
  QTest::qWait(500);
  settle();
  save("PH_PANEL_IMAGE");

  // The newest step is at the right edge, and a click looks at it.
  auto *chart = find<PhStepChart>("chart");
  ASSERT_NE(chart, nullptr);
  EXPECT_EQ(chart->stepAt(chart->width() - 1), model.steps().back().number);
  EXPECT_EQ(chart->stepAt(-1), 0u);
  EXPECT_GT(chart->frameY(), 0.0);
  EXPECT_NEAR(chart->xOf(model.steps().back().number),
              chart->width() - PhStepChart::kPitch, 0.01);
  click(chart, {chart->width() - 2, chart->height() / 2});
  EXPECT_NE(model.pickedStep(), 0u);
  EXPECT_TRUE(model.paused());
  click(find("pause"), {10, 10});
  EXPECT_FALSE(model.paused());
  EXPECT_EQ(model.pickedStep(), 0u);

  auto *slow = find("slow");
  ASSERT_GE(slow->property("count").toInt(), 4);
  click(slow, {60, 30});
  EXPECT_NE(model.pickedStep(), 0u);
  save("PH_PANEL_IMAGE_SLOW");
  model.pickStep(0);

  auto *objects = find("objects");
  ASSERT_GE(objects->property("count").toInt(), 2);
  click(objects, {30, 5});
  EXPECT_EQ(selection.current().activeId(), heavy[0]->node()->id());

  // Docked at a side, it stacks.
  resize(520, 420);
  save("PH_PANEL_IMAGE_NARROW");
  EXPECT_GT(find("objects")->mapToScene({0, 0}).y(),
            chart->mapToScene({0, chart->height()}).y() - 1);
  // And nothing sticks out, however narrow.
  for (const int width : {940, 520, 460, 300}) {
    resize(width, 640);
    for (const char *name : {"chart", "parts", "objects", "slow", "export"}) {
      const QQuickItem *item = find(name);
      EXPECT_LE(item->mapToScene({item->width(), 0}).x(), width)
          << name << " at " << width;
    }
  }
  save("PH_PANEL_IMAGE_STACKED");

  // Nor with a frame to look at, which has a label of its own: that is whole
  // where there is room for it, and gives way where its number is a long one.
  model.pickStep(model.steps().back().number);
  const auto *which = find("which"), *step = find("step");
  ASSERT_NE(which, nullptr);
  for (const int width : {1280, 940, 520, 460, 300, 280}) {
    resize(width, 640);
    const auto *button = find("export");
    EXPECT_LE(button->mapToScene({button->width(), 0}).x(), width);
    EXPECT_GE(step->width(), step->implicitWidth()) << width;
    if (width >= 460)
      EXPECT_GE(which->width(), which->implicitWidth()) << width;
  }
  resize(300, 640);
  save("PH_PANEL_IMAGE_PICKED");
}

TEST_F(PhPerformancePanelTest, ItTellsOfSlowMotion) {
  PhSlowPhysics physics;
  physics.setSolveMs(3);
  model.setSceneId(play("Stage", /*physics=*/true));
  model.setActive(true);
  QTest::qWait(1500);
  settle();
  // There is room for it, and it is nothing to worry about.
  auto *said = find("physics");
  EXPECT_TRUE(said->isVisible());
  EXPECT_TRUE(said->property("text").toString().startsWith("physics "));
  EXPECT_FALSE(said->property("text").toString().contains("speed"));
  EXPECT_EQ(model.summary().value("solveLevel").toInt(), 0);

  physics.setSolveMs(45);
  QTest::qWait(1500);
  settle();
  save("PH_PANEL_IMAGE_SLOW_MOTION");
  const QString speed = model.summary().value("speed").toString();
  ASSERT_TRUE(speed.endsWith('%'));
  EXPECT_GT(speed.chopped(1).toInt(), 15);
  EXPECT_LT(speed.chopped(1).toInt(), 45);
  EXPECT_GE(model.summary().value("solve").toDouble(), 45.0);
  EXPECT_EQ(model.summary().value("solveLevel").toInt(), 2);
  EXPECT_LT(model.summary().value("level").toInt(), 2) << "the steps are short";
  EXPECT_TRUE(said->property("text").toString().startsWith("physics "));
  EXPECT_TRUE(said->property("text").toString().endsWith(speed + " speed"));
  EXPECT_EQ(of(model.parts(), model.parts().size() - 1, "name").toString(),
            "Solving the physics");
  for (const int width : {1280, 940, 520, 460, 300}) {
    resize(width, 640);
    EXPECT_TRUE(said->isVisible());
    EXPECT_GE(said->width(), said->implicitWidth()) << width;
    EXPECT_LE(find("export")->mapToScene({find("export")->width(), 0}).x(),
              width);
  }
  save("PH_PANEL_IMAGE_SLOW_MOTION_NARROW");

  // A step that stood still says so.
  model.setPaused(true);
  const auto held = std::ranges::find_if(
      model.steps(), [](const auto &step) { return step.heldMs > 0.0f; });
  ASSERT_NE(held, model.steps().end());
  EXPECT_TRUE(model.stepText(held->number).contains("waited for the physics"));
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
#ifdef Q_OS_WIN
  // That platform finds no fonts here, and every letter would be a wide box.
  if (!qEnvironmentVariableIsSet("QT_QPA_FONTDIR"))
    qputenv("QT_QPA_FONTDIR", qgetenv("SystemRoot") + "\\Fonts");
#endif
  PhEditor::configureQtQuickControlsStyle();
  QApplication app(argc, argv);
#ifdef Q_OS_WIN
  app.setFont(QFont("Segoe UI"));
#endif
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

#include "PhPerformanceTest.moc"
