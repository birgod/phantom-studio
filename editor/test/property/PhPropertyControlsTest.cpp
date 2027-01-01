#include "PhEditor.hpp"
#include "PhEngine.hpp"
#include "animation/PhAnimationChannel.hpp"
#include "audio/dsp/PhAudioFilter.hpp"
#include "common/PhFilterResponse.hpp"
#include "common/PhIconProvider.hpp"
#include "common/PhPhraseEdits.hpp"
#include "core/PhGradient.hpp"
#include "property/PhReflectedProperties.hpp"
#include "resource/particle/PhParticleResource.hpp"
#include "theme/PhTheme.hpp"

#include <QAction>
#include <QApplication>
#include <QJSValue>
#include <QMenu>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlPropertyMap>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);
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

// In a panel with little room each channel still shows all of its number.
TEST_F(PhPropertyControlsTest, AColorShowsItsNumbersInANarrowPanel) {
  QQmlComponent component(&engine);
  component.setData(R"(
import QtQuick
import PhantomEditor
Item {
    PhColorField { objectName: "color"; label: "Color"; labelWidth: 90; anchors.fill: parent }
}
)",
                    QUrl("qrc:/color-field-test.qml"));
  std::unique_ptr<QQuickItem> panel(
      qobject_cast<QQuickItem *>(component.create()));
  ASSERT_NE(panel, nullptr) << component.errorString().toStdString();
  panel->setParentItem(window.contentItem());
  QList<QQuickItem *> fields;
  const std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
    if (item->property("accentLeftPadding").isValid())
      fields << item;
    for (auto *child : item->childItems())
      collect(child);
  };
  collect(panel.get());
  ASSERT_EQ(fields.size(), 4);
  auto *channels = panel->findChild<QQuickItem *>("channels");
  const auto lay = [&](int width) {
    panel->setSize({static_cast<double>(width), 60.0});
    window.resize(400, 60);
    QCoreApplication::processEvents();
    window.grabWindow();
    for (const auto *field : fields) {
      const double room = field->width() -
                          field->property("leftPadding").toDouble() -
                          field->property("rightPadding").toDouble();
      EXPECT_GE(room, field->property("contentWidth").toDouble())
          << width << ' ' << field->width();
    }
    return channels->property("columns").toInt();
  };
  EXPECT_EQ(lay(400), 4);
  EXPECT_EQ(lay(240), 2);
  EXPECT_DOUBLE_EQ(fields[0]->mapToScene({0, 0}).y(),
                   fields[1]->mapToScene({0, 0}).y());
  EXPECT_LT(fields[1]->mapToScene({0, 0}).y(),
            fields[2]->mapToScene({0, 0}).y());
  EXPECT_EQ(lay(400), 4);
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

// What comes in and goes out of a graph's node may be a page of the web: all of
// it is seen as it is, on the row and in the row's tooltip.
TEST_F(PhPropertyRowTest, AValueOfANodeIsShownAsItIsWhateverIsInIt) {
  const QString page = "<b>Late</b> news";
  const auto port = [&](const char *id) {
    return QVariantList{QVariantMap{
        {"id", id}, {"name", id}, {"dataType", "string"}, {"value", page}}};
  };
  QQmlPropertyMap model;
  model.insert("hasHeader", true);
  model.insert("hasObject", true);
  model.insert("objectInputs", port("in"));
  model.insert("objectOutputs", port("out"));
  model.insert("objectProperties", QVariantList{});
  model.insert("objectPortValues", QVariantMap{});
  QQmlPropertyMap state;
  state.insert("projectOpen", true);
  engine.addImageProvider("phicon", new PhIconProvider);
  engine.rootContext()->setContextProperty("propertyModel", &model);
  engine.rootContext()->setContextProperty("editorState", &state);
  QQmlComponent component(&engine,
                          QUrl("qrc:/src/property/PropertiesPanel.qml"));
  ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
  std::unique_ptr<QQuickItem> panel(
      qobject_cast<QQuickItem *>(component.create()));
  ASSERT_NE(panel, nullptr) << component.errorString().toStdString();
  panel->setParentItem(window.contentItem());
  panel->setSize({400, 600});
  QCoreApplication::processEvents();
  int rows = 0, tips = 0;
  QList<QQuickItem *> items{panel.get()};
  while (!items.isEmpty()) {
    const QQuickItem *each = items.takeFirst();
    items << each->childItems();
    if (each->property("text").toString() != page)
      continue;
    EXPECT_EQ(each->property("textFormat").toInt(), int(Qt::PlainText));
    ++(each->property("hovered").isValid() ? tips : rows);
  }
  EXPECT_EQ(rows, 2);
  EXPECT_EQ(tips, 2);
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

QQuickItem *findNamed(QQuickItem *item, const QString &name) {
  QList<QQuickItem *> items;
  collectItems(item, items);
  for (QQuickItem *each : items)
    if (each->objectName() == name)
      return each;
  return nullptr;
}

// A curve's or a gradient's row, and what it sent.
class PhShapedRowTest : public PhPropertyRowTest {
protected:
  void show(const QString &prop) {
    create("prop: (" + prop + R"()
    property var calls: []
    property var sent: null
    editBegin: function() { calls.push("begin") }
    commit: function(name, value) { calls.push("commit"); sent = value }
    editEnd: function() { calls.push("end") })");
    root->setSize(QSizeF(400, 200));
    window.resize(400, 200);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    QTest::qWait(1);
  }
  QStringList calls() {
    QCoreApplication::processEvents();
    return root->property("calls").value<QJSValue>().toVariant().toStringList();
  }
  // The rows of what was last sent.
  QVariantList sent(const char *member) {
    QCoreApplication::processEvents();
    return root->property("sent")
        .value<QJSValue>()
        .toVariant()
        .toMap()
        .value(member)
        .toList();
  }
  void drag(QPoint from, QPoint to) {
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, from);
    QTest::mouseMove(&window, (from + to) / 2);
    QTest::mouseMove(&window, to);
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, to);
  }
  QPoint on(QQuickItem *item, const char *xOf, double x, double y) {
    QVariant px;
    QMetaObject::invokeMethod(item, xOf, Q_RETURN_ARG(QVariant, px),
                              Q_ARG(QVariant, x));
    return item->mapToScene(QPointF(px.toDouble(), y)).toPoint();
  }
  QPoint onPlot(double time, double value) {
    auto *plot = findNamed(root.get(), "curvePlot");
    QVariant py;
    QMetaObject::invokeMethod(plot, "yOf", Q_RETURN_ARG(QVariant, py),
                              Q_ARG(QVariant, value));
    return on(plot, "xOf", time, py.toDouble());
  }
};

const QString kCurveRow = R"({name: "size", typeName: "AnimationChannel",
    meta: {min: 0}, value: {keys: [
      {time: 0, value: 0, inTangent: 0, outTangent: 0, interp: "Linear"},
      {time: 0.5, value: 1, inTangent: 0, outTangent: 0, interp: "Linear"},
      {time: 1, value: 0, inTangent: 0, outTangent: 0, interp: "Linear"}]}})";

