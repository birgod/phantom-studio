#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "pianoroll/PhPianoRollModel.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <audio/PhNoteClip.hpp>
#include <command/PhCommandServer.hpp>
#include <resource/audio/PhNoteClipResource.hpp>

#include <QClipboard>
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

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

// The panel as the editor shows it, on a clip of two bars.
class PhPianoRollPanelTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    commands = PhEngine::instance().findSubsystem<PhCommandServer>();
    ASSERT_NE(commands, nullptr);
    model.setCommandServer(commands);
    PhNoteClip notes;
    notes.trackNames = {"Keys", "Bass"};
    notes.notes = {{0.0, 1.0, 60, 0.5f, 1, 0},
                   {2.0, 1.0, 64, 0.5f, 1, 0},
                   {4.0, 1.0, 55, 0.5f, 2, 1}};
    notes.length = 8.0;
    clip = std::make_shared<PhNoteClipResource>();
    clip->load();
    clip->setNotes(phWriteNoteText(notes));
    model.setClip(clip);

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
    engine.rootContext()->setContextProperty("pianoRollModel", &model);
    QQmlComponent component(&engine,
                            QUrl("qrc:/src/pianoroll/PianoRollPanel.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    panel.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(panel, nullptr) << component.errorString().toStdString();
    panel->setParentItem(window.contentItem());
    panel->setSize({1200, 420});
    window.resize(1200, 420);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    settle();
  }
  void TearDown() override {
    panel.reset();
    commands->clear();
  }

  void settle() {
    for (int i = 0; i < 3; ++i)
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
  double number(const char *property) const {
    return panel->property(property).toDouble();
  }
  // Where a place in the music is in the window: the middle of the key.
  QPoint at(double quarter, int key) const {
    const QQuickItem *view = box("view");
    return view
        ->mapToScene({quarter * number("pxPerQuarter") -
                          view->property("contentX").toDouble(),
                      (127.5 - key) * number("rowH") -
                          view->property("contentY").toDouble()})
        .toPoint();
  }
  void drag(QPoint from, QPoint to, Qt::KeyboardModifiers modifiers = {}) {
    QTest::mousePress(&window, Qt::LeftButton, modifiers, from);
    dragOn(from, to, modifiers);
  }
  void dragOn(QPoint from, QPoint to, Qt::KeyboardModifiers modifiers = {}) {
    for (const QPoint &p : {(from + to) / 2, to}) {
      QMouseEvent move(QEvent::MouseMove, p, window.mapToGlobal(p),
                       Qt::NoButton, Qt::LeftButton, modifiers);
      QCoreApplication::sendEvent(&window, &move);
    }
    QTest::mouseRelease(&window, Qt::LeftButton, modifiers, to);
    settle();
  }
  void key(Qt::Key key, Qt::KeyboardModifiers modifiers = {}) {
    QTest::keyClick(&window, key, modifiers);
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
  const PhNoteClip::Note &note(size_t index) const {
    held = clip->clip();
    return held->notes.at(index);
  }

  PhCommandServer *commands = nullptr;
  std::shared_ptr<PhNoteClipResource> clip;
  mutable std::shared_ptr<const PhNoteClip> held;
  PhTheme theme;
  PhPianoRollModel model;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> panel;
};

} // namespace

TEST_F(PhPianoRollPanelTest, ANoteIsWrittenMovedAndMadeLonger) {
  // Pressed twice between two lines, and drawn on to the next beat.
  const QPoint from = at(1.05, 62), to = at(1.98, 62);
  QTest::mouseClick(&window, Qt::LeftButton, {}, from);
  QTest::mouseDClick(&window, Qt::LeftButton, {}, from);
  settle();
  ASSERT_EQ(clip->noteCount(), 4);
  EXPECT_EQ(note(1).quarter, 1.0);
  EXPECT_EQ(note(1).number, 62);
  EXPECT_EQ(note(1).length, 0.25);
  EXPECT_EQ(note(1).track, 0);
  EXPECT_EQ(model.selection(), QVariantList{1});
  // By its edge, to where the mouse is let go.
  drag(at(1.24, 62), to);
  EXPECT_EQ(note(1).length, 1.0);
  // By its middle: a beat and a bit on, and two keys up.
  drag(at(1.5, 62), at(2.55, 64));
  EXPECT_EQ(note(1).quarter, 2.0);
  EXPECT_EQ(note(1).number, 64);
  EXPECT_EQ(note(1).length, 1.0);
  EXPECT_EQ(model.selection(), QVariantList{1});
  // Each was one step.
  commands->undo();
  settle();
  EXPECT_EQ(note(1).number, 62);
  EXPECT_TRUE(model.selection().isEmpty());
  commands->undo();
  EXPECT_EQ(note(1).length, 0.25);
  commands->undo();
  settle();
  EXPECT_EQ(clip->noteCount(), 3);
  EXPECT_EQ(model.notes().size(), 3);
  commands->redo();
  EXPECT_EQ(clip->noteCount(), 4);
}

TEST_F(PhPianoRollPanelTest, WithDrawOnOnePressWrites) {
  key(Qt::Key_B);
  drag(at(3.05, 70), at(3.9, 70));
  ASSERT_EQ(clip->noteCount(), 4);
  EXPECT_EQ(note(2).quarter, 3.0);
  EXPECT_NEAR(note(2).length, 1.0, 1e-9);
  // Off the grid with Alt; the next is as long as the last.
  drag(at(6.1, 72), at(6.1, 72), Qt::AltModifier);
  ASSERT_EQ(clip->noteCount(), 5);
  EXPECT_NEAR(note(4).quarter, 6.1, 0.02);
  EXPECT_NEAR(note(4).length, 1.0, 1e-9);
}

TEST_F(PhPianoRollPanelTest, OnlyTheTrackThatIsShownIsWrittenIn) {
  drag(at(0.0, 70) + QPoint(1, 0), at(7.0, 50)); // around all
  EXPECT_EQ(model.selection(), (QVariantList{0, 1}));
  key(Qt::Key_Up, Qt::ShiftModifier);
  EXPECT_EQ(note(0).number, 72);
  EXPECT_EQ(note(1).number, 76);
  EXPECT_EQ(note(2).number, 55);
  key(Qt::Key_D, Qt::ControlModifier);
  ASSERT_EQ(clip->noteCount(), 5);
  EXPECT_EQ(note(2).quarter, 3.0);
  key(Qt::Key_Delete);
  EXPECT_EQ(clip->noteCount(), 3);
  // The other, now.
  panel->setProperty("track", 1);
  settle();
  key(Qt::Key_A, Qt::ControlModifier);
  EXPECT_EQ(model.selection(), QVariantList{2});
  key(Qt::Key_Left);
  EXPECT_EQ(note(2).quarter, 3.75);
  EXPECT_EQ(note(2).channel, 2);
}

TEST_F(PhPianoRollPanelTest, TheBarsBelowAreHowLoudTheyAre) {
  const QQuickItem *lane = box("velocities");
  const QPoint bar =
      lane->mapToScene({2.0 * number("pxPerQuarter") + 1, 40}).toPoint();
  drag(bar, bar - QPoint(0, 10));
  EXPECT_NEAR(note(1).velocity, 0.7f, 1e-4);
  EXPECT_EQ(note(0).velocity, 0.5f);
}

TEST_F(PhPianoRollPanelTest, TheBarsBelowMayBeHowLikelyTheyAre) {
  const QQuickItem *lane = box("velocities");
  const auto click = [&](const QString &name) {
    const QQuickItem *item = box(name);
    ASSERT_NE(item, nullptr) << name.toStdString();
    QTest::mouseClick(&window, Qt::LeftButton, {},
                      item->mapToScene({8, item->height() / 2}).toPoint());
    settle();
  };
  const QPoint bar =
      lane->mapToScene({2.0 * number("pxPerQuarter") + 1, 20}).toPoint();
  click("lane-chance");
  EXPECT_EQ(panel->property("lane").toString(), "chance");
  drag(bar, bar + QPoint(0, 20));
  EXPECT_NEAR(note(1).chance, 0.6f, 1e-4);
  EXPECT_EQ(note(1).velocity, 0.5f);
  click("lane-range");
  drag(bar, bar + QPoint(0, 10));
  EXPECT_NEAR(note(1).velocityRange, -0.2f, 1e-4);
  EXPECT_NEAR(note(1).chance, 0.6f, 1e-4);
  EXPECT_EQ(note(0).chance, 1.0f);
}

TEST_F(PhPianoRollPanelTest, OnlyTheNotesOfAScaleAreShown) {
  EXPECT_EQ(panel->property("rows").toList().size(), 128);
  panel->setProperty("scaleRoot", 0);
  panel->setProperty("scale", 1); // C major
  settle();
  const auto rows = [&] { return panel->property("rows").toList(); };
  EXPECT_EQ(rows().size(), 75);
  EXPECT_FALSE(rows().contains(61));
  // One that is not in it, but played.
  model.setSelection({0});
  model.moveNotes(0.0, 1);
  settle();
  EXPECT_EQ(rows().size(), 76);
  EXPECT_TRUE(rows().contains(61));
  // Written in a row: the note that the row is.
  const auto row = [&](double quarter, int key) {
    const QQuickItem *view = box("view");
    return view
        ->mapToScene(
            {quarter * number("pxPerQuarter") -
                 view->property("contentX").toDouble(),
             (static_cast<double>(rows().indexOf(key)) + 0.5) * number("rowH") -
                 view->property("contentY").toDouble()})
        .toPoint();
  };
  key(Qt::Key_B);
  drag(row(3.05, 65), row(3.05, 65));
  ASSERT_EQ(clip->noteCount(), 4);
  EXPECT_EQ(note(2).number, 65);
  // Up two rows: A and B.
  drag(row(3.1, 65), row(3.1, 69));
  EXPECT_EQ(note(2).number, 69);
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty()) {
    QTest::qWait(200);
    EXPECT_TRUE(window.grabWindow().save(file + ".scale.png"));
  }
  panel->setProperty("scale", 0);
  settle();
  EXPECT_EQ(rows().size(), 128);
}

