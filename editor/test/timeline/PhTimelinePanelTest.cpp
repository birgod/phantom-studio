#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "common/PhSelectionModel.hpp"
#include "theme/PhTheme.hpp"
#include "timeline/PhMotionLayersDialog.hpp"
#include "timeline/PhTimelineModel.hpp"
#include <PhEngine.hpp>
#include <animation/PhKeyframe.hpp>
#include <animation/PhTimeline.hpp>
#include <command/PhCommandServer.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhTextAnimatorLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QImage>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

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
    PhIconProvider::install(&engine);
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
  // Whether all there is to set of a clip is to be seen in a panel this wide.
  // Items are put in their places as a frame is made, not before.
  bool barFits(int width) {
    window.resize(width, 260);
    panel->setWidth(width);
    settle();
    window.grabWindow();
    const QQuickItem *bar = box("clipBar");
    const QRectF inside(0.0, number("toolbarH"), width,
                        260.0 - number("toolbarH"));
    int shown = 0;
    for (const QQuickItem *item : bar->childItems())
      if (item->isVisible()) {
        ++shown;
        if (!inside.contains(item->mapRectToScene(item->boundingRect())))
          return false;
      }
    return shown > 5;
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

// An icon alone is a riddle, and one that is not bundled is nothing.
TEST_F(PhTimelinePanelTest, TheTimeIsSeenHoweverNarrowThePanelIs) {
  const auto widen = [&](int width) {
    window.resize(width, 260);
    panel->setWidth(width);
    for (int i = 0; i < 2; ++i) {
      settle();
      window.grabWindow();
    }
  };
  QQuickItem *bar = box("toolbar");
  QQuickItem *time = box("statusTime");
  const double one = number("toolbarH");
  EXPECT_DOUBLE_EQ(one, 30.0);
  bool wasBelow = false;
  for (int width = 1200; width >= 300; width -= 20) {
    widen(width);
    for (const QQuickItem *item : bar->childItems())
      if (item->isVisible())
        EXPECT_LE(item->x() + item->width(), width) << width;
    const QRectF at = time->mapRectToItem(bar, time->boundingRect());
    EXPECT_GE(at.width(), time->implicitWidth()) << "whole at " << width;
    EXPECT_LE(at.right(), width) << width;
    EXPECT_LE(at.bottom(), bar->height()) << width;
    // The rest begins below it.
    EXPECT_DOUBLE_EQ(number("toolbarH"), bar->height());
    wasBelow = wasBelow || bar->height() > one;
  }
  EXPECT_TRUE(wasBelow);
  widen(1200);
  EXPECT_DOUBLE_EQ(number("toolbarH"), one);
}
TEST_F(PhTimelinePanelTest, WhatAnIconDoesIsSaidWhenPointedAt) {
  int icons = 0;
  const std::function<void(const QQuickItem *)> look =
      [&](const QQuickItem *item) {
        const QString name = item->property("iconName").toString();
        if (!name.isEmpty()) {
          ++icons;
          EXPECT_TRUE(PhIconProvider::isIcon(name)) << name.toStdString();
          EXPECT_TRUE(!item->property("text").toString().isEmpty() ||
                      !item->property("toolTip").toString().isEmpty() ||
                      !item->isEnabled())
              << name.toStdString();
        }
        for (const QQuickItem *child : item->childItems())
          look(child);
      };
  select(0);
  look(panel.get());
  EXPECT_GT(icons, 15);
}

TEST_F(PhTimelinePanelTest, WhatIsSwitchedInTheBarFollowsTheTimeline) {
  QQuickItem *loop = box("loop");
  ASSERT_NE(loop, nullptr);
  const auto click = [&] {
    QTest::mouseClick(
        &window, Qt::LeftButton, {},
        loop->mapToScene({loop->width() / 2, loop->height() / 2}).toPoint());
    settle();
  };
  const bool before = timeline->loop();
  EXPECT_EQ(loop->property("checked").toBool(), before);
  click();
  EXPECT_EQ(timeline->loop(), !before);
  EXPECT_EQ(loop->property("checked").toBool(), !before);
  model.setLoop(before); // from elsewhere
  settle();
  EXPECT_EQ(loop->property("checked").toBool(), before);
  click();
  EXPECT_EQ(timeline->loop(), !before);
}

TEST_F(PhTimelinePanelTest, ATrackIsMarkedAndThenRecordedOn) {
  QQuickItem *record = box("record");
  ASSERT_NE(record, nullptr);
  EXPECT_GT(record->height(), 10.0);
  EXPECT_FALSE(record->isEnabled()) << "nothing to record on";
  model.addTrack(PhTimelineTrackKind::Animation, "Moves");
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
  model.addTrack(PhTimelineTrackKind::Timeline, "Scenes");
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
  // Narrower, it has more rows; wider again, one.
  EXPECT_TRUE(barFits(1200));
  EXPECT_TRUE(barFits(600));
  const double tall = box("clipBar")->height();
  EXPECT_TRUE(barFits(1500));
  EXPECT_LT(box("clipBar")->height(), tall / 2.0);
  EXPECT_TRUE(barFits(1200));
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
  model.addTrack(PhTimelineTrackKind::Timeline, "Scenes");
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
  EXPECT_TRUE(barFits(1200));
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
  EXPECT_EQ(button->property("text").toString(), "") << "an icon";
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
  EXPECT_EQ(button->property("text").toString(), "");
}

// In the graph, a key that leads on by its handles has them to drag.
TEST_F(PhTimelinePanelTest, AKeysHandlesAreDraggedInTheGraph) {
  PhTimeline tl = timeline->timeline();
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation, "Moved");
  track.target = timeline->node()->id();
  PhTimelineClip moved;
  moved.animation.setKeyframe("level", "float", 0,
                              PhKeyframe(1.0, 0.0, PhKeyInterp::Handles));
  PhKeyframe bounce(4.0, 10.0, PhKeyInterp::Eased);
  bounce.ease.easing = PhTweenEasing::EaseOutBounce;
  moved.animation.setKeyframe("level", "float", 0, bounce);
  moved.animation.setKeyframe("level", "float", 0, PhKeyframe(7.0, 2.0));
  track.clips.push_back(moved);
  timeline->setTimeline(tl);
  model.refresh();
  settle();
  panel->setProperty("pxPerSec", 120.0);
  panel->setProperty("selProp", QVariantMap{{"track", 1}, {"path", "level"}});
  panel->setProperty(
      "selKeys",
      QVariantList{QVariantMap{
          {"track", 1}, {"clip", 0}, {"path", "level"}, {"local", 1.0}}});
  panel->setProperty("graphMode", true);
  settle();
  QQuickItem *graph = box("graphView");
  ASSERT_NE(graph, nullptr);
  const auto place = [&](double time, double value) {
    QVariant x, y;
    QMetaObject::invokeMethod(graph, "xAt", Q_RETURN_ARG(QVariant, x),
                              Q_ARG(QVariant, time));
    QMetaObject::invokeMethod(graph, "yAt", Q_RETURN_ARG(QVariant, y),
                              Q_ARG(QVariant, value));
    return graph->mapToScene({x.toDouble(), y.toDouble()}).toPoint();
  };
  const auto key = [&] {
    return timeline->timeline()
        .tracks()[1]
        .clips[0]
        .animation.tracks()[0]
        .channels()[0]
        .keys()[0];
  };
  // From a third of the way, level, to the middle and halfway up.
  drag(place(2.0, 0.0), place(2.5, 5.0));
  EXPECT_EQ(key().interp, PhKeyInterp::Handles);
  EXPECT_NEAR(key().ease.leave.x(), 0.5f, 0.01f);
  EXPECT_NEAR(key().ease.leave.y(), 0.5f, 0.03f);
  EXPECT_EQ(key().ease.arrive, PhKeyEase().arrive);
  // The other, past the time of its key: no farther than that.
  drag(place(3.0, 10.0), place(4.5, 10.0));
  EXPECT_NEAR(key().ease.arrive.x(), 1.0f, 1e-6f);
  EXPECT_NEAR(key().ease.leave.x(), 0.5f, 0.01f);
  // The key itself is still what a drag of it moves.
  drag(place(1.0, 0.0), place(1.5, 2.0));
  EXPECT_NEAR(key().value, 2.0, 0.1);
  EXPECT_NEAR(key().ease.leave.x(), 0.5f, 0.01f);
  QTest::qWait(50);
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty())
    EXPECT_TRUE(window.grabWindow().save(file));
}

