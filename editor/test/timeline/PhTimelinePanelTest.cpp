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
#include <QImage>
#include <QMouseEvent>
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
  // One of the panel's own functions of a time, asked.
  QVariant ask(const char *function, const QVariant &a,
               const QVariant &b = false) const {
    QVariant answer;
    EXPECT_TRUE(QMetaObject::invokeMethod(
        panel.get(), function, Q_RETURN_ARG(QVariant, answer),
        Q_ARG(QVariant, a), Q_ARG(QVariant, b)));
    return answer;
  }
  QString label(double time) const {
    QVariant answer;
    EXPECT_TRUE(QMetaObject::invokeMethod(panel.get(), "tickLabel",
                                          Q_RETURN_ARG(QVariant, answer),
                                          Q_ARG(QVariant, time)));
    return answer.toString();
  }
  double number(const char *property) const {
    return panel->property(property).toDouble();
  }
  // Where a time is in the window.
  QPoint at(double time, int y) const {
    return {static_cast<int>(number("headerW") + time * number("pxPerSec")), y};
  }
  int rulerY() const {
    return static_cast<int>(number("toolbarH") + number("rulerH") / 2);
  }
  int laneY(int lane) const {
    return static_cast<int>(number("toolbarH") + number("rulerH") +
                            (lane + 0.5) * number("laneH"));
  }
  void drag(QPoint from, QPoint to, Qt::KeyboardModifiers modifiers = {}) {
    QTest::mousePress(&window, Qt::LeftButton, modifiers, from);
    // Past where a press becomes a drag, and there.
    for (const QPoint &p : {(from + to) / 2, to}) {
      QMouseEvent move(QEvent::MouseMove, p, window.mapToGlobal(p),
                       Qt::NoButton, Qt::LeftButton, modifiers);
      QCoreApplication::sendEvent(&window, &move);
    }
    QTest::mouseRelease(&window, Qt::LeftButton, modifiers, to);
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

TEST_F(PhTimelinePanelTest, WhatStartsAndStopsItElsewhereIsShown) {
  // As a cue, a script and the scene itself do, which tell the panel nothing.
  const auto shown = [&](bool playing, bool recording) {
    return QTest::qWaitFor([&] {
      runtime->flush();
      return model.playing() == playing && model.recording() == recording;
    });
  };
  runtime->start();
  timeline->play();
  EXPECT_TRUE(shown(true, false));
  timeline->pause();
  EXPECT_TRUE(shown(false, false));
  timeline->setRecording(true);
  EXPECT_TRUE(shown(false, true));
  runtime->stop();
  runtime->flush();
  ASSERT_FALSE(timeline->recording());
  EXPECT_TRUE(shown(false, false));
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

TEST_F(PhTimelinePanelTest, ItIsRuledInBarsAndBeatsOfATempo) {
  EXPECT_EQ(label(2.0), "2s") << "in seconds without one";
  panel->setProperty("pxPerSec", 100.0);
  model.setBeats(120.0, 4, 4, 0.0);
  settle();
  // Half a second a beat: 50px, too close to label.
  EXPECT_DOUBLE_EQ(number("tickStep"), 2.0);
  EXPECT_EQ(number("tickParts"), 4);
  EXPECT_EQ(label(0.0), "1");
  EXPECT_EQ(label(4.0), "3");
  EXPECT_EQ(ask("beatText", 5.25, true).toString(), "3.3.3");

  // Nearer, beats; then parts of them.
  panel->setProperty("pxPerSec", 200.0);
  EXPECT_DOUBLE_EQ(number("tickStep"), 0.5);
  EXPECT_EQ(label(2.0), "2") << "a bar by its number alone";
  EXPECT_EQ(label(2.5), "2.2");
  panel->setProperty("pxPerSec", 1000.0);
  EXPECT_DOUBLE_EQ(number("tickStep"), 0.125);
  EXPECT_EQ(label(2.625), "2.2.2");
  // Farther, some bars at a time.
  panel->setProperty("pxPerSec", 12.0);
  EXPECT_DOUBLE_EQ(number("tickStep"), 8.0);

  // Eighths, from where the music begins; before it the bars count down.
  panel->setProperty("pxPerSec", 100.0);
  model.setBeats(120.0, 6, 8, 1.0);
  settle();
  EXPECT_DOUBLE_EQ(number("tickStep"), 1.5);
  EXPECT_EQ(label(1.0), "1");
  EXPECT_EQ(label(2.5), "2");
  EXPECT_EQ(ask("beatText", 0.75).toString(), "0.6");

  // As timecode the lines stay the music's.
  panel->setProperty("showTimecode", true);
  EXPECT_EQ(label(2.0), "01:00:02:00") << "from where it chases";
  EXPECT_DOUBLE_EQ(number("tickStep"), 1.5);
  panel->setProperty("showTimecode", false);

  // The curves are drawn over the same lines.
  const QImage lanes = window.grabWindow();
  panel->setProperty("graphMode", true);
  settle();
  const QImage curves = window.grabWindow();
  EXPECT_NE(lanes, curves);
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty())
    EXPECT_TRUE(curves.save(file));
  panel->setProperty("graphMode", false);

  model.setBeats(0.0, 6, 8, 1.0);
  settle();
  EXPECT_EQ(label(2.0), "2s");
  EXPECT_DOUBLE_EQ(number("tickOrigin"), 0.0);
}

TEST_F(PhTimelinePanelTest, AClipIsTrimmedByItsFrontEdge) {
  auto *part = static_cast<PhTimelineComponent3d *>(
      scene->createNode("Part")->createComponent("TimelineComponent3d"));
  model.addTrack(static_cast<int>(PhTimelineTrackKind::Timeline), "Scenes");
  model.addClip(1, 1.0, 4.0, QString::fromStdString(part->id()));
  settle();
  panel->setProperty("pxPerSec", 100.0);
  settle();
  const auto trimmed = [&] {
    return timeline->timeline().tracks()[1].clips[0];
  };
  // The lanes are made anew by an edit, and put one below another by the next
  // frame.
  const auto isAt = [&](double start) {
    const QPointF front = at(start, laneY(1));
    return QTest::qWaitFor([&] {
      const auto on = [&](auto &&self, QQuickItem *item) -> bool {
        if (item->objectName() == "clipFront" && item->isVisible() &&
            item->contains(item->mapFromScene(front)))
          return true;
        for (QQuickItem *child : item->childItems())
          if (self(self, child))
            return true;
        return false;
      };
      return on(on, panel.get());
    });
  };
  ASSERT_TRUE(isAt(1.01));
  drag(at(1.01, laneY(1)), at(2.01, laneY(1)));
  EXPECT_NEAR(trimmed().start, 2.0, 1e-6);
  EXPECT_NEAR(trimmed().duration, 3.0, 1e-6);
  EXPECT_NEAR(trimmed().from, 1.0, 1e-6);
  EXPECT_TRUE(box("clipFrom")->isVisible());
  ASSERT_TRUE(isAt(2.01));
  // Out again, as far as what it plays goes.
  drag(at(2.01, laneY(1)), at(0.31, laneY(1)));
  EXPECT_NEAR(trimmed().start, 1.0, 1e-6);
  EXPECT_NEAR(trimmed().from, 0.0, 1e-6);
  // The last of the bar is still in the window.
  QQuickItem *open = box("openTimeline");
  EXPECT_LE(open->mapToScene({open->width(), 0}).x(), window.width());
  panel->setProperty("selTrack", 0);
  settle();
  EXPECT_FALSE(box("clipFrom")->isVisible()) << "a marker";
}

TEST_F(PhTimelinePanelTest, WhatIsDraggedCatchesOnABeat) {
  model.deleteClip(0, 2);
  settle();
  panel->setProperty("pxPerSec", 100.0);
  // Without a tempo it is put where it is let go.
  drag(at(3.5, laneY(0)), at(3.96, laneY(0)));
  EXPECT_NEAR(clip(1).start, 3.46, 1e-6);
  QTest::mouseClick(&window, Qt::LeftButton, {}, at(2.06, rulerY()));
  settle();
  EXPECT_NEAR(model.playhead(), 2.06, 1e-6);

  model.setBeats(120.0, 4, 4, 0.0);
  settle();
  drag(at(3.8, laneY(0)), at(4.3, laneY(0)));
  EXPECT_NEAR(clip(1).start, 4.0, 1e-9) << "3.96, by the beat at 4";
  EXPECT_EQ(clip(1).duration, 1.5);
  EXPECT_EQ(number("snapTime"), -1.0);
  // Too far from one, and with Alt, it is not.
  drag(at(4.5, laneY(0)), at(4.75, laneY(0)));
  EXPECT_NEAR(clip(1).start, 4.25, 1e-6);
  drag(at(4.8, laneY(0)), at(5.07, laneY(0)), Qt::AltModifier);
  EXPECT_NEAR(clip(1).start, 4.52, 1e-6);

  // The playhead too.
  QTest::mouseClick(&window, Qt::LeftButton, {}, at(2.06, rulerY()));
  settle();
  EXPECT_NEAR(model.playhead(), 2.0, 1e-9);
  QTest::mouseClick(&window, Qt::LeftButton, Qt::AltModifier,
                    at(2.06, rulerY()));
  settle();
  EXPECT_NEAR(model.playhead(), 2.06, 1e-6);
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty())
    EXPECT_TRUE(window.grabWindow().save(file));
}