TEST_F(PhPianoRollPanelTest, NotesAreCopiedCutAndPasted) {
  model.setSelection({0, 1});
  key(Qt::Key_C, Qt::ControlModifier);
  EXPECT_EQ(clip->noteCount(), 3);
  // To where the mouse is: the second beat of the next bar.
  QTest::mouseMove(&window, at(5.1, 62));
  settle();
  key(Qt::Key_V, Qt::ControlModifier);
  ASSERT_EQ(clip->noteCount(), 5);
  EXPECT_EQ(note(3).quarter, 5.0);
  EXPECT_EQ(note(3).number, 60);
  EXPECT_EQ(note(4).quarter, 7.0);
  EXPECT_EQ(model.selection(), (QVariantList{3, 4}));
  key(Qt::Key_X, Qt::ControlModifier);
  EXPECT_EQ(clip->noteCount(), 3);
  panel->setProperty("track", 1);
  settle();
  EXPECT_TRUE(model.pasteNotes(1, 0.0));
  EXPECT_EQ(clip->noteCount(), 5);
  EXPECT_EQ(note(1).track, 1);
  EXPECT_EQ(note(1).channel, 2);
  QGuiApplication::clipboard()->setText("a note 1 2 3\nand more");
  EXPECT_FALSE(model.pasteNotes(0, 0.0));
  EXPECT_EQ(clip->noteCount(), 5);
}

