#include "PhEditor.hpp"
#include "common/PhSelectionModel.hpp"
#include "theme/PhTheme.hpp"
#include "timeline/PhTimelineModel.hpp"
#include <PhEngine.hpp>
#include <animation/PhTimeline.hpp>
#include <command/PhCommandServer.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

// The panel as the editor shows it, on a timeline of three markers.
class PhTimelinePanelTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    ASSERT_NE(scenes, nullptr);
    scene = std::make_shared<PhScene3d>();
    PhNode3d *node = scene->createNode("Timeline");
    timeline = static_cast<PhTimelineComponent3d *>(
        node->createComponent("TimelineComponent3d"));
    timeline->setAutoPlay(false);
    PhTimeline tl;
    tl.setDuration(8.0);
    auto &track = tl.addTrack(PhTimelineTrackKind::Marker, "Markers");
    for (const char *name : {"Intro", "Verse", "Back"}) {
      PhTimelineClip clip;
      clip.reference = name;
      clip.start = 1.0 + 2.0 * static_cast<double>(track.clips.size());
      track.clips.push_back(clip);
    }
    track.clips[1].duration = 1.5;
    timeline->setTimeline(tl);
    ASSERT_TRUE(scenes->registerScene(sceneName, scene));
    runtime = scenes->findRuntimeForSceneId(scene->id());
    ASSERT_NE(runtime, nullptr);
    model.setCommandServer(
        PhEngine::instance().findSubsystem<PhCommandServer>());
    PhSelectionModel selection;
    selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                   std::vector<std::string>{node->id()}, PhSelectOp::Replace);
    model.setSelection(selection.current());

    ASSERT_TRUE(theme.load("dark"));
    // What the controls' style reads it as.
    qmlRegisterSingletonType<QObject>(
        "Phantom", 1, 0, "Theme",
        [this](QQmlEngine *, QJSEngine *) -> QObject * {
          QQmlEngine::setObjectOwnership(&theme, QQmlEngine::CppOwnership);
          return &theme;
        });
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("timelineModel", &model);
    QQmlComponent component(&engine,
                            QUrl("qrc:/src/timeline/TimelinePanel.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    panel.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(panel, nullptr) << component.errorString().toStdString();
    panel->setParentItem(window.contentItem());
    panel->setSize({1200, 260});
    window.resize(1200, 260);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    settle();
  }

  void TearDown() override {
    panel.reset();
    scenes->unregisterScene(sceneName);
  }

  void settle() {
    for (int i = 0; i < 3; ++i) {
      runtime->flush();
      QCoreApplication::processEvents();
    }
  }

  void select(int clip) {
    panel->setProperty("selTrack", 0);
    panel->setProperty("selClip", clip);
    settle();
  }

  // As it is shown: a row of a list is no child object of the panel.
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
  // Picks a row, as its popup does.
  void pick(QQuickItem *box, int row) {
    box->setProperty("currentIndex", row);
    QMetaObject::invokeMethod(box, "activated", Q_ARG(int, row));
    settle();
  }
  PhTimelineClip clip(int index) const {
    return timeline->timeline().tracks()[0].clips[static_cast<size_t>(index)];
  }

  const char *sceneName = "timeline-panel-test";
  PhSceneServer *scenes = nullptr;
  std::shared_ptr<PhScene3d> scene;
  std::shared_ptr<PhSceneRuntime> runtime;
  PhTimelineComponent3d *timeline = nullptr;
  PhTimelineModel model;
  PhTheme theme;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> panel;
};
} // namespace