TEST_F(PhShapedRowTest, ACurvesKeyIsDraggedAsOneEdit) {
  show(kCurveRow);
  drag(onPlot(0.5, 1), onPlot(0.25, 0.5));
  const QVariantList keys = sent("keys");
  ASSERT_EQ(keys.size(), 3);
  EXPECT_NEAR(keys[1].toMap()["time"].toDouble(), 0.25, 0.01);
  EXPECT_NEAR(keys[1].toMap()["value"].toDouble(), 0.5, 0.02);
  EXPECT_EQ(keys[1].toMap()["interp"].toString(), "Linear");
  const QStringList order = calls();
  EXPECT_EQ(order.count("begin"), 1);
  EXPECT_EQ(order.count("end"), 1);
  EXPECT_EQ(order.front(), "begin");
  EXPECT_EQ(order.back(), "end");
}

// The keys stay in the order of their times, and the one held stays held.
TEST_F(PhShapedRowTest, AKeyDraggedPastAnotherIsStillTheOneDragged) {
  show(kCurveRow);
  drag(onPlot(0, 0), onPlot(0.75, 0.25));
  const QVariantList keys = sent("keys");
  ASSERT_EQ(keys.size(), 3);
  EXPECT_NEAR(keys[0].toMap()["time"].toDouble(), 0.5, 1e-9);
  EXPECT_NEAR(keys[1].toMap()["time"].toDouble(), 0.75, 0.01);
  EXPECT_NEAR(keys[1].toMap()["value"].toDouble(), 0.25, 0.02);
}

TEST_F(PhShapedRowTest, AClickOnlyChoosesAKeyAndDeleteTakesItAway) {
  show(kCurveRow);
  QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, onPlot(0.5, 1));
  EXPECT_TRUE(calls().isEmpty());
  QTest::keyClick(&window, Qt::Key_Delete);
  EXPECT_EQ(calls(), (QStringList{"begin", "commit", "end"}));
  EXPECT_EQ(sent("keys").size(), 2);
}

TEST_F(PhShapedRowTest, ADoubleClickAddsAKeyWhereItIs) {
  show(kCurveRow);
  QTest::mouseDClick(&window, Qt::LeftButton, Qt::NoModifier,
                     onPlot(0.75, 0.9));
  const QVariantList keys = sent("keys");
  ASSERT_EQ(keys.size(), 4);
  EXPECT_NEAR(keys[2].toMap()["time"].toDouble(), 0.75, 0.01);
  EXPECT_NEAR(keys[2].toMap()["value"].toDouble(), 0.9, 0.02);
  EXPECT_EQ(calls(), (QStringList{"begin", "commit", "end"}));
}

TEST_F(PhShapedRowTest, ABezierKeyStartsFromTheTangentsItWasDrawnWith) {
  show(QString(kCurveRow).replace("Linear", "Auto"));
  QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, onPlot(0, 0));
  QMetaObject::invokeMethod(editor(), "setInterp",
                            Q_ARG(QVariant, QStringLiteral("Bezier")));
  const QVariantList keys = sent("keys");
  ASSERT_EQ(keys.size(), 3);
  EXPECT_EQ(keys[0].toMap()["interp"].toString(), "Bezier");
  EXPECT_NEAR(keys[0].toMap()["outTangent"].toDouble(), 2.0, 1e-9);
  EXPECT_NEAR(keys[1].toMap()["inTangent"].toDouble(), 0.0, 1e-9);
}

TEST_F(PhShapedRowTest, AGradientsStopIsDraggedAddedAndTakenAway) {
  show(R"({name: "color", typeName: "Gradient", meta: {}, value: {stops: [
      {position: 0, color: {r: 1, g: 0, b: 0, a: 1}},
      {position: 1, color: {r: 0, g: 0, b: 1, a: 0}}]}})");
  auto *bar = findNamed(root.get(), "gradientBar");
  ASSERT_NE(bar, nullptr);
  QTest::mouseDClick(&window, Qt::LeftButton, Qt::NoModifier,
                     on(bar, "xOf", 0.5, 10));
  QVariantList stops = sent("stops");
  ASSERT_EQ(stops.size(), 3);
  // The colour that was there: adding one changes nothing.
  const QVariantMap color = stops[1].toMap()["color"].toMap();
  EXPECT_NEAR(color["r"].toDouble(), 0.5, 0.01);
  EXPECT_NEAR(color["a"].toDouble(), 0.5, 0.01);

  drag(on(bar, "xOf", 0.5, 28), on(bar, "xOf", 0.2, 28));
  stops = sent("stops");
  ASSERT_EQ(stops.size(), 3);
  EXPECT_NEAR(stops[1].toMap()["position"].toDouble(), 0.2, 0.01);

  QTest::keyClick(&window, Qt::Key_Delete);
  EXPECT_EQ(sent("stops").size(), 2);
  EXPECT_EQ(calls().count("begin"), 3);
  EXPECT_EQ(calls().count("end"), 3);
}

const QString kFilterRow = R"({name: "curve", typeName: "FilterCurve",
    meta: {}, value: {bands: [
      {type: "LowPass", frequency: 8000, gain: 0, q: 0.707, slope: 24,
       enabled: true},
      {type: "Peak", frequency: 1000, gain: 6, q: 1, slope: 12,
       enabled: true}]}})";

TEST_F(PhShapedRowTest, AFilterIsDraggedNarrowedAddedAndTakenAway) {
  show(kFilterRow);
  auto *plot = findNamed(root.get(), "filterPlot");
  ASSERT_NE(plot, nullptr);
  const auto at = [&](double hz, double decibels) {
    QVariant y;
    QMetaObject::invokeMethod(plot, "yOf", Q_RETURN_ARG(QVariant, y),
                              Q_ARG(QVariant, decibels));
    return on(plot, "xOf", hz, y.toDouble());
  };
  drag(at(1000, 6), at(250, -9));
  QVariantList bands = sent("bands");
  ASSERT_EQ(bands.size(), 2);
  EXPECT_NEAR(bands[1].toMap()["frequency"].toDouble(), 250.0, 8.0);
  EXPECT_NEAR(bands[1].toMap()["gain"].toDouble(), -9.0, 0.5);
  EXPECT_EQ(bands[0].toMap()["frequency"].toDouble(), 8000.0);
  EXPECT_EQ(calls().count("begin"), 1);
  EXPECT_EQ(calls().back(), "end");

  // A low pass has no gain: up is how much it rises at its corner.
  drag(at(8000, -3), at(4000, 6));
  bands = sent("bands");
  EXPECT_NEAR(bands[0].toMap()["frequency"].toDouble(), 4000.0, 120.0);
  EXPECT_NEAR(bands[0].toMap()["q"].toDouble(), 2.0, 0.15);
  EXPECT_EQ(bands[0].toMap()["gain"].toDouble(), 0.0);

  QTest::mouseDClick(&window, Qt::LeftButton, Qt::NoModifier, at(60, 12));
  bands = sent("bands");
  ASSERT_EQ(bands.size(), 3);
  EXPECT_EQ(bands[2].toMap()["type"].toString(), "Peak");
  EXPECT_NEAR(bands[2].toMap()["frequency"].toDouble(), 60.0, 3.0);
  EXPECT_NEAR(bands[2].toMap()["gain"].toDouble(), 12.0, 0.5);

  QTest::mousePress(&window, Qt::LeftButton, Qt::AltModifier, at(60, 12));
  QTest::mouseEvent(QTest::MouseMove, &window, Qt::LeftButton, Qt::AltModifier,
                    at(60, 12) - QPoint(0, 25));
  QTest::mouseRelease(&window, Qt::LeftButton, Qt::AltModifier,
                      at(60, 12) - QPoint(0, 25));
  bands = sent("bands");
  EXPECT_NEAR(bands[2].toMap()["q"].toDouble(), 2.0, 0.1);
  EXPECT_NEAR(bands[2].toMap()["gain"].toDouble(), 12.0, 0.5);

  QTest::keyClick(&window, Qt::Key_Delete);
  EXPECT_EQ(sent("bands").size(), 2);
}

