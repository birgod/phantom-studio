#include "PhEditor.hpp"
#include "PhEngine.hpp"
#include "theme/PhTheme.hpp"

#include <QGuiApplication>
#include <QJSValue>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <algorithm>
#include <cmath>
#include <memory>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::getInstance()), true);
} // namespace

namespace {
QQuickItem *findSlider(QQuickItem *item) {
  if (item->metaObject()->indexOfProperty("visualPosition") >= 0)
    return item;
  for (auto *child : item->childItems())
    if (auto *slider = findSlider(child))
      return slider;
  return nullptr;
}

class PhPropertyControlsTest : public ::testing::Test {
protected:
  void SetUp() override {
    ASSERT_TRUE(theme.load("dark"));
    engine.rootContext()->setContextProperty("theme", &theme);
    QQmlComponent component(&engine);
    component.setData(R"(
import QtQuick
import "qrc:/src/property"
PropertyField {
    width: 400; height: 40
    property var calls: []
    prop: ({name: "brightness", typeName: "float", value: 0,
            meta: {widget: "slider", min: -1, max: 1}})
    editBegin: function() { calls.push("begin") }
    commit: function(name, value) { calls.push("commit") }
    editEnd: function() { calls.push("end") }
}
)",
                      QUrl("qrc:/property-controls-test.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    root.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(root, nullptr) << component.errorString().toStdString();
    root->setParentItem(window.contentItem());
    window.resize(400, 40);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    slider = findSlider(root.get());
    ASSERT_NE(slider, nullptr);
  }

  QPoint sliderPoint(double position) const {
    return slider
        ->mapToScene(QPointF(slider->width() * position, slider->height() / 2))
        .toPoint();
  }

  double dragAndRelease() {
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier,
                      sliderPoint(0.5));
    QTest::mouseMove(&window, sliderPoint(0.8));
    const double value = slider->property("value").toDouble();
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier,
                        sliderPoint(0.8));
    return value;
  }

  PhTheme theme;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> root;
  QQuickItem *slider = nullptr;
};

TEST_F(PhPropertyControlsTest, ReleasedSliderKeepsPositionUntilModelRefresh) {
  const double finalValue = dragAndRelease();
  ASSERT_GT(finalValue, 0.4);
  EXPECT_DOUBLE_EQ(slider->property("value").toDouble(), finalValue);
  QCoreApplication::processEvents();
  EXPECT_DOUBLE_EQ(slider->property("value").toDouble(), finalValue);

  QVariantMap property =
      root->property("prop").value<QJSValue>().toVariant().toMap();
  property["value"] = finalValue;
  root->setProperty("prop", property);
  EXPECT_DOUBLE_EQ(slider->property("value").toDouble(), finalValue);

  property["value"] = -0.25;
  root->setProperty("prop", property);
  EXPECT_DOUBLE_EQ(slider->property("value").toDouble(), -0.25);
}

TEST_F(PhPropertyControlsTest, FinalSliderCommitPrecedesGestureEnd) {
  dragAndRelease();
  QCoreApplication::processEvents();
  const QStringList calls =
      root->property("calls").value<QJSValue>().toVariant().toStringList();
  ASSERT_GE(calls.size(), 3);
  EXPECT_EQ(calls.front(), "begin");
  EXPECT_EQ(calls.back(), "end");
}

TEST_F(PhPropertyControlsTest, ConsecutiveGesturesKeepTheirCommitOrder) {
  auto *control = slider->parentItem();
  for (double value : {0.25, 0.5}) {
    ASSERT_TRUE(QMetaObject::invokeMethod(control, "editBegin"));
    ASSERT_TRUE(
        QMetaObject::invokeMethod(control, "commit", Q_ARG(double, value)));
    ASSERT_TRUE(QMetaObject::invokeMethod(control, "editEnd"));
  }
  QCoreApplication::processEvents();
  const QStringList calls =
      root->property("calls").value<QJSValue>().toVariant().toStringList();
  EXPECT_EQ(calls,
            (QStringList{"begin", "commit", "end", "begin", "commit", "end"}));
}

TEST_F(PhPropertyControlsTest, RevisionCanRestoreUnchangedModelValue) {
  dragAndRelease();
  QCoreApplication::processEvents();
  root->setProperty("revisionKey", 1);
  EXPECT_DOUBLE_EQ(slider->property("value").toDouble(), 0.0);
}

TEST_F(PhPropertyControlsTest, ObjectChangeResetsPendingSliderValue) {
  dragAndRelease();
  QCoreApplication::processEvents();
  root->setProperty("objectKey", 1);
  EXPECT_DOUBLE_EQ(slider->property("value").toDouble(), 0.0);
}

