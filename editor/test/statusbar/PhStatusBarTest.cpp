#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "log/PhLogPanelModel.hpp"
#include "statusbar/PhStatusBarModel.hpp"
#include "statusbar/PhStatusBarSettings.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <core/PhActivity.hpp>
#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhSlowPhysics.hpp"

#include <QApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

namespace fs = std::filesystem;

class HeavyScene : public PhScene {
public:
  HeavyScene() : PhScene(SceneType::Custom) {}
  std::atomic<int> stepMs{0};
  void onSceneUpdate(double) override {
    std::this_thread::sleep_for(std::chrono::milliseconds(stepMs.load()));
  }
};

class PhStatusBarTest : public ::testing::Test {
protected:
  static fs::path _root;

  static void SetUpTestSuite() {
    // This process's own: the settings are written there.
    _root = fs::temp_directory_path() /
            ("ph_status_bar_test_" + std::to_string(std::random_device{}()));
    fs::create_directories(_root);
    PhFilePath::setUserRoot(_root);
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() {
    PhEngine::instance().finalize();
    fs::remove_all(_root);
  }

  void SetUp() override {
    settings = PhSettingsServer::section<PhStatusBarSettings>();
    scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    ASSERT_NE(settings, nullptr);
    ASSERT_NE(scenes, nullptr);
    *settings = {};
  }

  void logged(PhLog::Level level, const QString &message) {
    log.appendEntry(static_cast<int>(level), "12:00:00", message, {}, 0);
  }

  // A scene that plays, each step as long as told.
  std::string play(const std::string &name, int stepMs) {
    auto scene = std::make_shared<HeavyScene>();
    scene->stepMs = stepMs;
    return play(name, scene);
  }
  std::string play(const std::string &name,
                   const std::shared_ptr<PhScene> &scene) {
    scene->setFrameRate(PhFrameRate::Fps_60);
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
    for (const auto &path : playing)
      scenes->unregisterScene(path);
  }

  PhStatusBarSettings *settings = nullptr;
  PhSceneServer *scenes = nullptr;
  std::vector<std::string> playing;
  PhLogPanelModel log;
  PhStatusBarModel model{&log};
};

fs::path PhStatusBarTest::_root;

// The bar as the window shows it.
class PhStatusBarQmlTest : public PhStatusBarTest {
protected:
  void SetUp() override {
    PhStatusBarTest::SetUp();
    ASSERT_TRUE(theme.load("dark"));
    engine.addImageProvider("phicon", new PhIconProvider);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("editor", &PhEditor::instance());
    engine.rootContext()->setContextProperty("statusBarModel", &model);
    QQmlComponent component(&engine, QUrl("qrc:/src/statusbar/StatusBar.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    bar.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(bar, nullptr);
    bar->setParentItem(window.contentItem());
    window.show();
    resize(1280);
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
  }
  void TearDown() override {
    bar.reset();
    PhStatusBarTest::TearDown();
  }

  void resize(int width) {
    window.resize(width, 24);
    bar->setSize({static_cast<qreal>(width), 24});
    settle();
  }
  void settle() {
    QCoreApplication::processEvents();
    // Drawn, which is when a row puts its items in their places.
    window.grabWindow();
  }
  static QQuickItem *under(QQuickItem *item, const QString &name) {
    if (item->objectName() == name)
      return item;
    for (QQuickItem *child : item->childItems())
      if (QQuickItem *found = under(child, name))
        return found;
    return nullptr;
  }
  bool sees(const QString &name) const {
    const QQuickItem *item = under(bar.get(), name);
    return item && item->isVisible() && item->width() > 0;
  }
  // With nothing of it cut off.
  bool isWhole(const QString &name) const {
    const QQuickItem *item = under(bar.get(), name);
    return item && item->width() >= item->implicitWidth();
  }
  QRectF placeOf(const QString &name) const {
    const QQuickItem *item = under(bar.get(), name);
    return item->mapRectToScene({0, 0, item->width(), item->height()});
  }

  PhTheme theme;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> bar;
};

} // namespace

TEST_F(PhStatusBarTest, TheLastProblemIsSaidWhateverTheLogHides) {
  model.refresh();
  EXPECT_EQ(model.problems().value("errors").toInt(), 0);
  EXPECT_EQ(model.problems().value("message").toString(), "");
  log.setShowErrors(false);
  logged(PhLog::Level::Warn, "slow");
  logged(PhLog::Level::Error, "broken");
  logged(PhLog::Level::Info, "hello");
  model.refresh();
  EXPECT_EQ(model.problems().value("warnings").toInt(), 1);
  EXPECT_EQ(model.problems().value("errors").toInt(), 1);
  EXPECT_EQ(model.problems().value("message").toString(), "broken");
  EXPECT_TRUE(model.problems().value("isError").toBool());
  log.clear();
  model.refresh();
  EXPECT_EQ(model.problems().value("message").toString(), "");
  log.setShowErrors(true);
}

TEST_F(PhStatusBarTest, NothingIsSaidAnewWhileNothingChanged) {
  // Memory is another number whenever it likes.
  settings->showMemory = false;
  model.refresh();
  const QSignalSpy told(&model, &PhStatusBarModel::changed);
  model.refresh();
  model.refresh();
  EXPECT_EQ(told.count(), 0);
  {
    PhActivity activity("Opening Stage");
    activity.setPart(0.5);
    model.refresh();
    ASSERT_EQ(model.work().size(), 1);
    EXPECT_EQ(model.work()[0].toMap().value("title").toString(),
              "Opening Stage");
    EXPECT_EQ(model.work()[0].toMap().value("percent").toInt(), 50);
    EXPECT_EQ(told.count(), 1);
  }
  model.refresh();
  EXPECT_TRUE(model.work().isEmpty());
  EXPECT_EQ(told.count(), 2);
}

TEST_F(PhStatusBarTest, ItLooksOnlyWhileItIsThere) {
  EXPECT_FALSE(model.isActive());
  model.setActive(true);
  EXPECT_TRUE(model.isActive());
  EXPECT_NE(model.memory().value("program").toString(), "");
  model.setActive(false);
  const QSignalSpy told(&model, &PhStatusBarModel::changed);
  logged(PhLog::Level::Error, "unheard");
  QTest::qWait(700);
  EXPECT_EQ(told.count(), 0);
}

TEST_F(PhStatusBarTest, ASceneSaysWhetherItKeepsUpAndSoDoTheOthers) {
  const std::string stage = play("Stage", 1);
  const std::string wall = play("Wall", 30);
  QTest::qWait(1300);
  model.setSceneId(stage);
  model.refresh();
  EXPECT_EQ(model.scene().value("name").toString(), "Stage");
  EXPECT_TRUE(model.scene().value("playing").toBool());
  EXPECT_EQ(model.scene().value("level").toInt(), 0);
  EXPECT_TRUE(model.scene().value("rate").toString().endsWith("/60 fps"));
  ASSERT_EQ(model.lateScenes().size(), 1);
  EXPECT_EQ(model.lateScenes()[0].toMap().value("name").toString(), "Wall");

  model.setSceneId(wall);
  model.refresh();
  EXPECT_EQ(model.scene().value("name").toString(), "Wall");
  EXPECT_EQ(model.scene().value("level").toInt(), 2);
  EXPECT_TRUE(model.lateScenes().isEmpty()) << "said twice";

  // One that has a frame's time and little to spare.
  const std::string tight = play("Tight", 14);
  QTest::qWait(1300);
  model.setSceneId(tight);
  model.refresh();
  EXPECT_EQ(model.scene().value("level").toInt(), 1);

  model.setSceneId({});
  model.refresh();
  EXPECT_TRUE(model.scene().isEmpty());
}

TEST_F(PhStatusBarQmlTest, ItTellsOfSlowMotion) {
  PhSlowPhysics physics;
  const auto stage = std::make_shared<PhScene3d>();
  PhSlowPhysics::addWorldTo(*stage);
  play("Stage", stage);
  model.setSceneId(stage->id());
  QTest::qWait(1200);
  model.refresh();
  settle();
  EXPECT_EQ(model.scene().value("slowness").toString(), "");
  EXPECT_FALSE(sees("slowness"));

  physics.setSolveMs(40);
  QTest::qWait(1200);
  model.refresh();
  settle();
  EXPECT_TRUE(model.scene().value("slowness").toString().endsWith("% speed"));
  EXPECT_TRUE(model.scene().value("rate").toString().endsWith("/60 fps"));
  EXPECT_LT(model.scene().value("level").toInt(), 2) << "its rate is right";
  EXPECT_TRUE(sees("slowness"));
  EXPECT_TRUE(isWhole("slowness"));
  if (const QString file = qEnvironmentVariable("PH_BAR_IMAGE_SLOW");
      !file.isEmpty())
    EXPECT_TRUE(window.grabWindow().save(file));

  // The editor is about another one.
  model.setSceneId({});
  model.refresh();
  ASSERT_EQ(model.lateScenes().size(), 1);
  EXPECT_TRUE(model.lateScenes()[0].toMap().value("rate").toString().endsWith(
      "% speed"));
  for (const auto &path : playing)
    scenes->unregisterScene(path);
  playing.clear();
}

TEST(PhStatusBarLastMinute, CountsWhatCameInTheLastSixtySeconds) {
  PhStatusBarModel::LastMinute minute;
  EXPECT_EQ(minute.add(0, 5), 0u) << "what was there before";
  EXPECT_EQ(minute.add(10'000, 8), 3u);
  EXPECT_EQ(minute.add(59'000, 9), 4u);
  EXPECT_EQ(minute.add(65'000, 9), 4u);
  // The three of the tenth second are over a minute old.
  EXPECT_EQ(minute.add(71'000, 9), 1u);
  EXPECT_EQ(minute.add(200'000, 9), 0u);
  // The statistics were reset.
  EXPECT_EQ(minute.add(201'000, 2), 0u);
  EXPECT_EQ(minute.add(202'000, 4), 2u);
}

TEST_F(PhStatusBarQmlTest, EachItemIsThereWhenThereIsSomethingToSay) {
  model.refresh();
  settle();
  EXPECT_TRUE(sees("problems"));
  EXPECT_TRUE(sees("memory"));
  EXPECT_FALSE(sees("work"));
  EXPECT_FALSE(sees("scene"));
  EXPECT_FALSE(sees("late"));
  EXPECT_FALSE(sees("outputs"));
  EXPECT_TRUE(isWhole("problems"));
  logged(PhLog::Level::Warn, "The texture is larger than the GPU takes");
  model.refresh();
  settle();
  EXPECT_TRUE(isWhole("problems"));

  const std::string stage = play("Stage", 1);
  play("Wall", 30);
  QTest::qWait(1300);
  model.setSceneId(stage);
  logged(PhLog::Level::Error,
         "Shader compile failed: Wave.hlsl(12): unknown name 'colour'\nmore");
  PhActivity opening("Opening A Scene Whose Name Is Longer Than Its Room");
  opening.setPart(0.4);
  const PhActivity second("Compiling Wave");
  model.refresh();
  settle();
  for (const char *name : {"problems", "work", "scene", "late", "memory"})
    EXPECT_TRUE(sees(name)) << name;
  // Side by side, none over another.
  EXPECT_LE(placeOf("problems").right(), placeOf("work").left() + 0.5);
  EXPECT_LE(placeOf("work").right(), placeOf("late").left());
  EXPECT_LE(placeOf("memory").right(), 1280.0);
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty()) {
    QTest::qWait(200);
    EXPECT_TRUE(window.grabWindow().save(file));
  }

  // Short of room, the memory goes first and the scene stays.
  resize(600);
  EXPECT_FALSE(sees("memory"));
  EXPECT_TRUE(sees("scene"));
  EXPECT_LE(placeOf("work").right(), placeOf("late").left());
  EXPECT_TRUE(isWhole("work")) << "its name is cut, not how far it is";
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE_NARROW");
      !file.isEmpty()) {
    QTest::qWait(200);
    EXPECT_TRUE(window.grabWindow().save(file));
  }

  resize(1280);
  settings->showScene = false;
  settings->showProblems = false;
  model.refresh();
  settle();
  EXPECT_FALSE(sees("scene"));
  EXPECT_FALSE(sees("late"));
  EXPECT_FALSE(sees("problems"));
  EXPECT_TRUE(sees("memory"));
}

TEST_F(PhStatusBarQmlTest, AClickLeadsToThePanelThatSaysMore) {
  model.refresh();
  settle();
  const QSignalSpy asked(&model, &PhStatusBarModel::panelRequested);
  const auto click = [&](const QString &name) {
    QTest::mouseClick(&window, Qt::LeftButton, {},
                      placeOf(name).center().toPoint());
    settle();
  };
  click("problems");
  ASSERT_EQ(asked.count(), 1);
  EXPECT_EQ(asked[0][0].toString(), "log");
  click("memory");
  ASSERT_EQ(asked.count(), 2);
  EXPECT_EQ(asked[1][0].toString(), "performance");
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