// A pass that was a bell is flat up to its corner, to begin with.
TEST_F(PhShapedRowTest, AFiltersTypeIsChosen) {
  show(kFilterRow);
  editor()->setProperty("selected", 1);
  QMetaObject::invokeMethod(editor(), "setType",
                            Q_ARG(QVariant, QStringLiteral("HighPass")));
  const QVariantList bands = sent("bands");
  ASSERT_EQ(bands.size(), 2);
  EXPECT_EQ(bands[1].toMap()["type"].toString(), "HighPass");
  EXPECT_NEAR(bands[1].toMap()["q"].toDouble(), 0.707, 1e-6);
}

TEST(PhFilterResponse, ItIsWhatTheEngineMakesOfIt) {
  const PhAudioFilterCurve curve(
      {{PhAudioFilterType::HighPass, 100.0f, 0.0f, 0.707f, 48},
       {PhAudioFilterType::Peak, 1000.0f, 6.0f, 2.0f},
       {PhAudioFilterType::HighShelf, 5000.0f, -12.0f, 0.707f, 12, false}});
  const QVariantList bands{
      QVariantMap{{"type", "HighPass"},
                  {"frequency", 100},
                  {"q", 0.707},
                  {"slope", 48}},
      QVariantMap{{"type", "Peak"}, {"frequency", 1000}, {"gain", 6}, {"q", 2}},
      QVariantMap{{"type", "HighShelf"},
                  {"frequency", 5000},
                  {"gain", -12},
                  {"q", 0.707},
                  {"enabled", false}}};
  const QVariantList levels =
      PhFilterResponse().decibels(bands, 10.0, 10000.0, 4);
  ASSERT_EQ(levels.size(), 4);
  for (int i = 0; i < 4; ++i)
    EXPECT_NEAR(levels[i].toDouble(),
                curve.decibels(10.0 * std::pow(10.0, i), 48000.0), 1e-3);
  EXPECT_NEAR(levels[2].toDouble(), 6.0, 0.05);
}

// As it is shown: a bar where the engine parts it, "/" where a hand did, "_"
// for a space, and "+" where a hand put it together.
QString partedAs(const QString &text, int most = 400) {
  QString out;
  for (const QVariant &line : PhPhraseEdits().lines(text, most)) {
    if (!out.isNull())
      out += '\n';
    for (const QVariant &phrase : line.toList()) {
      const QString gap = phrase.toMap()["gap"].toString();
      out += gap == "told"    ? "|"
             : gap == "cut"   ? "/"
             : gap == "space" ? "_"
                              : "";
      for (const QVariant &letter : phrase.toMap()["letters"].toList())
        out += (letter.toMap()["isJoined"].toBool() ? "+" : "") +
               letter.toMap()["text"].toString();
    }
    if (out.isNull())
      out = "";
  }
  return out;
}
// Where a letter is in a text, for `toggled`.
int placeOf(const QString &text, const QString &letter) {
  for (const QVariant &line : PhPhraseEdits().lines(text, 400))
    for (const QVariant &phrase : line.toList())
      for (const QVariant &each : phrase.toMap()["letters"].toList())
        if (each.toMap()["text"].toString() == letter)
          return each.toMap()["at"].toInt();
  return -1;
}

TEST(PhPhraseEdits, ATextIsShownAsItIsParted) {
  EXPECT_EQ(partedAs("あなたの毎日を、\nもっと楽しく。"),
            "あなたの|毎日を、\nもっと|楽しく。");
  EXPECT_EQ(partedAs(" Two  words "), "Two_words");
  EXPECT_EQ(partedAs("Two\r\nlines"), "Two\nlines");
  EXPECT_EQ(partedAs("今日は\u2060天気が\u200Bいい"), "今日は+天気が/いい");
  EXPECT_EQ(partedAs("Pic\u200Bture"), "Pic/ture");
  EXPECT_EQ(partedAs("今日は天気がいい", 5), "今日は|天気");
  EXPECT_EQ(partedAs(""), "");
  // A letter of several characters is one.
  const QString family = QString::fromUtf8("\xF0\x9F\x91\xA9\xE2\x80\x8D"
                                           "\xF0\x9F\x91\xA7");
  EXPECT_EQ(PhPhraseEdits()
                .lines(family + "\u200B" + "か\u3099", 400)[0]
                .toList()
                .size(),
            2);
  EXPECT_EQ(partedAs(family + "\u200B" + "か\u3099"), family + "/か\u3099");
}

TEST(PhPhraseEdits, APlaceIsPartedAndPutTogetherAgain) {
  const PhPhraseEdits edits;
  const QString text = "もっと楽しく。\nあなたの毎日を";
  // Where nothing is told, and back to nothing put there.
  const QString cut = edits.toggled(text, placeOf(text, "し"));
  EXPECT_EQ(partedAs(cut), "もっと|楽/しく。\nあなたの|毎日を");
  EXPECT_EQ(edits.toggled(cut, placeOf(cut, "し")), text);
  // Where the engine parts it.
  const QString joined = edits.toggled(text, placeOf(text, "毎"));
  EXPECT_EQ(partedAs(joined), "もっと|楽しく。\nあなたの+毎日を");
  EXPECT_EQ(edits.toggled(joined, placeOf(joined, "毎")), text);
  EXPECT_EQ(edits.plain(edits.toggled(joined, placeOf(joined, "し"))), text);
  // Behind what takes two units.
  const QString smile = QString::fromUtf8("\xF0\x9F\x98\x80") + "あいう";
  EXPECT_EQ(partedAs(edits.toggled(smile, placeOf(smile, "う"))),
            smile.chopped(1) + "/う");
  EXPECT_EQ(edits.toggled(text, 0), text);
  EXPECT_EQ(edits.toggled(text, 1000), text);
}

TEST(PhPhraseEdits, WhatWasCorrectedStaysAsTheTextIsTyped) {
  const PhPhraseEdits edits;
  const QString text = "AB\u200BCD\u2060EF";
  EXPECT_EQ(edits.plain(text), "ABCDEF");
  EXPECT_TRUE(edits.isCorrected(text));
  EXPECT_FALSE(edits.isCorrected("ABCDEF"));
  EXPECT_EQ(edits.retyped(text, "ABCDEF"), text);
  EXPECT_EQ(edits.retyped(text, "ABCDEFG"), text + "G");
  EXPECT_EQ(edits.retyped(text, "xABCDEF"), "x" + text);
  EXPECT_EQ(edits.retyped(text, "ABxCDEF"), "AB\u200BxCD\u2060EF");
  EXPECT_EQ(edits.retyped(text, "ABxyEF"), "AB\u200Bxy\u2060EF");
  EXPECT_EQ(edits.retyped(text, "ABDEF"), "ABD\u2060EF");
  EXPECT_EQ(edits.retyped(text, "ABEF"), "ABEF");
  EXPECT_EQ(edits.retyped(text, ""), "");
  EXPECT_EQ(edits.retyped("", "あ"), "あ");
  // One that is pasted with its own.
  EXPECT_EQ(edits.retyped("ABCD", "AB\u200BCD"), "AB\u200BCD");
}