// A field built from a property row, outside the slider fixture.
class PhPropertyRowTest : public ::testing::Test {
protected:
  void SetUp() override {
    ASSERT_TRUE(theme.load("dark"));
    engine.rootContext()->setContextProperty("theme", &theme);
  }

  void create(const QString &body) {
    QQmlComponent component(&engine);
    component.setData(("import QtQuick\nimport \"qrc:/src/property\"\n"
                       "PropertyField {\n    width: 400; height: 40\n" +
                       body + "\n}\n")
                          .toUtf8(),
                      QUrl("qrc:/property-row-test.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    root.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(root, nullptr) << component.errorString().toStdString();
    root->setParentItem(window.contentItem());
    QCoreApplication::processEvents();
  }

  // What the row's Loader made of it.
  QQuickItem *editor() const {
    for (auto *child : root->childItems())
      if (QString(child->metaObject()->className()).contains("Loader"))
        return child->property("item").value<QQuickItem *>();
    return nullptr;
  }

  QString toolTip() const {
    QVariant text;
    QMetaObject::invokeMethod(root.get(), "toolTipText",
                              Q_RETURN_ARG(QVariant, text));
    return text.toString();
  }

  PhTheme theme;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> root;
};

// The label is humanized ("Frame Rate"), so its tooltip says what the engine,
// a script or an AI tool calls the property, and its reflected type.
TEST_F(PhPropertyRowTest, TheLabelTellsTheEngineNameAndType) {
  create(R"(prop: ({name: "frameRate", typeName: "enum", typeLabel: "FrameRate",
                    value: 0, enumValues: [{name: "Fps_60", value: 0}],
                    meta: {description: "Steps per second, if < 0 unlimited."}}))");
  const QString text = toolTip();
  EXPECT_TRUE(text.contains("Steps per second, if &lt; 0 unlimited."))
      << text.toStdString();
  EXPECT_TRUE(text.contains("frameRate : FrameRate")) << text.toStdString();
}

TEST_F(PhPropertyRowTest, WithoutADescriptionTheTypeIsStillSaid) {
  create(R"(prop: ({name: "radius", typeName: "float", value: 1, meta: {}}))");
  EXPECT_TRUE(toolTip().contains("radius : float")) << toolTip().toStdString();
}

// A graph node's row is one line, so a table becomes a summary there; the
// same row in the panel is the table.
TEST_F(PhPropertyRowTest, ACompactRowSummarizesWhatNeedsSeveralLines) {
  const QString table = R"(prop: ({name: "table", typeName: "list", keyed: true,
                    keys: ["a", "b"], value: ["1", "2"], elementKind: "string",
                    resizable: true, meta: {}}))";
  create(table + "\ncompact: true");
  ASSERT_NE(editor(), nullptr);
  EXPECT_EQ(editor()->property("text").toString(), "2 elements");

  create(table);
  ASSERT_NE(editor(), nullptr);
  EXPECT_EQ(editor()->property("elementKind").toString(), "string");
}

// Everything a row draws: Repeater rows hang off the visual tree, not the
// QObject one.
void collectItems(QQuickItem *item, QList<QQuickItem *> &out) {
  out << item;
  for (auto *child : item->childItems())
    collectItems(child, out);
}

// ⚠️ A credential in a list is masked whichever editor its rows get. A map whose
// value type the panel could not read fell back to plain text rows, and the
// RFID keys showed their bytes.
TEST_F(PhPropertyRowTest, ASecretListNeverShowsItsValues) {
  for (const char *kind : {"string", ""}) {
    create(QString(R"(prop: ({name: "keys", typeName: "list", keyed: true,
                    keys: ["door"], value: ["A0A1A2A3A4A5"], elementKind: "%1",
                    resizable: true, meta: {secret: true}}))")
               .arg(kind));
    bool nameShown = false;
    QList<QQuickItem *> items;
    collectItems(root.get(), items);
    for (auto *item : items) {
      const QString text = item->property("text").toString();
      nameShown = nameShown || text == "door";
      // Only a password field may hold the bytes: it does not draw them.
      if (text.contains("A0A1A2A3A4A5"))
        EXPECT_NE(item->property("echoMode").toInt(), 0)
            << kind << " " << item->metaObject()->className();
    }
    EXPECT_TRUE(nameShown) << kind;
  }
}