// A key's menu eases it into the next, has a mark on what it does now, and
// hands an ease over to the handles that are like it.
TEST_F(PhTimelinePanelTest, AKeyIsEasedFromItsMenu) {
  PhTimeline tl = timeline->timeline();
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation, "Moved");
  track.target = timeline->node()->id();
  PhTimelineClip moved;
  moved.start = 1.0;
  moved.animation.setKeyframe("level", "float", 0, PhKeyframe(0.5, 0.0));
  moved.animation.setKeyframe("level", "float", 0, PhKeyframe(2.0, 1.0));
  track.clips.push_back(moved);
  timeline->setTimeline(tl);
  model.refresh();
  settle();
  // Picks "part" or "title > part", and answers what had a mark before.
  const auto pick = [&](const QString &title, const QString &part) {
    model.showKeyMenu({QVariantMap{
        {"track", 1}, {"clip", 0}, {"path", "level"}, {"local", 0.5}}});
    QStringList marked;
    QAction *found = nullptr;
    for (QWidget *widget : QApplication::topLevelWidgets()) {
      auto *menu = qobject_cast<QMenu *>(widget);
      if (!menu || !menu->isVisible())
        continue;
      const auto look = [&](auto &&self, QMenu *in, const QString &of) -> void {
        for (QAction *action : in->actions()) {
          if (action->isChecked())
            marked << (of + " " + action->text()).trimmed();
          if (action->text() == part && of == title)
            found = action;
          if (action->menu())
            self(self, action->menu(), action->text());
        }
      };
      look(look, menu, "");
      if (const QString file = qEnvironmentVariable("PH_MENU_IMAGE");
          !file.isEmpty() && found && found->icon().isNull() == false)
        qobject_cast<QMenu *>(found->parent())->grab().save(file);
      EXPECT_NE(found, nullptr) << part.toStdString();
      if (found)
        found->trigger();
      menu->close();
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    settle();
    return marked.join(", ").toStdString();
  };
  const auto key = [&] {
    return timeline->timeline()
        .tracks()[1]
        .clips[0]
        .animation.tracks()[0]
        .channels()[0]
        .keys()[0];
  };
  EXPECT_EQ(pick("Ease Out", "Expo"), "Smooth");
  EXPECT_EQ(key().interp, PhKeyInterp::Eased);
  EXPECT_EQ(key().ease.easing, PhTweenEasing::EaseOutExpo);
  EXPECT_EQ(pick("", "Custom Curve"), "Ease Out Expo");
  EXPECT_EQ(key().interp, PhKeyInterp::Handles);
  EXPECT_EQ(key().ease, PhKeyEase::like(PhTweenEasing::EaseOutExpo));
  EXPECT_EQ(pick("", "Linear"), "Custom Curve");
  EXPECT_EQ(pick("", "Hold"), "Linear");
  EXPECT_EQ(key().interp, PhKeyInterp::Constant);
}

// Selected, a node without an animation offers to make one; with one, the bar
// has its clips, and nothing that arranges a timeline.
TEST_F(PhTimelinePanelTest, AnAnimationHasItsClipsInTheBar) {
  PhNode3d *cube = scene->createNode("Cube");
  const auto select = [&] {
    PhSelectionModel selection;
    selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                   std::vector<std::string>{cube->id()}, PhSelectOp::Replace);
    model.setSelection(selection.current());
    settle();
  };
  EXPECT_FALSE(box("clipBox")->isVisible()) << "a timeline";
  EXPECT_FALSE(box("noTracks")->isVisible());
  EXPECT_FALSE(box("animateOn")->isVisible());
  select();
  EXPECT_TRUE(box("animate")->isVisible());
  EXPECT_TRUE(box("animateOn")->isVisible());
  EXPECT_FALSE(box("noTracks")->isVisible());

  const auto clip = [](const char *name) {
    auto asset = std::make_shared<PhAnimationClipResource>();
    asset->setName(name);
    return asset;
  };
  model.useClip(clip("Idle"));
  settle();
  model.useClip(clip("Run"));
  settle();
  EXPECT_FALSE(box("animate")->isVisible());
  EXPECT_FALSE(box("record")->isVisible());
  EXPECT_FALSE(box("beats")->isVisible());
  EXPECT_TRUE(box("addProperty")->isVisible());
  EXPECT_FALSE(box("editCopy")->isVisible());
  QQuickItem *clips = box("clipBox");
  ASSERT_TRUE(clips->isVisible());
  EXPECT_EQ(clips->property("count").toInt(), 3) << "and a new one";
  EXPECT_EQ(clips->property("displayText").toString(), "Run");
  pick(clips, 0);
  EXPECT_EQ(clips->property("displayText").toString(), "Idle");
}