TEST_F(PhTimelinePanelTest, AMarkerIsToldWhatToDoInTheBar) {
  select(2);
  QQuickItem *action = box("markerAction");
  QQuickItem *target = box("markerTarget");
  ASSERT_NE(action, nullptr);
  ASSERT_NE(target, nullptr);
  EXPECT_TRUE(action->isVisible());
  EXPECT_FALSE(target->isVisible());
  EXPECT_EQ(action->property("currentIndex").toInt(), 0);

  pick(action, 2);
  EXPECT_EQ(clip(2).action, PhTimelineMarkerAction::Jump);
  EXPECT_EQ(clip(2).jumpTo, "Intro") << "somewhere, for a start";
  EXPECT_TRUE(target->isVisible());
  EXPECT_EQ(target->property("count").toInt(), 2) << "not to itself";
  EXPECT_EQ(target->property("displayText").toString(), "Intro");
  pick(target, 1);
  EXPECT_EQ(clip(2).jumpTo, "Verse");
  EXPECT_EQ(target->property("displayText").toString(), "Verse");

  // Another marker, another bar.
  select(0);
  EXPECT_EQ(action->property("currentIndex").toInt(), 0);
  EXPECT_FALSE(target->isVisible());
  pick(action, 1);
  EXPECT_EQ(clip(0).action, PhTimelineMarkerAction::Pause);

  // What it jumps to taken away, it says so.
  model.deleteClip(0, 1);
  settle();
  select(1);
  EXPECT_EQ(action->property("currentIndex").toInt(), 2);
  EXPECT_TRUE(
      target->property("displayText").toString().contains("missing: Verse"));
  // Kept to look at when asked for.
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty())
    EXPECT_TRUE(window.grabWindow().save(file));
}

TEST_F(PhTimelinePanelTest, ATrackIsMarkedAndThenRecordedOn) {
  QQuickItem *record = box("record");
  ASSERT_NE(record, nullptr);
  EXPECT_GT(record->height(), 10.0);
  EXPECT_FALSE(record->isEnabled()) << "nothing to record on";
  model.addTrack(0, "Moves");
  settle();
  QQuickItem *mark = box("trackRecord1");
  ASSERT_NE(mark, nullptr);
  EXPECT_FALSE(box("trackRecord0")->isVisible()) << "a Marker track";
  QMetaObject::invokeMethod(mark, "clicked");
  settle();
  EXPECT_TRUE(timeline->timeline().tracks()[1].record);
  EXPECT_TRUE(record->isEnabled());
  QMetaObject::invokeMethod(record, "clicked");
  settle();
  EXPECT_TRUE(timeline->recording());
  EXPECT_TRUE(model.recording());
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty())
    EXPECT_TRUE(window.grabWindow().save(file));
  QMetaObject::invokeMethod(record, "clicked");
  settle();
  EXPECT_FALSE(timeline->recording());
}

TEST_F(PhTimelinePanelTest, AClipThatPlaysATimelineHasItsSpeedAndAWayIn) {
  auto *part = static_cast<PhTimelineComponent3d *>(
      scene->createNode("Part")->createComponent("TimelineComponent3d"));
  model.addTrack(static_cast<int>(PhTimelineTrackKind::Timeline), "Scenes");
  model.addClip(1, 1.0, 4.0, QString::fromStdString(part->id()));
  settle();
  select(0);
  EXPECT_FALSE(box("clipSpeed")->isVisible()) << "a marker";
  panel->setProperty("selTrack", 1);
  settle();
  EXPECT_TRUE(box("clipSpeed")->isVisible());
  QQuickItem *open = box("openTimeline");
  ASSERT_NE(open, nullptr);
  EXPECT_TRUE(open->isVisible());
  // The last of the bar, too, is in the window.
  QQuickItem *last = open->parentItem()->childItems().back();
  EXPECT_LE(last->mapToScene({last->width(), 0}).x(), window.width());
  QString asked;
  QObject::connect(&model, &PhTimelineModel::nodeRequested, &model,
                   [&](const QString &node, const QString &) { asked = node; });
  QMetaObject::invokeMethod(open, "clicked");
  EXPECT_EQ(asked.toStdString(), part->node()->id());
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty())
    EXPECT_TRUE(window.grabWindow().save(file));
}
int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