// ⚠️ A panel's rows share one label column, as wide as the longest label
// within [60px, 40% of the panel]. A fixed 60px cut a third of the engine's
// labels; the tooltip still has the full name when even 40% is not enough.
class PhLabelColumnTest : public ::testing::Test {
protected:
  void SetUp() override {
    ASSERT_TRUE(theme.load("dark"));
    engine.rootContext()->setContextProperty("theme", &theme);
    QQmlComponent component(&engine);
    component.setData(R"(
import QtQuick
import "qrc:/src/property"
import PhantomEditor
Column {
    width: 400
    property alias panelWidth: column.availableWidth
    property alias longVisible: longRow.visible
    // Stands in for the model that persists the choice.
    property real storedRatio: -1
    readonly property PhLabelColumn labels: PhLabelColumn {
        id: column
        availableWidth: 400
        resizable: true
        chosenRatio: storedRatio
        onRatioChosen: ratio => storedRatio = ratio
    }
    PropertyField { width: 400; labelColumn: column
        prop: ({name: "mass", typeName: "float", value: 1, meta: {}}) }
    PropertyField { id: longRow; width: 400; labelColumn: column
        prop: ({name: "deactivationTimeConstant", typeName: "float", value: 1, meta: {}}) }
}
)",
                      QUrl("qrc:/label-column-test.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    root.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(root, nullptr) << component.errorString().toStdString();
    root->setParentItem(window.contentItem());
    QCoreApplication::processEvents();
  }

  double columnWidth() const {
    return root->property("labels")
        .value<QObject *>()
        ->property("width")
        .toDouble();
  }
  double widest() const {
    return root->property("labels")
        .value<QObject *>()
        ->property("widest")
        .toDouble();
  }

  PhTheme theme;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> root;
};

TEST_F(PhLabelColumnTest, TheColumnFitsTheLongestLabel) {
  // Wide enough that 40% is not what stops it, whatever the platform's font
  // makes of the label.
  root->setProperty("panelWidth", 1000);
  // "Deactivation Time Constant" is far past the old 60px.
  ASSERT_GT(widest(), 60.0);
  EXPECT_DOUBLE_EQ(columnWidth(), std::round(widest()));
}

TEST_F(PhLabelColumnTest, ANarrowPanelCapsTheColumn) {
  root->setProperty("panelWidth", 200);
  EXPECT_DOUBLE_EQ(columnWidth(), 80.0);
}

TEST_F(PhLabelColumnTest, AHiddenRowDoesNotWidenTheColumn) {
  root->setProperty("longVisible", false);
  QCoreApplication::processEvents();
  EXPECT_DOUBLE_EQ(columnWidth(), 60.0);
}

// Dragging the edge chooses a width, kept as a fraction of the panel so it
// follows the panel's own resizing; double-clicking returns to the labels.
TEST_F(PhLabelColumnTest, AChosenWidthFollowsThePanel) {
  QObject *column = root->property("labels").value<QObject *>();
  ASSERT_TRUE(
      QMetaObject::invokeMethod(column, "resizeTo", Q_ARG(QVariant, 200)));
  EXPECT_DOUBLE_EQ(root->property("storedRatio").toDouble(), 0.5);
  EXPECT_DOUBLE_EQ(columnWidth(), 200.0);
  // Wide enough for the labels to fit below the 40% cap once fitted again.
  root->setProperty("panelWidth", 1000);
  EXPECT_DOUBLE_EQ(columnWidth(), 500.0);

  ASSERT_TRUE(QMetaObject::invokeMethod(column, "fitLabels"));
  EXPECT_LT(root->property("storedRatio").toDouble(), 0.0);
  EXPECT_DOUBLE_EQ(columnWidth(), std::round(widest()));
}

TEST_F(PhLabelColumnTest, ADragLeavesRoomForTheValues) {
  QObject *column = root->property("labels").value<QObject *>();
  // The values keep 200px: a four-channel vector has to fit.
  QMetaObject::invokeMethod(column, "resizeTo", Q_ARG(QVariant, 1000));
  EXPECT_DOUBLE_EQ(columnWidth(), 200.0);
  // On a wide panel the 80% share is what stops it.
  root->setProperty("panelWidth", 2000);
  QMetaObject::invokeMethod(column, "resizeTo", Q_ARG(QVariant, 5000));
  EXPECT_DOUBLE_EQ(columnWidth(), 1600.0);
  QMetaObject::invokeMethod(column, "resizeTo", Q_ARG(QVariant, 5));
  EXPECT_DOUBLE_EQ(columnWidth(), 60.0);
}

// Any row's label edge drags the whole column.
TEST_F(PhLabelColumnTest, TheEdgeOfALabelDragsTheColumn) {
  window.resize(400, 100);
  window.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
  const double before = columnWidth();
  // The edge sits just right of the label, in the gap before the value.
  const QPoint edge(static_cast<int>(before) + 2, 12);
  QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, edge);
  QTest::mouseMove(&window, edge + QPoint(30, 0));
  QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier,
                      edge + QPoint(30, 0));
  EXPECT_NEAR(columnWidth(), before + 30, 1.0);
}
} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