// An empty timeline says how something gets onto it; and what is on none is put
// there by its button.
TEST_F(PhTimelinePanelTest, WhatIsOnNoTimelineIsPutOnOneByItsButton) {
  timeline->setTimeline({});
  model.refresh();
  settle();
  EXPECT_TRUE(box("noTracks")->isVisible());

  PhNode3d *cube = scene->createNode("Cube");
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                 std::vector<std::string>{cube->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  QQuickItem *button = box("animateOn");
  ASSERT_TRUE(button->isVisible());
  EXPECT_TRUE(button->property("text").toString().contains("Timeline"));
  QMetaObject::invokeMethod(button, "clicked");
  settle();
  EXPECT_FALSE(button->isVisible());
  EXPECT_FALSE(box("noTracks")->isVisible());
  ASSERT_EQ(timeline->timeline().tracks().size(), 1u);
  EXPECT_EQ(timeline->timeline().tracks()[0].target, cube->id());
}

// What is selected in the scene is what is worked on: its track is taken, for a
// motion not to go on that of another.
TEST_F(PhTimelinePanelTest, TheTrackOfWhatIsSelectedIsTaken) {
  std::vector<PhNode3d *> nodes{scene->createNode("A"), scene->createNode("B")};
  PhTimeline tl;
  for (const PhNode3d *node : nodes)
    tl.addTrack(PhTimelineTrackKind::Animation, node->name()).target =
        node->id();
  tl.addTrack(PhTimelineTrackKind::Animation, "B again").target =
      nodes[1]->id();
  timeline->setTimeline(tl);
  model.refresh();
  settle();
  const auto pickNode = [&](const PhSceneNode *node) {
    PhSelectionModel selection;
    selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                   std::vector<std::string>{node->id()}, PhSelectOp::Replace);
    model.setSelection(selection.current());
    settle();
    return panel->property("selTrack").toInt();
  };
  EXPECT_EQ(pickNode(nodes[1]), 1);
  EXPECT_EQ(pickNode(nodes[0]), 0);
  // One that is of it stays, and with the timeline itself any.
  panel->setProperty("selTrack", 2);
  EXPECT_EQ(pickNode(nodes[1]), 2);
  EXPECT_EQ(pickNode(timeline->node()), 2);
}