// The text of a title, with its phrases under it.
class PhPhrasesRowTest : public PhShapedRowTest {
protected:
  void showText(const QString &text, bool isMoved) {
    show(QString(R"({name: "text", typeName: "string", value: "%1",
        widgetSource: %2, meta: {widget: "phrases"}})")
             .arg(QString(text).replace("\n", "\\n"),
                  isMoved ? "true" : "false"));
  }
  void setText(const QString &text) {
    // A script's object at first, and then what was set here.
    const QVariant held = root->property("prop");
    QVariantMap prop = held.canConvert<QVariantMap>()
                           ? held.toMap()
                           : held.value<QJSValue>().toVariant().toMap();
    prop["value"] = text;
    root->setProperty("prop", prop);
    QTest::qWait(1);
    window.grabWindow();
  }
  std::vector<QQuickItem *> named(const char *name) {
    QList<QQuickItem *> items;
    collectItems(root.get(), items);
    std::vector<QQuickItem *> found;
    for (auto *item : items)
      if (item->objectName() == name && item->isVisible())
        found.push_back(item);
    return found;
  }
  QStringList phrases() {
    QStringList all;
    for (auto *item : named("phrase"))
      all << item->property("text").toString();
    return all;
  }
  void click(QQuickItem *item, double x) {
    window.grabWindow();
    QTest::mouseClick(
        &window, Qt::LeftButton, Qt::NoModifier,
        item->mapToScene(QPointF(item->width() * x, item->height() / 2))
            .toPoint());
  }
  QString sentText() {
    QCoreApplication::processEvents();
    return root->property("sent").toString();
  }
};

TEST_F(PhPhrasesRowTest, PhrasesArePartedAndPutTogetherByAClick) {
  showText("今日は天気がいい", true);
  ASSERT_EQ(phrases(), (QStringList{"今日は", "天気が", "いい"}));
  EXPECT_TRUE(named("phrasesAutomatic").empty());
  // After its second letter of three.
  click(named("phrase")[1], 0.65);
  EXPECT_EQ(sentText(), "今日は天気\u200Bがいい");
  setText(sentText());
  EXPECT_EQ(phrases(), (QStringList{"今日は", "天気", "が", "いい"}));
  EXPECT_EQ(named("phrasesText")[0]->property("current").toString(),
            "今日は天気がいい")
      << "with nothing in it that is not to be seen";

  click(named("phraseGap")[1], 0.5);
  EXPECT_EQ(sentText(), "今日は\u2060天気\u200Bがいい");
  setText(sentText());
  EXPECT_EQ(phrases(), (QStringList{"今日は天気", "が", "いい"}));

  ASSERT_EQ(named("phrasesAutomatic").size(), 1u);
  click(named("phrasesAutomatic")[0], 0.5);
  EXPECT_EQ(sentText(), "今日は天気がいい");
}

TEST_F(PhPhrasesRowTest, TypingKeepsWhatWasCorrected) {
  showText("今日は天気\u200Bがいい", true);
  auto *area = named("phrasesText")[0];
  QMetaObject::invokeMethod(area, "startEditing");
  QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, "ね");
  QCoreApplication::sendEvent(window.activeFocusItem(), &press);
  EXPECT_EQ(phrases().join(""), "今日は天気がいいね") << "as it is typed";
  QMetaObject::invokeMethod(area, "finish");
  EXPECT_EQ(sentText(), "今日は天気\u200Bがいいね");
}

TEST_F(PhPhrasesRowTest, OnlyATextMovedByThemShowsItsPhrases) {
  showText("今日は天気がいい", false);
  EXPECT_TRUE(phrases().isEmpty());
  setText("今日は天気\u200Bがいい");
  EXPECT_EQ(phrases().size(), 4) << "what is in the text can be seen";
  showText("", true);
  EXPECT_TRUE(phrases().isEmpty());
}

// What the field draws before the engine has the edit is what the engine
// makes of it.
TEST(PhCurveScript, ItReadsCurvesAndGradientsAsTheEngineDoes) {
  QQmlEngine engine;
  QQmlComponent component(&engine);
  component.setData(R"(
import QtQml
import "qrc:/qt/qml/PhantomEditor/PhCurve.js" as Curve
QtObject {
    function value(keys, t) { return Curve.evaluate(keys, t) }
    function color(stops, t) { return Curve.color(stops, t) }
}
)",
                    QUrl("qrc:/curve-test.qml"));
  std::unique_ptr<QObject> script(component.create());
  ASSERT_NE(script, nullptr) << component.errorString().toStdString();

  const std::pair<const char *, PhKeyInterp> interps[] = {
      {"Constant", PhKeyInterp::Constant},
      {"Linear", PhKeyInterp::Linear},
      {"Bezier", PhKeyInterp::Bezier},
      {"Auto", PhKeyInterp::Auto}};
  for (const auto &[name, interp] : interps) {
    std::vector<PhKeyframe> keys;
    QVariantList rows;
    const double at[][2] = {
        {0.1, 0.5}, {0.3, 2.0}, {0.7, -1.0}, {0.8, -0.9}, {0.95, 1.5}};
    for (const auto &[time, value] : at) {
      PhKeyframe key(time, value, interp);
      key.inTangent = 3.0 * value;
      key.outTangent = 1.0 - value;
      keys.push_back(key);
      rows.append(QVariantMap{{"time", time},
                              {"value", value},
                              {"inTangent", key.inTangent},
                              {"outTangent", key.outTangent},
                              {"interp", QString(name)}});
    }
    PhAnimationChannel channel;
    channel.setKeys(keys);
    for (int i = 0; i <= 50; ++i) {
      const double t = i / 50.0;
      QVariant got;
      QMetaObject::invokeMethod(script.get(), "value",
                                Q_RETURN_ARG(QVariant, got),
                                Q_ARG(QVariant, rows), Q_ARG(QVariant, t));
      EXPECT_NEAR(got.toDouble(), channel.evaluate(t), 1e-9)
          << name << " at " << t;
    }
  }

  // Each easing there is, and handles.
  for (int i = 0; i <= static_cast<int>(PhTweenEasing::EaseInOutBounce) + 1;
       ++i) {
    const bool handles = i > static_cast<int>(PhTweenEasing::EaseInOutBounce);
    PhKeyframe key(0.2, 1.0,
                   handles ? PhKeyInterp::Handles : PhKeyInterp::Eased);
    if (handles)
      key.ease = {PhTweenEasing::Linear, {0.75f, -0.5f}, {0.125f, 1.5f}};
    else
      key.ease.easing = static_cast<PhTweenEasing>(i);
    PhAnimationChannel channel;
    channel.setKeys({key, PhKeyframe(0.9, 4.0)});
    // As the panel has it.
    PhParticleResource particles;
    PhVariant value(std::make_shared<PhAnimationChannel>(channel));
    particles.setProperty("sizeOverLife", value);
    QVariant rows;
    for (const QVariant &row : phResourceProperties(&particles))
      if (row.toMap().value("name") == "sizeOverLife")
        rows = row.toMap().value("value").toMap().value("keys");
    ASSERT_EQ(rows.toList().size(), 2);
    for (int step = 0; step <= 50; ++step) {
      const double t = step / 50.0;
      QVariant got;
      QMetaObject::invokeMethod(script.get(), "value",
                                Q_RETURN_ARG(QVariant, got),
                                Q_ARG(QVariant, rows), Q_ARG(QVariant, t));
      EXPECT_NEAR(got.toDouble(), channel.evaluate(t), 1e-6)
          << "easing " << i << " at " << t;
    }
  }

  // Two at one place: a hard edge.
  const PhGradient gradient({{0.2f, PhColor(1.0f, 0.0f, 0.0f, 1.0f)},
                             {0.5f, PhColor(0.0f, 1.0f, 0.0f, 0.5f)},
                             {0.5f, PhColor(0.0f, 0.0f, 1.0f, 1.0f)},
                             {0.8f, PhColor(1.0f, 1.0f, 1.0f, 0.0f)}});
  QVariantList stops;
  for (const PhGradientStop &stop : gradient.stops())
    stops.append(QVariantMap{{"position", stop.position},
                             {"color", QVariantMap{{"r", stop.color.r},
                                                   {"g", stop.color.g},
                                                   {"b", stop.color.b},
                                                   {"a", stop.color.a}}}});
  for (int i = 0; i <= 50; ++i) {
    const float t = i / 50.0f;
    QVariant got;
    QMetaObject::invokeMethod(script.get(), "color",
                              Q_RETURN_ARG(QVariant, got),
                              Q_ARG(QVariant, stops), Q_ARG(QVariant, t));
    const QVariantMap color =
        got.canConvert<QJSValue>() && !got.canConvert<QVariantMap>()
            ? got.value<QJSValue>().toVariant().toMap()
            : got.toMap();
    const PhColor want = gradient.color(t);
    EXPECT_NEAR(color["r"].toDouble(), want.r, 1e-5) << t;
    EXPECT_NEAR(color["g"].toDouble(), want.g, 1e-5) << t;
    EXPECT_NEAR(color["b"].toDouble(), want.b, 1e-5) << t;
    EXPECT_NEAR(color["a"].toDouble(), want.a, 1e-5) << t;
  }
}

