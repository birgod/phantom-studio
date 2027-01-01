// What Home points at when it comes up, and the keys from there.

#include "common/PhEditorState.hpp"
#include "common/PhIconProvider.hpp"
#include "theme/PhTheme.hpp"

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>
#include <memory>

#include <gtest/gtest.h>

namespace {

QVariantMap project(const QString &name, bool exists = true) {
  return {{"name", name}, {"path", "/projects/" + name}, {"exists", exists}};
}

class PhHomeWorkbenchTest : public ::testing::Test {
protected:
  // As the window does: the page first, what it shows after.
  void show(const QVariantList &recent) {
    ASSERT_TRUE(theme.load("dark"));
    qmlRegisterSingletonType<QObject>(
        "Phantom", 1, 0, "Theme",
        [this](QQmlEngine *, QJSEngine *) -> QObject * {
          QQmlEngine::setObjectOwnership(&theme, QQmlEngine::CppOwnership);
          return &theme;
        });
    PhIconProvider::install(&engine);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("editorState", &state);
    QQmlComponent component(&engine,
                            QUrl("qrc:/src/workbench/HomeWorkbench.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    home.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(home, nullptr) << component.errorString().toStdString();
    home->setParentItem(window.contentItem());
    home->setSize({1200, 800});
    window.resize(1200, 800);
    window.show();
    window.requestActivate();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&window));

    state.setRecentProjects(recent);
    state.setTemplates({QVariantMap{{"id", ""},
                                    {"name", "Empty"},
                                    {"description", ""},
                                    {"plugin", ""}},
                        QVariantMap{{"id", "3d"},
                                    {"name", "3D"},
                                    {"description", ""},
                                    {"plugin", ""}}});
    state.setNewProjectLocation("/projects");
    settle();
  }

  void settle() {
    for (int i = 0; i < 4; ++i)
      QCoreApplication::processEvents();
  }
  static QQuickItem *under(QQuickItem *item, const QString &name) {
    if (item->objectName() == name)
      return item;
    for (QQuickItem *child : item->childItems())
      if (QQuickItem *found = under(child, name))
        return found;
    return nullptr;
  }
  QQuickItem *box(const QString &name) const { return under(home.get(), name); }
  // The name of what has the keyboard; empty when nothing of the page does.
  QString focused() const {
    const QQuickItem *item = window.activeFocusItem();
    return item ? item->objectName() : QString();
  }
  bool chosen(const QString &id) const {
    const QQuickItem *card = box("template:" + id);
    return card && card->property("chosen").toBool();
  }
  bool canCreate() const { return box("createButton")->isEnabled(); }
  void key(Qt::Key key) {
    QTest::keyClick(&window, key);
    settle();
  }
  void click(const QString &name) {
    const QQuickItem *item = box(name);
    ASSERT_NE(item, nullptr) << name.toStdString();
    // Lays the page out, which is otherwise left to the next frame.
    window.grabWindow();
    QTest::mouseClick(
        &window, Qt::LeftButton, {},
        item->mapToScene({item->width() / 2, item->height() / 2}).toPoint());
    settle();
  }

  PhEditorState state;
  PhTheme theme;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> home;
};

} // namespace

TEST_F(PhHomeWorkbenchTest, TheProjectOpenedLastIsAPressOfEnterAway) {
  show({project("latest"), project("older")});
  EXPECT_EQ(focused(), "recent0");
  EXPECT_FALSE(chosen(""));
  EXPECT_FALSE(chosen("3d"));

  QSignalSpy opened(&state, &PhEditorState::openRecentRequested);
  key(Qt::Key_Return);
  ASSERT_EQ(opened.count(), 1);
  EXPECT_EQ(opened[0][0].toString(), "/projects/latest");
}

TEST_F(PhHomeWorkbenchTest, NothingIsChosenWithoutARecentProject) {
  show({});
  EXPECT_EQ(focused(), "");
  EXPECT_FALSE(chosen(""));
  EXPECT_FALSE(chosen("3d"));
  EXPECT_FALSE(canCreate());
}

TEST_F(PhHomeWorkbenchTest, AProjectThatIsGoneIsPassedOver) {
  show({project("gone", false), project("a"), project("lost", false),
        project("b")});
  EXPECT_EQ(focused(), "recent1");
  key(Qt::Key_Down);
  EXPECT_EQ(focused(), "recent3");
  key(Qt::Key_Down);
  EXPECT_EQ(focused(), "recent3");
  key(Qt::Key_Up);
  EXPECT_EQ(focused(), "recent1");
  key(Qt::Key_Up);
  EXPECT_EQ(focused(), "recent1");
}

TEST_F(PhHomeWorkbenchTest, ATemplateChosenTakesOverFromTheProject) {
  show({project("latest")});
  click("template:");
  EXPECT_TRUE(chosen(""));
  EXPECT_EQ(focused(), "template:");
  EXPECT_TRUE(canCreate());
}

TEST_F(PhHomeWorkbenchTest, NamingAProjectStartsItFromTheFirstRealTemplate) {
  show({project("latest")});
  emit state.newProjectFormShown();
  settle();
  EXPECT_EQ(focused(), "nameField");
  EXPECT_TRUE(chosen("3d"));

  QSignalSpy created(&state, &PhEditorState::createProjectRequested);
  key(Qt::Key_Return);
  ASSERT_EQ(created.count(), 1);
  EXPECT_EQ(created[0][2].toString(), "3d");
}

TEST_F(PhHomeWorkbenchTest, ThePageStartsOverOnceAProjectOpensOrCloses) {
  show({project("older")});
  click("nameField");
  EXPECT_TRUE(chosen("3d"));

  state.setRecentProjects({project("made"), project("older")});
  state.setProject(true, "made", "/projects/made");
  settle();
  EXPECT_EQ(focused(), "recent0");
  EXPECT_FALSE(chosen("3d"));

  // Open already: Enter goes back to it.
  QSignalSpy back(&state, &PhEditorState::dockWorkbenchRequested);
  key(Qt::Key_Return);
  EXPECT_EQ(back.count(), 1);

  click("nameField");
  state.setProject(false, {}, {});
  settle();
  EXPECT_EQ(focused(), "recent0");
  EXPECT_FALSE(chosen("3d"));
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