// Two layers of a motion never go on the same thing: they change places.
TEST(PhMotionLayersDialogTest, WhatIsChosenForAnotherIsExchanged) {
  using Choices = std::vector<std::pair<QString, QString>>;
  const Choices all{{"a", "A"}, {"b", "B"}, {"c", "C"}};
  PhMotionLayersDialog dialog("Lower Third",
                              {{"Bar", "Position", "a", all},
                               {"Title", "Rise In", "b", all},
                               {"Sub", "Opacity", "", {all[2]}}});
  const auto rows = dialog.findChildren<QComboBox *>();
  ASSERT_EQ(rows.size(), 3);
  EXPECT_EQ(dialog.objectIds(), (QStringList{"a", "b", ""}));
  rows[0]->setCurrentIndex(rows[0]->findData("b"));
  EXPECT_EQ(dialog.objectIds(), (QStringList{"b", "a", ""}));
  rows[0]->setCurrentIndex(rows[0]->findData("c"));
  EXPECT_EQ(dialog.objectIds(), (QStringList{"c", "a", ""}));
  // What the other had is nothing for this one.
  rows[2]->setCurrentIndex(1);
  EXPECT_EQ(dialog.objectIds(), (QStringList{"", "a", "c"}));

  const auto *buttons = dialog.findChild<QDialogButtonBox *>();
  const auto *put = qobject_cast<QPushButton *>(buttons->buttons()[0]);
  for (QAbstractButton *each : buttons->buttons())
    if (buttons->buttonRole(each) == QDialogButtonBox::AcceptRole)
      put = qobject_cast<QPushButton *>(each);
  EXPECT_TRUE(put->isEnabled());
  for (QComboBox *row : rows)
    row->setCurrentIndex(0);
  EXPECT_FALSE(put->isEnabled());
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

TEST_F(PhTimelinePanelTest, AutoKeyIsSwitchedInTheBarAndShownAtThePlayhead) {
  QQuickItem *button = box("autoKey");
  ASSERT_NE(button, nullptr);
  const QColor before = panel->property("playheadColor").value<QColor>();
  const QPoint middle =
      button->mapToScene(QPointF(button->width() / 2, button->height() / 2))
          .toPoint();
  QTest::mouseClick(&window, Qt::LeftButton, {}, middle);
  settle();
  EXPECT_TRUE(model.autoKey());
  EXPECT_NE(panel->property("playheadColor").value<QColor>(), before);
  QTest::mouseClick(&window, Qt::LeftButton, {}, middle);
  settle();
  EXPECT_FALSE(model.autoKey());
  EXPECT_EQ(panel->property("playheadColor").value<QColor>(), before);
}

// Two objects with keys on a track each, opened: one row of `level` on the
// first (at 1, 2 and 4), and one of `level` on the second (at 2).
TEST_F(PhTimelinePanelTest, SeveralKeysAreSelectedMovedAndPasted) {
  PhTimeline tl = timeline->timeline();
  auto tracks = tl.tracks();
  for (const char *name : {"A", "B"}) {
    PhTimelineTrack track;
    track.name = name;
    PhTimelineClip moved;
    for (const double time : {1.0, 2.0, 4.0})
      if (track.name == "A" || time == 2.0)
        moved.animation.setKeyframe("level", "float", 0,
                                    PhKeyframe(time, time));
    track.clips.push_back(moved);
    tracks.push_back(track);
  }
  tl.setTracks(tracks);
  timeline->setTimeline(tl);
  model.refresh();
  settle();
  panel->setProperty("pxPerSec", 120.0);
  for (const int track : {1, 2})
    QMetaObject::invokeMethod(panel.get(), "toggleExpanded",
                              Q_ARG(QVariant, track));
  settle();
  window.grabWindow(); // the rows are put in their places
  // The middles of the two rows.
  const double top = number("toolbarH") + number("rulerH");
  const double lane = number("laneH"), row = number("propH");
  const int a = static_cast<int>(top + 2 * lane + 0.5 * row);
  const int b = static_cast<int>(top + 3 * lane + 1.5 * row);
  using Times = std::vector<double>;
  const auto times = [&](int track) {
    Times out;
    const PhTimeline now = timeline->timeline();
    const auto &clip = now.tracks()[static_cast<size_t>(track)].clips[0];
    for (const PhKeyframe &key :
         clip.animation.tracks()[0].channels()[0].keys())
      out.push_back(std::round(key.time * 1e6) * 1e-6);
    return out;
  };
  const auto selected = [&] {
    return panel->property("selKeys").toList().size();
  };
  const auto click = [&](QPoint at, Qt::KeyboardModifiers modifiers = {}) {
    QTest::mouseClick(&window, Qt::LeftButton, modifiers, at);
    settle();
    window.grabWindow();
  };
  const auto press = [&](Qt::Key key, Qt::KeyboardModifiers modifiers = {}) {
    QTest::keyClick(&window, key, modifiers);
    settle();
    window.grabWindow();
  };
  ASSERT_EQ(times(1), (Times{1.0, 2.0, 4.0}));

  click(at(1.0, a));
  EXPECT_EQ(selected(), 1);
  click(at(2.0, a), Qt::ShiftModifier);
  click(at(2.0, b), Qt::ControlModifier);
  EXPECT_EQ(selected(), 3);
  click(at(2.0, a), Qt::ControlModifier);
  EXPECT_EQ(selected(), 2);
  click(at(4.0, a));
  EXPECT_EQ(selected(), 1);

  // A band over both rows, which moves no playhead.
  const double playhead = model.playhead();
  drag(at(0.8, a - 8), at(2.2, b + 6), Qt::ShiftModifier);
  EXPECT_EQ(selected(), 4) << "with the one there was";
  EXPECT_EQ(model.playhead(), playhead);
  EXPECT_TRUE(panel->property("band").isNull());
  click(at(3.0, a));
  EXPECT_EQ(selected(), 0);
  EXPECT_NEAR(model.playhead(), 3.0, 0.01);
  drag(at(0.8, a - 8), at(2.2, b + 6), Qt::ControlModifier);
  EXPECT_EQ(selected(), 3);

  // Dragged by one of them, all go, and stay selected where they are.
  drag(at(2.0, a), at(2.5, a), Qt::AltModifier);
  window.grabWindow();
  EXPECT_EQ(times(1), (Times{1.5, 2.5, 4.0}));
  EXPECT_EQ(times(2), (Times{2.5}));
  EXPECT_EQ(selected(), 3);
  EXPECT_EQ(number("keysBy"), 0.0);
  // Not farther back than the first can.
  drag(at(2.5, b), at(0.0, b), Qt::AltModifier);
  window.grabWindow();
  EXPECT_EQ(times(1), (Times{0.0, 1.0, 4.0}));
  EXPECT_EQ(times(2), (Times{1.0}));

  // By an end of what they reach over, closer together and farther apart.
  press(Qt::Key_A, Qt::ControlModifier);
  const auto end = [&](const char *name) {
    const QQuickItem *item = box(name);
    return item->mapToScene({item->width() / 2, item->height() / 2}).toPoint();
  };
  ASSERT_TRUE(box("keysLast")->isVisible());
  const QPoint last = end("keysLast");
  drag(last, last - QPoint(240, 0), Qt::AltModifier);
  window.grabWindow();
  EXPECT_EQ(times(1), (Times{0.0, 0.5, 2.0}));
  EXPECT_EQ(times(2), (Times{0.5}));
  EXPECT_EQ(number("keysScale"), 1.0);
  EXPECT_EQ(selected(), 4);
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty())
    EXPECT_TRUE(window.grabWindow().save(file));
  drag(end("keysLast"), last, Qt::AltModifier);
  window.grabWindow();
  EXPECT_EQ(times(1), (Times{0.0, 1.0, 4.0}));
  // The first is at the beginning already.
  drag(end("keysFirst") + QPoint(2, 0), end("keysFirst") - QPoint(100, 0),
       Qt::AltModifier);
  EXPECT_EQ(times(1), (Times{0.0, 1.0, 4.0}));
  EXPECT_EQ(number("keysScale"), 1.0);

  // Put in turn, by a time asked for: again by another, and from the bottom.
  press(Qt::Key_A, Qt::ControlModifier);
  emit model.staggerRequested();
  settle();
  QQuickItem *step = under(window.contentItem(), "staggerStep");
  ASSERT_NE(step, nullptr);
  ASSERT_TRUE(QTest::qWaitFor([&] { return step->hasActiveFocus(); }));
  EXPECT_EQ(step->property("text").toString(), "0.100");
  const auto stagger = [&](const char *seconds) {
    step->setProperty("text", seconds);
    QMetaObject::invokeMethod(under(window.contentItem(), "stagger"),
                              "clicked");
    settle();
  };
  stagger("0.5");
  EXPECT_EQ(times(1), (Times{0.0, 1.0, 4.0}));
  EXPECT_EQ(times(2), (Times{0.5}));
  EXPECT_EQ(selected(), 4);
  step->setProperty("text", "1.5");
  press(Qt::Key_Return);
  EXPECT_EQ(times(2), (Times{1.5}));
  if (const QString file = qEnvironmentVariable("PH_POPUP_IMAGE");
      !file.isEmpty()) {
    QTest::qWait(200);
    EXPECT_TRUE(window.grabWindow().save(file));
  }
  panel->setProperty("staggerUpwards", true);
  stagger("1");
  EXPECT_EQ(times(1), (Times{1.0, 2.0, 5.0}));
  EXPECT_EQ(times(2), (Times{0.0}));
  panel->setProperty("staggerUpwards", false);
  stagger("nothing");
  EXPECT_EQ(times(2), (Times{0.0}));
  press(Qt::Key_Escape);
  ASSERT_TRUE(QTest::qWaitFor([&] { return panel->hasActiveFocus(); }));
  for (int i = 0; i < 3; ++i)
    PhEngine::instance().findSubsystem<PhCommandServer>()->undo();
  settle();
  model.refresh();
  settle();
  window.grabWindow();
  EXPECT_EQ(times(1), (Times{0.0, 1.0, 4.0}));
  EXPECT_EQ(times(2), (Times{1.0}));

  // Copied and pasted at the playhead, each onto its own; what is selected
  // then is what was pasted. The tracks animate nothing here, so they are
  // pasted one track at a time.
  click(at(0.0, a));
  EXPECT_EQ(selected(), 1) << "of several, the one clicked on";
  click(at(1.0, a), Qt::ShiftModifier);
  press(Qt::Key_C, Qt::ControlModifier);
  model.setPlayhead(6.0);
  press(Qt::Key_V, Qt::ControlModifier);
  EXPECT_EQ(times(1), (Times{0.0, 1.0, 4.0, 6.0, 7.0}));
  EXPECT_EQ(selected(), 2);
  press(Qt::Key_X, Qt::ControlModifier);
  EXPECT_EQ(times(1), (Times{0.0, 1.0, 4.0}));
  EXPECT_EQ(selected(), 0);
  click(at(3.0, b));
  press(Qt::Key_V, Qt::ControlModifier);
  EXPECT_EQ(times(2), (Times{1.0, 3.0, 4.0})) << "onto the track clicked on";

  press(Qt::Key_A, Qt::ControlModifier);
  EXPECT_EQ(selected(), 6);
  press(Qt::Key_Escape);
  EXPECT_EQ(selected(), 0);
  press(Qt::Key_A, Qt::ControlModifier);
  press(Qt::Key_Delete);
  EXPECT_TRUE(times(1).empty());
  EXPECT_TRUE(times(2).empty());
}