// The formula of a row is typed under its value, and typing goes on while what
// it comes to changes with every step.
// A tempo nobody knows is worked out from how many beats there are.
// The fields of a row by the keys alone, as numbers are typed one after
// another.
class PhTypedRowTest : public PhShapedRowTest {
protected:
  void show(const QString &prop) {
    PhShapedRowTest::show(prop);
    window.requestActivate();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
    fields.clear();
    QList<QQuickItem *> items;
    collectItems(root.get(), items);
    for (QQuickItem *item : items)
      if (item->metaObject()->indexOfProperty("selectedText") >= 0)
        fields << item;
  }
  void type(const char *text) {
    for (; *text; ++text)
      QTest::keyClick(&window, *text);
  }
  void press(Qt::Key key) {
    QTest::keyClick(&window, key);
    QCoreApplication::processEvents();
  }
  QString text(int field) { return fields[field]->property("text").toString(); }

  QList<QQuickItem *> fields;
};

const char *const kTypedRows[] = {
    R"({name: "position", typeName: "Vector3f", meta: {},
        value: {x: 0.5, y: 0.5, z: 0.5}})",
    R"({name: "tint", typeName: "Color", meta: {},
        value: {r: 0.5, g: 0.5, b: 0.5, a: 0.5}})",
};

TEST_F(PhTypedRowTest, TabGoesToTheNextNumberToBeTypedOver) {
  for (const char *row : kTypedRows) {
    show(row);
    ASSERT_GE(fields.size(), 3) << row;
    fields[0]->forceActiveFocus();
    press(Qt::Key_Tab);
    EXPECT_EQ(fields[1]->property("selectedText").toString(), text(1)) << row;
    type("0.25");
    press(Qt::Key_Tab);
    type("0.75");
    press(Qt::Key_Return);
    EXPECT_EQ(text(1).toDouble(), 0.25) << row;
    EXPECT_EQ(text(2).toDouble(), 0.75) << row;

    // And back again.
    QTest::keyClick(&window, Qt::Key_Backtab, Qt::ShiftModifier);
    QCoreApplication::processEvents();
    EXPECT_EQ(fields[1]->property("selectedText").toString(), text(1)) << row;
  }
}

TEST_F(PhTypedRowTest, WhatIsNoNumberGoesBackToTheLastThatWasGiven) {
  for (const char *row : kTypedRows) {
    show(row);
    ASSERT_GE(fields.size(), 3) << row;
    fields[0]->forceActiveFocus();
    press(Qt::Key_Tab);
    type("abc");
    press(Qt::Key_Return);
    EXPECT_EQ(text(1).toDouble(), 0.5) << row;
    QMetaObject::invokeMethod(fields[1], "selectAll");
    // 0.2 was given on the way.
    type("0.2.5");
    press(Qt::Key_Return);
    EXPECT_EQ(text(1).toDouble(), 0.2) << row;
  }
  show(R"({name: "radius", typeName: "float", value: 0.5, meta: {}})");
  ASSERT_FALSE(fields.isEmpty());
  fields[0]->forceActiveFocus();
  QMetaObject::invokeMethod(fields[0], "selectAll");
  type("abc");
  press(Qt::Key_Return);
  EXPECT_EQ(text(0).toDouble(), 0.5);
}

// The tag in the header and that of a row, over a menu that answers at once.
class PhTagFieldTest : public PhPropertyRowTest {
protected:
  void SetUp() override {
    PhPropertyRowTest::SetUp();
    QQmlComponent component(&engine);
    component.setData(R"(
import QtQml
QtObject {
    property string choose: ""
    property string chooseBeside: ""
    property var rows: []
    property var tagColors: null
    function widgetUrl(name) { return "" }
    function showRowMenu(rows, done, item) {
        this.rows = rows
        var chosen = rows.findIndex(row => row.text === choose)
        done(chosen, (rows[chosen]?.rows ?? [])
                         .findIndex(row => row.text === chooseBeside))
    }
}
)",
                      QUrl("qrc:/menu-stub.qml"));
    menu.reset(component.create());
    ASSERT_NE(menu, nullptr) << component.errorString().toStdString();
    engine.rootContext()->setContextProperty("editor", menu.get());
  }

  void show(const char *body) {
    QQmlComponent component(&engine);
    component.setData(QByteArray(R"(
import QtQuick
import PhantomEditor
Item {
    width: 400; height: 60
    property alias value: field.value
    property alias mixed: field.mixed
    property alias syncKey: field.syncKey
    property var commits: []
    property string selected: ""
    PhTagField {
        id: field
        width: implicitWidth
        sceneTags: () => [{tag: "goal", count: 1}, {tag: "obstacle", count: 3}]
        onCommit: tag => parent.commits = parent.commits.concat([tag])
        onSelectTagged: tag => parent.selected = tag
)") + body + "\n    }\n}\n",
                      QUrl("qrc:/tag-field-test.qml"));
    root.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(root, nullptr) << component.errorString().toStdString();
    root->setParentItem(window.contentItem());
    window.resize(400, 60);
    window.show();
    window.requestActivate();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
    QCoreApplication::processEvents();
  }

  void choose(const char *text) {
    menu->setProperty("choose", text);
    auto *chip = root->findChild<QQuickItem *>("tagChip");
    ASSERT_NE(chip, nullptr);
    QTest::mouseClick(&window, Qt::LeftButton, {},
                      chip->mapToScene({6, chip->height() / 2}).toPoint());
    QCoreApplication::processEvents();
  }
  QStringList offered() const {
    QStringList texts;
    for (const QVariant &row :
         menu->property("rows").value<QJSValue>().toVariant().toList())
      if (const QString text = row.toMap()["text"].toString(); !text.isEmpty())
        texts << text;
    return texts;
  }
  void type(const char *text) {
    for (; *text; ++text)
      QTest::keyClick(&window, *text);
  }
  QQuickItem *typed() const { return root->findChild<QQuickItem *>("newTag"); }
  QStringList commits() const {
    return root->property("commits")
        .value<QJSValue>()
        .toVariant()
        .toStringList();
  }

  std::unique_ptr<QObject> menu;
};