TEST_F(PhTimelinePanelTest, TheTempoIsTypedInItsPopup) {
  QQuickItem *button = box("beats");
  ASSERT_NE(button, nullptr);
  EXPECT_EQ(button->property("text").toString(), "Beats");
  QTest::mouseClick(
      &window, Qt::LeftButton, {},
      button->mapToScene({button->width() / 2, button->height() / 2})
          .toPoint());
  settle();
  const auto type = [&](const char *name, const QString &text) {
    QQuickItem *field = under(window.contentItem(), name);
    ASSERT_NE(field, nullptr) << name;
    field->setProperty("text", text);
    QMetaObject::invokeMethod(field, "editingFinished");
    settle();
  };
  type("tempo", "128");
  EXPECT_EQ(timeline->timeline().tempo(), 128.0);
  type("signature", "6/8");
  EXPECT_EQ(timeline->timeline().beatsPerBar(), 6);
  EXPECT_EQ(timeline->timeline().beatUnit(), 8);
  type("signature", "6/7");
  EXPECT_EQ(timeline->timeline().beatUnit(), 8) << "no note is a seventh";
  EXPECT_EQ(
      under(window.contentItem(), "signature")->property("text").toString(),
      "6/8");
  type("firstBar", "0:01.5");
  EXPECT_EQ(timeline->timeline().firstBar(), 1.5);
  EXPECT_EQ(button->property("text").toString(), "128  6/8");
  model.setPlayhead(2.5);
  QMetaObject::invokeMethod(under(window.contentItem(), "firstBarHere"),
                            "clicked");
  settle();
  EXPECT_EQ(timeline->timeline().firstBar(), 2.5);
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty())
    EXPECT_TRUE(window.grabWindow().save(file));
  type("tempo", "");
  EXPECT_EQ(timeline->timeline().tempo(), 0.0);
  EXPECT_EQ(button->property("text").toString(), "Beats");
}
int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