TEST_F(PhTimelinePanelTest, SeveralKeysAreSelectedAndMovedInTheGraph) {
  PhTimeline tl = timeline->timeline();
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation, "Moved");
  PhTimelineClip moved;
  for (const double time : {1.0, 2.0, 4.0})
    moved.animation.setKeyframe("level", "float", 0, PhKeyframe(time, time));
  track.clips.push_back(moved);
  timeline->setTimeline(tl);
  model.refresh();
  settle();
  panel->setProperty("pxPerSec", 120.0);
  panel->setProperty("selTrack", 1);
  panel->setProperty("graphMode", true);
  settle();
  QQuickItem *graph = box("graphView");
  ASSERT_NE(graph, nullptr);
  const auto place = [&](double time, double value) {
    QVariant x, y;
    QMetaObject::invokeMethod(graph, "xAt", Q_RETURN_ARG(QVariant, x),
                              Q_ARG(QVariant, time));
    QMetaObject::invokeMethod(graph, "yAt", Q_RETURN_ARG(QVariant, y),
                              Q_ARG(QVariant, value));
    return graph->mapToScene({x.toDouble(), y.toDouble()}).toPoint();
  };
  const auto keys = [&] {
    return timeline->timeline()
        .tracks()[1]
        .clips[0]
        .animation.tracks()[0]
        .channels()[0]
        .keys();
  };
  const auto press = [&](QPoint at) {
    QTest::mousePress(&window, Qt::LeftButton, {}, at);
  };
  const auto moveTo = [&](QPoint at, Qt::KeyboardModifiers modifiers) {
    QMouseEvent move(QEvent::MouseMove, at, window.mapToGlobal(at),
                     Qt::NoButton, Qt::LeftButton, modifiers);
    QCoreApplication::sendEvent(&window, &move);
  };
  const auto release = [&](QPoint at, Qt::KeyboardModifiers modifiers) {
    QTest::mouseRelease(&window, Qt::LeftButton, modifiers, at);
    settle();
  };
  drag(place(0.5, 0.9), place(2.5, 2.5), Qt::ShiftModifier);
  EXPECT_EQ(panel->property("selKeys").toList().size(), 2);
  // In time alone, straight along or with Shift; and in value alone.
  drag(place(1.0, 1.0), place(1.5, 1.0), Qt::AltModifier);
  drag(place(1.5, 1.0), place(2.0, 1.4), Qt::AltModifier | Qt::ShiftModifier);
  EXPECT_EQ(panel->property("selKeys").toList().size(), 1)
      << "pressed with Shift, it is taken out";
  drag(place(0.5, 0.9), place(3.0, 2.5), Qt::ShiftModifier);
  ASSERT_EQ(panel->property("selKeys").toList().size(), 2);
  press(place(1.5, 1.0));
  moveTo(place(2.0, 1.4), Qt::AltModifier | Qt::ShiftModifier);
  release(place(2.0, 1.4), Qt::AltModifier | Qt::ShiftModifier);
  ASSERT_EQ(keys().size(), 3u);
  EXPECT_NEAR(keys()[0].time, 2.0, 0.01);
  EXPECT_NEAR(keys()[1].time, 3.0, 0.01);
  EXPECT_EQ(keys()[0].value, 1.0);
  EXPECT_EQ(keys()[1].value, 2.0);
  EXPECT_EQ(panel->property("selKeys").toList().size(), 2);
  // Both by as much as the one held, and one step to undo.
  press(place(3.0, 2.0));
  const QPoint up = place(3.0, 3.0);
  moveTo(up, {});
  EXPECT_NEAR(panel->property("keysUp").toMap()["by"].toDouble(), 1.0, 0.05);
  if (const QString file = qEnvironmentVariable("PH_DRAG_IMAGE");
      !file.isEmpty()) {
    QTest::qWait(50);
    EXPECT_TRUE(window.grabWindow().save(file));
  }
  release(up, {});
  EXPECT_TRUE(panel->property("keysUp").isNull());
  EXPECT_NEAR(keys()[0].value, 2.0, 0.05);
  EXPECT_NEAR(keys()[1].value, 3.0, 0.05);
  EXPECT_EQ(keys()[2].value, 4.0);
  EXPECT_NEAR(keys()[0].time, 2.0, 0.01);
  EXPECT_EQ(panel->property("selKeys").toList().size(), 2);
  const auto undo = [&] {
    PhEngine::instance().findSubsystem<PhCommandServer>()->undo();
    settle();
    model.refresh();
    settle();
  };
  // Aslant, both.
  drag(place(2.0, 2.0), place(1.5, 3.0), Qt::AltModifier);
  EXPECT_NEAR(keys()[0].time, 1.5, 0.01);
  EXPECT_NEAR(keys()[1].value, 4.0, 0.1);
  undo();
  EXPECT_NEAR(keys()[0].time, 2.0, 0.01);
  EXPECT_NEAR(keys()[1].value, 3.0, 0.05);
  undo();
  EXPECT_EQ(keys()[1].value, 2.0);
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty()) {
    QTest::qWait(50);
    EXPECT_TRUE(window.grabWindow().save(file));
  }
  // One alone in value too.
  QTest::mouseClick(&window, Qt::LeftButton, {}, place(3.0, 2.0));
  settle();
  EXPECT_EQ(panel->property("selKeys").toList().size(), 1);
  drag(place(3.0, 2.0), place(3.0, 3.0), Qt::AltModifier);
  EXPECT_NEAR(keys()[1].value, 3.0, 0.1);
}