TEST_F(PhTagFieldTest, ATagIsChosenFromThoseOfTheScene) {
  show("canSelect: true");
  choose("obstacle");
  EXPECT_EQ(offered(), (QStringList{"goal", "obstacle", "New Tag…"}));
  EXPECT_EQ(commits(), QStringList{"obstacle"});

  root->setProperty("value", "obstacle");
  choose("obstacle");
  EXPECT_EQ(offered(), (QStringList{"goal", "obstacle", "New Tag…", "Clear Tag",
                                    "Select All with This Tag"}));
  EXPECT_EQ(commits(), QStringList{"obstacle"}) << "it is that already";
  choose("Select All with This Tag");
  EXPECT_EQ(root->property("selected").toString(), "obstacle");
  choose("Clear Tag");
  EXPECT_EQ(commits(), (QStringList{"obstacle", ""}));
}

// ⚠️ Every selected node takes what is committed: a field that only was looked
// at must not give them all the tag of the active one.
TEST_F(PhTagFieldTest, OnlyEnterTakesWhatIsTyped) {
  show(R"(value: "goal"; mixed: true)");
  const auto leave = [&] {
    root->forceActiveFocus();
    QCoreApplication::processEvents();
  };
  choose("New Tag…");
  ASSERT_NE(typed(), nullptr);
  EXPECT_TRUE(typed()->hasActiveFocus());
  leave();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  EXPECT_EQ(typed(), nullptr);

  choose("New Tag…");
  type("enemy");
  leave();
  choose("New Tag…");
  type("enemy");
  QTest::keyClick(&window, Qt::Key_Escape);
  choose("New Tag…");
  type("enemy");
  root->setProperty("syncKey", 2); // another node
  choose("New Tag…");
  type("  ");
  QTest::keyClick(&window, Qt::Key_Return);
  EXPECT_EQ(commits(), QStringList());

  choose("New Tag…");
  type(" enemy ");
  QTest::keyClick(&window, Qt::Key_Return);
  EXPECT_EQ(commits(), QStringList{"enemy"});
  // The one the active node has is still news to the others.
  choose("goal");
  EXPECT_EQ(commits(), (QStringList{"enemy", "goal"}));
}

TEST_F(PhTagFieldTest, ATagIsGivenAColorFromItsMenu) {
  QQmlComponent component(&engine);
  component.setData(R"(
import QtQml
QtObject {
    property var all: ({goal: "#ff0000"})
    property var given: []
    function choices(tag) {
        return [{name: "", label: "None", color: "", isCurrent: tag !== "goal"},
                {name: "red", label: "Red", color: "#ff0000", isCurrent: tag === "goal"}]
    }
    function set(tag, name) { given = given.concat([tag + "=" + name]) }
}
)",
                    QUrl("qrc:/colors-stub.qml"));
  const std::unique_ptr<QObject> colors(component.create());
  ASSERT_NE(colors, nullptr) << component.errorString().toStdString();
  menu->setProperty("tagColors", QVariant::fromValue(colors.get()));

  show(R"(value: "goal"; canSelect: true)");
  auto *chip = root->findChild<QQuickItem *>("tagChip");
  ASSERT_NE(chip, nullptr);
  const auto drawn = [&] {
    return chip->property("iconColor").value<QColor>();
  };
  const auto plain = [&] {
    return chip->property("textColor").value<QColor>();
  };
  EXPECT_EQ(drawn(), QColor("#ff0000"));
  EXPECT_NE(plain(), QColor("#ff0000"));

  menu->setProperty("chooseBeside", "Red");
  choose("Color");
  menu->setProperty("chooseBeside", "None");
  choose("Color");
  EXPECT_EQ(
      colors->property("given").value<QJSValue>().toVariant().toStringList(),
      (QStringList{"goal=red", "goal="}));
  EXPECT_EQ(commits(), QStringList()) << "the node keeps its tag";

  // One without, though every object of the language has something called that.
  root->setProperty("value", "constructor");
  EXPECT_EQ(drawn(), plain());
  // Several tags at once have no one colour.
  root->setProperty("value", "goal");
  root->setProperty("mixed", true);
  EXPECT_EQ(drawn(), plain());
  choose("goal");
  EXPECT_FALSE(offered().contains("Color"));
}

// The menu itself: a separator counts as a row, and a name is shown as it is.
TEST(PhRowMenu, ItAnswersWithTheRowThatWasChosen) {
  QJSEngine engine;
  engine.globalObject().setProperty("chosen", -2);
  const QJSValue done = engine.evaluate("(function(i) { chosen = i })");
  const QVariantList rows{
      QVariantMap{{"text", "R&B"}, {"detail", "3"}, {"isCurrent", true}},
      QVariantMap{{"isSeparator", true}}, QVariantMap{{"text", "New Tag"}}};
  const auto chosen = [&] {
    return engine.globalObject().property("chosen").toInt();
  };
  PhEditor::instance().showRowMenu(rows, done);
  auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  ASSERT_NE(menu, nullptr);
  const QList<QAction *> actions = menu->actions();
  ASSERT_EQ(actions.size(), 3);
  EXPECT_EQ(actions[0]->text(), "R&&B\t3");
  EXPECT_EQ(menu->activeAction(), actions[0]);
  EXPECT_TRUE(actions[1]->isSeparator());
  menu->setActiveAction(actions[2]);
  QTest::keyClick(menu, Qt::Key_Return);
  EXPECT_TRUE(QTest::qWaitFor([&] { return chosen() == 2; }));

  PhEditor::instance().showRowMenu(rows, done);
  ASSERT_NE(QApplication::activePopupWidget(), nullptr);
  QTest::keyClick(QApplication::activePopupWidget(), Qt::Key_Escape);
  EXPECT_TRUE(QTest::qWaitFor([&] { return chosen() == -1; }));
}

TEST(PhRowMenu, ARowOpensItsOwnBesideIt) {
  QJSEngine engine;
  engine.globalObject().setProperty("chosen", "");
  const QJSValue done =
      engine.evaluate("(function(i, own) { chosen = i + \":\" + own })");
  const QVariantList colors{QVariantMap{{"text", "None"}},
                            QVariantMap{{"text", "Red"},
                                        {"icon", "circle.filled"},
                                        {"iconColor", "#ff0000"},
                                        {"isCurrent", true}}};
  const QVariantList rows{QVariantMap{{"text", "New Tag"}},
                          QVariantMap{{"text", "Color"}, {"rows", colors}}};
  PhEditor::instance().showRowMenu(rows, done);
  auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  ASSERT_NE(menu, nullptr);
  ASSERT_EQ(menu->actions().size(), 2);
  QMenu *beside = menu->actions()[1]->menu();
  ASSERT_NE(beside, nullptr);
  ASSERT_EQ(beside->actions().size(), 2);
  EXPECT_TRUE(beside->actions()[0]->icon().isNull());
  const QIcon icon = beside->actions()[1]->icon();
  ASSERT_FALSE(icon.isNull());
  EXPECT_EQ(icon.pixmap(14).toImage().pixelColor(7, 7), QColor("#ff0000"));

  menu->setActiveAction(menu->actions()[1]);
  QTest::keyClick(menu, Qt::Key_Right);
  ASSERT_TRUE(QTest::qWaitFor([&] { return beside->isVisible(); }));
  beside->setActiveAction(beside->actions()[1]);
  QTest::keyClick(beside, Qt::Key_Return);
  EXPECT_TRUE(QTest::qWaitFor([&] {
    return engine.globalObject().property("chosen").toString() == "1:1";
  }));
}