TEST_F(PhPianoRollPanelTest, WhatIsTypedIsOfTheWholeClip) {
  type("bars", "3");
  EXPECT_EQ(model.length(), 12.0);
  type("signature", "3/4");
  EXPECT_EQ(clip->timeSignature(), "3/4");
  type("signature", "3/5");
  EXPECT_EQ(clip->timeSignature(), "3/4");
  EXPECT_EQ(box("signature")->property("text").toString(), "3/4");
  type("tempo", "97.5");
  EXPECT_EQ(clip->tempo(), 97.5);
  if (const QString file = qEnvironmentVariable("PH_PANEL_IMAGE");
      !file.isEmpty()) {
    key(Qt::Key_A, Qt::ControlModifier);
    QTest::qWait(200);
    EXPECT_TRUE(window.grabWindow().save(file));
  }
}

// One that goes away, and one that has nothing in it yet.
TEST_F(PhPianoRollPanelTest, AnAssetThatIsGoneIsNotShown) {
  clip = std::make_shared<PhNoteClipResource>();
  clip->load();
  model.setClip(clip);
  settle();
  EXPECT_TRUE(model.notes().isEmpty());
  model.addNote(0, 0.0, 1.0, 60, 0.8);
  EXPECT_EQ(clip->noteCount(), 1);
  EXPECT_FALSE(model.standsInForFile());
  commands->clear();
  clip.reset();
  EXPECT_FALSE(model.hasClip());
  model.addNote(0, 0.0, 1.0, 60, 0.8);
  model.setClip(nullptr);
  settle();
  EXPECT_TRUE(model.notes().isEmpty());
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