// A closed track shows its keys on its clip, those of all its properties at one
// time as one.
TEST_F(PhTimelinePanelTest, AClosedTracksKeysAreSelectedAndMovedTogether) {
  PhTimeline tl = timeline->timeline();
  auto tracks = tl.tracks();
  for (const char *name : {"A", "B"}) {
    PhTimelineTrack track;
    track.name = name;
    PhTimelineClip moved;
    moved.duration = 6.0;
    for (const char *path : {"level", "width"})
      for (const double time : {1.0, 2.0})
        moved.animation.setKeyframe(path, "float", 0, PhKeyframe(time, time));
    moved.animation.setKeyframe("width", "float", 0, PhKeyframe(4.0, 1.0));
    track.clips.push_back(moved);
    tracks.push_back(track);
  }
  tl.setTracks(tracks);
  timeline->setTimeline(tl);
  model.refresh();
  settle();
  panel->setProperty("pxPerSec", 120.0);
  settle();
  window.grabWindow();
  using Times = std::vector<double>;
  const auto times = [&](int track, size_t property) {
    Times out;
    const PhTimeline now = timeline->timeline();
    const auto &clip = now.tracks()[static_cast<size_t>(track)].clips[0];
    for (const PhKeyframe &key :
         clip.animation.tracks()[property].channels()[0].keys())
      out.push_back(std::round(key.time * 1e6) * 1e-6);
    return out;
  };
  const auto selected = [&] {
    return panel->property("selKeys").toList().size();
  };
  const auto click = [&](QPoint at, Qt::KeyboardModifiers modifiers = {}) {
    QTest::mouseClick(&window, Qt::LeftButton, modifiers, at);
    settle();
    window.grabWindow();
  };
  const auto keyY = [&](int lane) {
    return static_cast<int>(number("toolbarH") + number("rulerH") +
                            lane * number("laneH") + number("closedKeyY"));
  };
  const auto open = [&](int track) {
    const QVariantList closed = panel->property("closedLanes").toList();
    return std::ranges::none_of(closed, [&](const QVariant &lane) {
      return lane.toMap()["track"].toInt() == track;
    });
  };
  click(at(1.0, keyY(1)));
  EXPECT_EQ(selected(), 2) << "of both properties";
  EXPECT_EQ(panel->property("selClip").toInt(), -1);
  click(at(4.0, keyY(2)), Qt::ControlModifier);
  EXPECT_EQ(selected(), 3);
  click(at(1.0, keyY(1)), Qt::ControlModifier);
  EXPECT_EQ(selected(), 1);
  // Between them, and over them, it is the clip.
  click(at(3.0, keyY(1)));
  EXPECT_EQ(selected(), 0);
  EXPECT_EQ(panel->property("selClip").toInt(), 0);
  click(at(1.0, laneY(1) - 6));
  EXPECT_EQ(selected(), 0);

  // A band alone has the track of its keys selected, and its curves in the
  // graph: that there is when it is one of them, else the first.
  const auto track = [&] { return panel->property("selTrack").toInt(); };
  const auto curves = [&] {
    panel->setProperty("graphMode", true);
    settle();
    const auto shown = box("graphView")->property("curves").toList().size();
    panel->setProperty("graphMode", false);
    settle();
    return shown;
  };
  const auto unselect = [&] {
    QMetaObject::invokeMethod(panel.get(), "select", Q_ARG(QVariant, -1),
                              Q_ARG(QVariant, -1));
    settle();
  };
  unselect();
  EXPECT_EQ(curves(), 0);
  drag(at(0.5, laneY(2)), at(2.4, keyY(2)), Qt::ShiftModifier);
  EXPECT_EQ(track(), 2);
  EXPECT_EQ(curves(), 2) << "level and width";
  drag(at(0.5, laneY(1)), at(2.4, keyY(1)), Qt::ShiftModifier);
  EXPECT_EQ(track(), 2) << "some are still its";
  EXPECT_EQ(selected(), 8);
  unselect();
  QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
  EXPECT_EQ(track(), 1);
  // A property without any of them gives way to those that have some.
  unselect();
  panel->setProperty("selTrack", 2);
  panel->setProperty("selProp", QVariantMap{{"track", 2}, {"path", "level"}});
  drag(at(3.5, laneY(2)), at(4.4, keyY(2)), Qt::ShiftModifier);
  EXPECT_EQ(selected(), 1) << "of width";
  EXPECT_EQ(track(), 2);
  EXPECT_EQ(curves(), 2);
  unselect();
  drag(at(0.5, laneY(2)), at(0.7, keyY(2)), Qt::ShiftModifier);
  EXPECT_EQ(track(), -1) << "over no key";

  // A band begins on a clip too, and the clip stays.
  drag(at(0.5, laneY(1)), at(2.4, keyY(2)), Qt::ShiftModifier);
  EXPECT_EQ(selected(), 8);
  EXPECT_EQ(timeline->timeline().tracks()[1].clips[0].start, 0.0);
  drag(at(2.0, keyY(1)), at(2.5, keyY(1)), Qt::AltModifier);
  for (const int track : {1, 2}) {
    EXPECT_EQ(times(track, 0), (Times{1.5, 2.5}));
    EXPECT_EQ(times(track, 1), (Times{1.5, 2.5, 4.0}));
  }
  EXPECT_EQ(selected(), 8);
  EXPECT_FALSE(open(1)) << "it stays closed";
  // Past the end of its clip, that reaches as far.
  click(at(4.0, keyY(2)));
  drag(at(4.0, keyY(2)), at(6.5, keyY(2)), Qt::AltModifier);
  EXPECT_NEAR(timeline->timeline().tracks()[2].clips[0].duration, 6.5, 1e-6);
  EXPECT_EQ(timeline->timeline().tracks()[1].clips[0].duration, 6.0);
  EXPECT_EQ(selected(), 1);
  window.grabWindow();
  QTest::qWait(50);
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty())
    EXPECT_TRUE(window.grabWindow().save(file));

  QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
  EXPECT_EQ(selected(), 10);

  // All of them opened at once, and closed.
  QQuickItem *all = box("expandAll");
  ASSERT_NE(all, nullptr);
  QMetaObject::invokeMethod(all, "clicked");
  settle();
  for (const int track : {1, 2})
    EXPECT_TRUE(open(track));
  EXPECT_EQ(selected(), 10) << "the same keys on their rows";
  EXPECT_TRUE(panel->property("closedLanes").toList().isEmpty());
  QMetaObject::invokeMethod(panel.get(), "toggleExpanded", Q_ARG(QVariant, 1));
  settle();
  QMetaObject::invokeMethod(all, "clicked");
  settle();
  EXPECT_TRUE(open(1)) << "one was closed";
  EXPECT_TRUE(open(2));
  QMetaObject::invokeMethod(all, "clicked");
  settle();
  EXPECT_EQ(panel->property("closedLanes").toList().size(), 2);
}