TEST_F(PhTagFieldTest, ARowSaysWhenNoNodeHasItsTag) {
  const auto shown = [&](const char *value) {
    create(QString(R"(prop: ({name: "tag", typeName: "string", value: "%1",
                              meta: {widget: "tag"}})
                      sceneTags: () => [{tag: "goal", count: 1}])")
               .arg(value));
    return editor();
  };
  QQuickItem *row = shown("goal");
  ASSERT_NE(row, nullptr);
  EXPECT_FALSE(row->property("isUnknown").toBool());
  row = shown("gaol");
  ASSERT_NE(row, nullptr);
  EXPECT_TRUE(row->property("isUnknown").toBool());
  row = shown("");
  ASSERT_NE(row, nullptr);
  EXPECT_FALSE(row->property("isUnknown").toBool());
  EXPECT_EQ(
      row->findChild<QQuickItem *>("tagChip")->property("text").toString(),
      "Any");

  // Where nobody knows the scene, it is a text.
  create(R"(prop: ({name: "tag", typeName: "string", value: "goal",
                    meta: {widget: "tag"}}))");
  ASSERT_NE(editor(), nullptr);
  EXPECT_FALSE(editor()->property("isUnknown").isValid());
}

TEST_F(PhPropertyRowTest, ATempoIsWorkedOutFromItsBeats) {
  create(R"(prop: ({name: "tempo", typeName: "double", value: 0,
      widgetSource: 8, meta: {widget: "tempo", min: 0, step: 1}})
      property var sent: []
      commit: function(name, value) { sent.push(name + "=" + value) })");
  QQuickItem *field = editor();
  ASSERT_NE(field, nullptr);
  QVariant likely;
  QMetaObject::invokeMethod(field, "likelyBeats",
                            Q_RETURN_ARG(QVariant, likely));
  EXPECT_EQ(likely.toInt(), 16) << "at 120 rather than at 60";
  QMetaObject::invokeMethod(field, "commitBeats", Q_ARG(QVariant, 14));
  QCoreApplication::processEvents();
  EXPECT_EQ(root->property("sent").value<QJSValue>().toVariant().toList(),
            QVariantList{"tempo=105"});

  // Of nothing there is none.
  QVariantMap prop =
      root->property("prop").value<QJSValue>().toVariant().toMap();
  prop["widgetSource"] = 0;
  root->setProperty("prop", prop);
  QMetaObject::invokeMethod(field, "commitBeats", Q_ARG(QVariant, 14));
  QCoreApplication::processEvents();
  EXPECT_EQ(
      root->property("sent").value<QJSValue>().toVariant().toList().size(), 1);
}

TEST_F(PhPropertyRowTest, AnExpressionIsShownAndTypedUnderTheValue) {
  create(R"(prop: ({name: "position", typeName: "Vector3f",
      value: {x: 1, y: 2, z: 3}, meta: {},
      expressions: [{key: "position.x", part: "X", text: "time * 2",
                     result: "4", error: "", driving: true}]})
      property var sent: []
      commitExpression: function(key, text) { sent.push(key + "=" + text) })");
  const auto named = [&](const char *name) -> QQuickItem * {
    QList<QQuickItem *> items;
    collectItems(root.get(), items);
    for (auto *item : items)
      if (item->objectName() == name)
        return item;
    return nullptr;
  };
  auto *field = named("expression");
  ASSERT_NE(field, nullptr);
  EXPECT_EQ(field->property("text").toString(), "time * 2");
  EXPECT_FALSE(named("expressionError")->isVisible());
  EXPECT_FALSE(root->property("pDriven").toBool()) << "only its x is";

  window.resize(400, 80);
  window.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
  field->forceActiveFocus();
  field->setProperty("text", "time * 3");
  QVariantMap prop =
      root->property("prop").value<QJSValue>().toVariant().toMap();
  QVariantMap formula = prop["expressions"].toList()[0].toMap();
  formula["result"] = "5";
  prop["expressions"] = QVariantList{formula};
  root->setProperty("prop", prop);
  QCoreApplication::processEvents();
  ASSERT_EQ(named("expression"), field) << "not made anew under the hand";
  EXPECT_EQ(field->property("text").toString(), "time * 3");
  QMetaObject::invokeMethod(field, "editingFinished");
  QCoreApplication::processEvents();
  EXPECT_EQ(root->property("sent").value<QJSValue>().toVariant().toList(),
            QVariantList{"position.x=time * 3"});

  formula["error"] = "There is no object called Nobody";
  prop["expressions"] = QVariantList{formula};
  root->setProperty("prop", prop);
  QCoreApplication::processEvents();
  EXPECT_TRUE(named("expressionError")->isVisible());

  // A link stays one when what it is linked to is typed anew.
  formula["error"] = "";
  formula["link"] = true;
  formula["text"] = "@Slider.value";
  prop["expressions"] = QVariantList{formula};
  root->setProperty("prop", prop);
  QCoreApplication::processEvents();
  EXPECT_EQ(field->property("text").toString(), "@Slider.value");
  field->setProperty("text", "@Knob.value");
  QMetaObject::invokeMethod(field, "editingFinished");
  QCoreApplication::processEvents();
  EXPECT_EQ(
      root->property("sent").value<QJSValue>().toVariant().toList().back(),
      "position.x=<-> @Knob.value");

  root->setProperty("compact", true);
  QCoreApplication::processEvents();
  EXPECT_EQ(editor()->property("text").toString(), "X \u2194 @Slider.value");
}

// ⚠️ A credential in a list is masked whichever editor its rows get. A map whose
// value type the panel could not read fell back to plain text rows, and the
// RFID keys showed their bytes.
// The row outlives the edit, so the pick has to leave it bound to the model.
TEST_F(PhPropertyRowTest, AFieldPickedFromFollowsTheUndo) {
  QQmlComponent menu(&engine);
  menu.setData(R"(
import QtQml
QtObject {
    function showChoiceMenu(options, current, done, item) { done(2) }
}
)",
               QUrl("qrc:/menu-stub.qml"));
  const std::unique_ptr<QObject> stub(menu.create());
  ASSERT_NE(stub, nullptr) << menu.errorString().toStdString();
  engine.rootContext()->setContextProperty("editor", stub.get());

  QQmlComponent component(&engine);
  component.setData(R"(
import QtQuick
import PhantomEditor
Item {
    id: host
    property int value: 0
    property alias shown: field.currentText
    function pick() { field.open() }
    PhComboField {
        id: field
        model: ["Add", "Alpha", "Multiply"]
        currentIndex: host.value
        onActivated: i => host.value = i
    }
}
)",
                    QUrl("qrc:/combo-test.qml"));
  const std::unique_ptr<QObject> host(component.create());
  ASSERT_NE(host, nullptr) << component.errorString().toStdString();

  ASSERT_TRUE(QMetaObject::invokeMethod(host.get(), "pick"));
  EXPECT_EQ(host->property("value").toInt(), 2);
  EXPECT_EQ(host->property("shown").toString(), "Multiply");
  host->setProperty("value", 1);
  EXPECT_EQ(host->property("shown").toString(), "Alpha");

  // By the keys too, where the focus has come to it.
  for (QQuickItem *item : host->findChildren<QQuickItem *>())
    if (item->activeFocusOnTab()) {
      QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
      QCoreApplication::sendEvent(item, &down);
    }
  EXPECT_EQ(host->property("shown").toString(), "Multiply");
}

