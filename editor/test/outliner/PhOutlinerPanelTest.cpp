#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "outliner/PhOutlinerModel.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/PhSceneServer.hpp>

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlPropertyMap>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <map>
#include <memory>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

constexpr auto kSceneName = "outliner-panel-test";

class PhOutlinerPanelTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    ASSERT_NE(scenes, nullptr);
    auto scene = std::make_shared<PhScene3d>();
    const auto add = [&](const char *name, const char *tag) {
      scene->createNode(name)->setTag(tag);
    };
    add("Rock", "obstacle");
    add("Table", "obstacle");
    add("Lamp", "");
    add("A name that is much longer than the panel it is shown in is wide",
        "goal");
    ASSERT_TRUE(scenes->registerScene(kSceneName, scene));
    ASSERT_TRUE(theme.load("dark"));
    model = std::make_unique<PhOutlinerModel>();
    model->refresh();
    model->setKeyExpanded(QString("scene:") + kSceneName, true);

    engine.addImageProvider(PhIconProvider::providerId, new PhIconProvider);
    QQmlComponent stub(&engine);
    stub.setData(R"(
import QtQml
QtObject {
    property string activeDrag: ""
    property var tagColors: ({all: {goal: "#ff0000"}})
}
)",
                 QUrl("qrc:/editor-stub.qml"));
    editor.reset(stub.create());
    ASSERT_NE(editor, nullptr) << stub.errorString().toStdString();
    state.insert("projectOpen", true);
    QQmlContext *context = engine.rootContext();
    context->setContextProperty("theme", &theme);
    context->setContextProperty("outlinerModel", model.get());
    context->setContextProperty("editorState", &state);
    context->setContextProperty("editor", editor.get());

    QQmlComponent component(&engine,
                            QUrl("qrc:/src/outliner/OutlinerPanel.qml"));
    panel.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(panel, nullptr) << component.errorString().toStdString();
    window.resize(300, 240);
    panel->setParentItem(window.contentItem());
    panel->setSize(QSizeF(300, 240));
    window.show();
    // What is open is put back when the tree changes; here it does not.
    QCoreApplication::processEvents();
    QMetaObject::invokeMethod(panel.get(), "syncTreeView");
    ASSERT_TRUE(QTest::qWaitFor([&] { return tags().size() == 3; }));
  }

  void TearDown() override {
    panel.reset();
    if (auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>())
      scenes->unregisterScene(kSceneName);
  }

  static void collect(QQuickItem *item, const QString &name,
                      QList<QQuickItem *> &into) {
    if (item->objectName() == name)
      into << item;
    for (QQuickItem *child : item->childItems())
      collect(child, name, into);
  }

  // What is drawn of each tag, by the tag: its icon, and its word.
  struct Tag {
    QQuickItem *icon;
    QQuickItem *word;
  };
  std::multimap<QString, Tag> tags() const {
    QList<QQuickItem *> icons;
    collect(panel.get(), "tagIcon", icons);
    std::multimap<QString, Tag> tags;
    for (QQuickItem *icon : icons) {
      QList<QQuickItem *> words;
      collect(icon->parentItem(), "tagText", words);
      if (icon->isVisible() && words.size() == 1)
        tags.emplace(words[0]->property("text").toString(),
                     Tag{icon, words[0]});
    }
    return tags;
  }

  void click(QQuickItem *item, Qt::KeyboardModifiers modifiers = {}) {
    QTest::mouseClick(
        &window, Qt::LeftButton, modifiers,
        item->mapToScene({item->width() / 2, item->height() / 2}).toPoint());
  }

  PhTheme theme;
  QQmlPropertyMap state;
  std::unique_ptr<PhOutlinerModel> model;
  QQmlEngine engine;
  std::unique_ptr<QObject> editor;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> panel;
};

TEST_F(PhOutlinerPanelTest, AClickOnATagShowsOnlyTheNodesWithIt) {
  ASSERT_EQ(tags().count("obstacle"), 2u);
  // With a key held it is a row like any other, picked along with the others.
  click(tags().find("obstacle")->second.word, Qt::ControlModifier);
  EXPECT_EQ(model->property("searchText").toString(), "");

  click(tags().find("obstacle")->second.word);
  EXPECT_EQ(model->property("searchText").toString(), "tag:obstacle");
  ASSERT_TRUE(QTest::qWaitFor([&] { return tags().size() == 2; }));
  EXPECT_EQ(tags().count("goal"), 0u);

  // Again: all of them.
  click(tags().find("obstacle")->second.icon);
  EXPECT_EQ(model->property("searchText").toString(), "");
  EXPECT_TRUE(QTest::qWaitFor([&] { return tags().size() == 3; }));
}

TEST_F(PhOutlinerPanelTest, ANameThatTakesTheRoomLeavesTheIconOfTheTag) {
  const Tag goal = tags().find("goal")->second;
  const Tag obstacle = tags().find("obstacle")->second;
  EXPECT_FALSE(goal.word->isVisible());
  EXPECT_TRUE(obstacle.word->isVisible());
  EXPECT_EQ(goal.icon->property("color").value<QColor>(), QColor("#ff0000"));
  EXPECT_EQ(obstacle.icon->property("color").value<QColor>(),
            theme.color("textFaint"));
  // Clear of the lock and the eye.
  EXPECT_LE(goal.icon->mapToItem(panel.get(), {goal.icon->width(), 0}).x(),
            panel->width() - 46);

  click(goal.icon);
  EXPECT_EQ(model->property("searchText").toString(), "tag:goal");
}

} // namespace

int main(int argc, char **argv) {
  // The editor's own: macOS's needs a window that is on a screen.
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