TEST_F(PhTimelinePanelTest, AMotionIsPickedFromItsMenuAndSelected) {
  PhNode3d *cube = scene->createNode("Cube");
  model.addTrack(PhTimelineTrackKind::Animation, "Moves");
  settle();
  model.setTrackTarget(1, QString::fromStdString(cube->id()));
  settle();
  QQuickItem *button = box("motion");
  ASSERT_NE(button, nullptr);
  EXPECT_TRUE(button->isVisible());
  EXPECT_TRUE(button->isEnabled());
  panel->setProperty("selTrack", 1);
  settle();
  QMetaObject::invokeMethod(button, "clicked");
  settle();
  auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  ASSERT_NE(menu, nullptr);
  const auto under = [](const QMenu &of, const QString &text) -> QAction * {
    for (QAction *action : of.actions())
      if (action->text() == text)
        return action;
    return nullptr;
  };
  EXPECT_NE(under(*menu, "On Cube"), nullptr);
  QAction *in = under(*menu, "In");
  ASSERT_TRUE(in && in->menu());
  EXPECT_EQ(under(*in->menu(), "Fade"), nullptr) << "a node has no opacity";
  QAction *pop = under(*in->menu(), "Pop");
  ASSERT_NE(pop, nullptr);
  // By the mouse, as it is picked.
  QTest::mouseClick(menu, Qt::LeftButton, {},
                    menu->actionGeometry(in).center());
  ASSERT_TRUE(QTest::qWaitFor([&] { return in->menu()->isVisible(); }));
  QTest::mouseMove(in->menu(), in->menu()->actionGeometry(pop).center());
  QTest::mouseClick(in->menu(), Qt::LeftButton, {},
                    in->menu()->actionGeometry(pop).center());
  settle();
  EXPECT_EQ(QApplication::activePopupWidget(), nullptr);
  EXPECT_EQ(panel->property("selKeys").toList().size(), 2);
  EXPECT_FALSE(timeline->timeline().tracks()[1].clips.empty());
}