// A row that is an object of its own has the rows of its properties, which say
// what they changed; and an edit does not make them anew under the hand.
TEST_F(PhPropertyRowTest, ARecordHasRowsAndSaysWhichOfThemChanged) {
  const auto cues = [](const char *second) {
    return QString(R"(({name: "cues", typeName: "list", elementKind: "record",
        resizable: true, meta: {}, value: [
          [{name: "name", typeName: "string", value: "Dark", meta: {}},
           {name: "duration", typeName: "double", value: 1, meta: {}}],
          [{name: "name", typeName: "string", value: "%1", meta: {}},
           {name: "preset", typeName: "ref", refTypeName: "X", value: "",
            valueName: "None", meta: {}}]]}))")
        .arg(second);
  };
  create("property var calls: []\nfunction shown(text) { prop = eval(text) }\n"
         "prop: " +
         cues("Day") + R"(
    refCandidatesFor: t => []
    commitListElementValue: (n, i, v) => calls.push([n, i, v])
    commitListMove: (n, from, to) => calls.push([n, from, to])
    commitListRemove: (n, i) => calls.push([n, "remove", i])
    editEnd: () => calls.push(["end"]))");
  const auto rows = [&](const char *name) {
    QList<QQuickItem *> items, found;
    collectItems(root.get(), items);
    for (auto *item : items)
      if (item->property("pName").toString() == name)
        found << item;
    return found;
  };
  const auto calls = [&] {
    QCoreApplication::processEvents();
    return root->property("calls").value<QJSValue>().toVariant().toList();
  };
  ASSERT_EQ(rows("name").size(), 2);
  ASSERT_EQ(rows("duration").size(), 1);
  ASSERT_EQ(rows("preset").size(), 1);
  EXPECT_TRUE(rows("preset")[0]->property("pRefEditable").toBool());

  QMetaObject::invokeMethod(rows("name")[1], "doCommit",
                            Q_ARG(QVariant, QVariant("Dawn")));
  QMetaObject::invokeMethod(rows("name")[1], "doEditEnd");
  QVariantList sent = calls();
  ASSERT_EQ(sent.size(), 2);
  EXPECT_EQ(sent[0].toList()[0].toString(), "cues");
  EXPECT_EQ(sent[0].toList()[1].toInt(), 1);
  EXPECT_EQ(sent[0].toList()[2].toMap()["member"].toString(), "name");
  EXPECT_EQ(sent[0].toList()[2].toMap()["value"].toString(), "Dawn");
  EXPECT_EQ(sent[1].toList()[0].toString(), "end") << "after what it is of";

  const auto before = rows("name");
  QMetaObject::invokeMethod(root.get(), "shown",
                            Q_ARG(QVariant, QVariant(cues("Dawn"))));
  EXPECT_EQ(rows("name"), before) << "the same fields go on";
  EXPECT_EQ(before[1]
                ->property("prop")
                .value<QJSValue>()
                .toVariant()
                .toMap()["value"]
                .toString(),
            "Dawn");

  // Up by one, which the first cannot go.
  QList<QQuickItem *> items, up;
  collectItems(root.get(), items);
  for (auto *item : items)
    if (item->objectName() == "moveUp")
      up << item;
  ASSERT_EQ(up.size(), 2);
  EXPECT_FALSE(up[0]->isEnabled());
  ASSERT_TRUE(up[1]->isEnabled());
  QMetaObject::invokeMethod(up[1], "click");
  sent = calls();
  ASSERT_EQ(sent.size(), 3);
  EXPECT_EQ(sent[2].toList()[1].toInt(), 1);
  EXPECT_EQ(sent[2].toList()[2].toInt(), 0);
}

// A list of texts is edited with what one text is, by the same metadata.
TEST_F(PhPropertyRowTest, ARowOfAListIsEditedAsItsValueWouldBe) {
  QQmlComponent menu(&engine);
  menu.setData(R"(
import QtQml
QtObject {
    property var labels: []
    property int choose: 0
    property string dragKey: "drag"
    property string activeDrag: ""
    function widgetUrl(name) { return "" }
    function thumbnailForResource(id, size) { return "" }
    function makeObjectDrag(a, b, c, d) { return "" }
    function showChoiceMenu(shown, current, done, item) { labels = shown; done(choose) }
}
)",
               QUrl("qrc:/menu-stub.qml"));
  const std::unique_ptr<QObject> stub(menu.create());
  ASSERT_NE(stub, nullptr) << menu.errorString().toStdString();
  engine.addImageProvider("phicon", new PhIconProvider);
  engine.rootContext()->setContextProperty("editor", stub.get());

  const auto show = [&](const QString &meta, const QString &options) {
    create(QString(R"(property var calls: []
        prop: ({name: "doors", typeName: "list", value: ["a"],
                elementKind: "string", resizable: true, meta: {%1}, %2})
        rowNow: name => ({options: ["a", "b", "c"], optionLabels: ["A", "B", "C"]})
        commitListAppend: (n, v) => calls.push(v ?? "empty")
        commitListElementValue: (n, i, v) => calls.push(v))")
               .arg(meta, options));
  };
  const auto has = [&](const char *kind) {
    QList<QQuickItem *> items;
    collectItems(root.get(), items);
    return std::ranges::any_of(items, [&](const QQuickItem *item) {
      return QString(item->metaObject()->className()).startsWith(kind);
    });
  };
  const auto add = [&](int choose) {
    stub->setProperty("choose", choose);
    QList<QQuickItem *> items;
    collectItems(root.get(), items);
    for (auto *item : items)
      if (item->objectName() == "addRow")
        QMetaObject::invokeMethod(item, "click");
    QCoreApplication::processEvents();
  };
  const auto labels = [&] {
    return stub->property("labels")
        .value<QJSValue>()
        .toVariant()
        .toStringList();
  };
  const auto calls = [&] {
    return root->property("calls").value<QJSValue>().toVariant().toStringList();
  };
  const QString options = R"(options: ["a", "b"], optionLabels: ["A", "B"])";

  show(R"(widget: "path", pathMode: "directory")", "");
  EXPECT_TRUE(has("PhPathField"));
  add(0);
  EXPECT_EQ(calls(), QStringList{"empty"}) << "there is nothing to choose from";
  show(R"(widget: "serialPort")", "");
  EXPECT_TRUE(has("PhSerialPortField"));
  show(R"(widget: "asset")", options);
  EXPECT_TRUE(has("PhAssetPathField"));

  // Only what is offered, as it is now.
  show("", options);
  EXPECT_TRUE(has("PhComboField"));
  add(1);
  EXPECT_EQ(labels(), (QStringList{"B", "C"}));
  EXPECT_EQ(calls(), QStringList{"c"});

  // Or something else, which is typed into the row.
  show(R"(widget: "editableOptions")", options);
  EXPECT_TRUE(has("PhEditableOptionsField"));
  add(2);
  EXPECT_EQ(labels().size(), 3);
  EXPECT_EQ(calls(), QStringList{"empty"});
}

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
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