// Those of a text go one after the other, where there is more than one.
TEST_F(PhTimelinePanelTest, AMotionOfLettersIsPickedForAText) {
  auto composite = std::make_shared<PhSceneComposite>();
  auto *layer = composite->createLayer("Title");
  auto text = std::make_shared<PhTextLayerComponent>();
  layer->addComponent(text);
  text->setText("Two Words");
  auto own = std::make_shared<PhTimelineLayerComponent>();
  own->setAutoPlay(false);
  layer->addComponent(own);
  const std::string name = std::string(sceneName) + " text";
  ASSERT_TRUE(scenes->registerScene(name, composite));
  runtime = scenes->findRuntimeForSceneId(composite->id());
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, composite->id(),
                 std::vector<std::string>{layer->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  settle();
  model.showMotionMenu(-1);
  settle();
  auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  ASSERT_NE(menu, nullptr);
  const auto under = [](const QMenu &of, const QString &text) -> QAction * {
    for (QAction *action : of.actions())
      if (action->text() == text)
        return action;
    return nullptr;
  };
  EXPECT_NE(under(*menu, "In"), nullptr) << "all of it is a layer as any";
  QAction *letters = under(*menu, "Letter by Letter");
  QAction *words = under(*menu, "Word by Word");
  QAction *lines = under(*menu, "Line by Line");
  ASSERT_TRUE(letters && letters->menu() && words && words->menu() && lines);
  EXPECT_TRUE(words->isEnabled());
  EXPECT_FALSE(lines->isEnabled()) << "there is one";
  EXPECT_NE(under(*letters->menu(), "Type"), nullptr);
  EXPECT_EQ(under(*words->menu(), "Type"), nullptr);
  QAction *rise = under(*words->menu(), "Rise In");
  ASSERT_NE(rise, nullptr);
  rise->trigger();
  menu->close();
  settle();
  const auto *animator = layer->getComponent<PhTextAnimatorLayerComponent>();
  ASSERT_NE(animator, nullptr);
  EXPECT_EQ(animator->unit(), PhTextAnimatorLayerComponent::Unit::Words);
  EXPECT_EQ(panel->property("selKeys").toList().size(), 2);
  scenes->unregisterScene(name);
}

// Of hundreds of tracks there are rows for those in sight, and what is done on
// one goes on where it is scrolled to.
TEST_F(PhTimelinePanelTest, HundredsOfTracksHaveRowsWhereTheyAreSeen) {
  constexpr int kCount = 300;
  PhTimeline tl = timeline->timeline();
  auto tracks = tl.tracks();
  for (int i = 1; i <= kCount; ++i) {
    PhTimelineTrack track;
    track.name = "Track " + std::to_string(i);
    PhTimelineClip moved;
    moved.duration = 6.0;
    for (const char *path : {"level", "width"})
      for (const double time : {1.0, 2.0})
        moved.animation.setKeyframe(path, "float", 0, PhKeyframe(time, time));
    track.clips.push_back(moved);
    tracks.push_back(track);
  }
  tl.setTracks(tracks);
  timeline->setTimeline(tl);
  model.refresh();
  settle();
  panel->setProperty("pxPerSec", 120.0);
  const auto scrollBy = [&](double dy) {
    QMetaObject::invokeMethod(panel.get(), "scrollBy", Q_ARG(QVariant, 0),
                              Q_ARG(QVariant, dy));
    settle();
    window.grabWindow();
  };
  const auto lane = [&](int track) {
    return box("lane" + QString::number(track));
  };
  const auto lanes = [&] {
    int count = 0;
    for (int track = 0; track <= kCount; ++track)
      count += lane(track) != nullptr;
    return count;
  };
  const auto middleOf = [&](int track) {
    const QPointF top = lane(track)->mapToScene({0.0, 0.0});
    return static_cast<int>(top.y() + number("laneH") / 2.0);
  };
  const double end = 1e6;
  window.grabWindow();
  EXPECT_NE(lane(0), nullptr);
  EXPECT_LT(lanes(), 12);

  // At the end it is the last ones, and they are those that are clicked on.
  scrollBy(end);
  ASSERT_NE(lane(kCount), nullptr);
  EXPECT_EQ(lane(0), nullptr);
  EXPECT_LT(lanes(), 12);
  const int row = middleOf(kCount - 2);
  QTest::mouseClick(&window, Qt::LeftButton, {}, {100, row});
  settle();
  EXPECT_EQ(panel->property("selTrack").toInt(), kCount - 2);
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty())
    EXPECT_TRUE(window.grabWindow().save(file));

  // A clip that is dragged stays in hand though its lane goes out of sight.
  const auto start = [&](int track) {
    return timeline->timeline()
        .tracks()[static_cast<size_t>(track)]
        .clips[0]
        .start;
  };
  const auto moveTo = [&](QPoint to) {
    QMouseEvent move(QEvent::MouseMove, to, window.mapToGlobal(to),
                     Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
    QCoreApplication::sendEvent(&window, &move);
  };
  QTest::mousePress(&window, Qt::LeftButton, Qt::AltModifier, at(3.0, row - 6));
  moveTo(at(3.5, row - 6));
  scrollBy(-end);
  EXPECT_NE(lane(kCount - 2), nullptr);
  EXPECT_LT(lanes(), 12);
  moveTo(at(4.0, row - 6));
  QTest::mouseRelease(&window, Qt::LeftButton, Qt::AltModifier,
                      at(4.0, row - 6));
  settle();
  EXPECT_NEAR(start(kCount - 2), 1.0, 0.01);
  QMetaObject::invokeMethod(panel.get(), "select", Q_ARG(QVariant, -1),
                            Q_ARG(QVariant, -1));
  settle();
  EXPECT_EQ(lane(kCount - 2), nullptr) << "let go, it is not kept";

  // A band goes on over the rows that are scrolled in.
  const int first = middleOf(1);
  QTest::mousePress(&window, Qt::LeftButton, Qt::ShiftModifier, at(0.5, first));
  moveTo(at(2.5, first + 20));
  scrollBy(300.0);
  moveTo(at(2.5, first + 21));
  QTest::mouseRelease(&window, Qt::LeftButton, Qt::ShiftModifier,
                      at(2.5, first + 21));
  settle();
  EXPECT_GE(panel->property("selKeys").toList().size(), 4 * 10);
  EXPECT_LT(lanes(), 13);

  // Opened, each is where the ones before it leave it.
  scrollBy(-end);
  QMetaObject::invokeMethod(panel.get(), "setAllExpanded",
                            Q_ARG(QVariant, true));
  settle();
  scrollBy(end);
  ASSERT_NE(lane(kCount), nullptr);
  EXPECT_LT(lanes(), 7);
  EXPECT_EQ(lane(kCount)->y(),
            kCount * number("laneH") + (kCount - 1) * 2.0 * number("propH"))
      << "the first has no properties";

  // One is named out of sight, as the last is when it is made.
  scrollBy(-end);
  emit model.trackRenameRequested(kCount);
  settle();
  EXPECT_NE(lane(kCount), nullptr);
  EXPECT_EQ(panel->property("renamingTrack").toInt(), kCount);
  panel->setProperty("renamingTrack", -1);

  // Most of them gone, what is left is in sight.
  scrollBy(end);
  tl.setTracks({tracks.begin(), tracks.begin() + 3});
  timeline->setTimeline(tl);
  model.refresh();
  settle();
  window.grabWindow();
  EXPECT_EQ(lanes(), 3);
  EXPECT_GE(lane(0)->mapToScene({0.0, 0.0}).y(),
            number("toolbarH") + number("rulerH"));
}

// What only moves the playhead makes nothing of the tracks again.
TEST_F(PhTimelinePanelTest, TheTracksStayAsItIsScrubbedAndPlayed) {
  const int tracks = model.tracksRevision();
  const int candidates = model.candidatesRevision();
  int changes = 0;
  QObject::connect(&model, &PhTimelineModel::changed, &model,
                   [&] { ++changes; });
  model.setPlayhead(2.0);
  settle();
  EXPECT_DOUBLE_EQ(timeline->time(), 2.0);
  model.refresh();
  settle();
  runtime->start();
  model.play();
  settle();
  EXPECT_TRUE(model.playing());
  timeline->setTime(3.0);
  model.follow();
  settle();
  EXPECT_NEAR(model.playhead(), 3.0, 0.5);
  model.pause();
  settle();
  EXPECT_FALSE(model.playing());
  EXPECT_GE(changes, 4);
  EXPECT_EQ(model.tracksRevision(), tracks);
  EXPECT_EQ(model.candidatesRevision(), candidates);

  model.renameTrack(0, "Cues");
  settle();
  EXPECT_NE(model.tracksRevision(), tracks);
  EXPECT_EQ(model.candidatesRevision(), candidates);
  // Of one channel alone: its curve is another, its keys are where they were.
  PhTimeline tl = timeline->timeline();
  auto &moved = tl.addTrack(PhTimelineTrackKind::Animation, "Moved");
  moved.clips.emplace_back();
  const auto put = [&](PhTweenEasing easing) {
    for (const int channel : {0, 1})
      for (const double time : {0.0, 1.0}) {
        PhKeyframe key(time, time, PhKeyInterp::Eased);
        key.ease.easing = channel == 1 ? easing : PhTweenEasing::Linear;
        tl.track(1).clips[0].animation.setKeyframe("place", "Vector2f", channel,
                                                   key);
      }
    timeline->setTimeline(tl);
    model.refresh();
    settle();
    return model.curvesOf(1, "place", 1);
  };
  const QVariantList straight = put(PhTweenEasing::Linear);
  const int before = model.tracksRevision();
  ASSERT_EQ(straight.size(), 1);
  EXPECT_NE(put(PhTweenEasing::EaseInQuad), straight);
  EXPECT_NE(model.tracksRevision(), before);
  EXPECT_TRUE(model.curvesOf(1, "place", 2).isEmpty());
  EXPECT_TRUE(model.curvesOf(7, "place", 0).isEmpty());
  scene->createNode("New");
  model.refresh();
  settle();
  EXPECT_NE(model.candidatesRevision(), candidates);
  runtime->stop();
}
