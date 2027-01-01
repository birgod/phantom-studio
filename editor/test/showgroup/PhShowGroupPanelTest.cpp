#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "showgroup/PhShowGroupModel.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>

#include <QApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

PhShowMachine machine(const std::string &name, PhShowRole role,
                      double clockMs) {
  PhShowMachine one;
  one.name = name;
  one.role = role;
  one.address = "192.168.0.12";
  one.clockMs = clockMs;
  one.roundTripMs = 0.31;
  one.condition = {"Show", "1.0", 1, 59.94f, 60.0f, false, 0};
  return one;
}

std::vector<PhShowMachine> stage() {
  std::vector<PhShowMachine> all{
      machine("Stage", PhShowRole::Leader, 0.0),
      machine("Left", PhShowRole::Follower, 0.17),
      machine("Right", PhShowRole::Follower, 0.21),
      machine("Ceiling", PhShowRole::Follower, 12.0),
      machine("Foyer", PhShowRole::Follower, -1.0),
      machine("ロビー", PhShowRole::Follower, 0.4),
  };
  all[0].isHere = true;
  all[2].condition.isLate = true;
  all[2].condition.fps = 41.0f;
  all[2].condition.dropped = 312;
  all[4].isPresent = false;
  all[4].heardAgo = 200.0;
  all[5].remark = "It has another project open: Old Show";
  return all;
}

QVariantMap row(const QVariantList &rows, qsizetype index) {
  return rows[index].toMap();
}

// What the panel asks of the editor's state, and of the model.
class State : public QObject {
  Q_OBJECT
public:
  int asked = 0;
  Q_INVOKABLE void requestSettings(const QString &section) {
    asked += section == "ShowGroupSettings";
  }
};
class Machines : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool active MEMBER active NOTIFY changed)
  Q_PROPERTY(QString status MEMBER status NOTIFY changed)
  Q_PROPERTY(int level MEMBER level NOTIFY changed)
  Q_PROPERTY(QVariantList machines MEMBER machines NOTIFY changed)
public:
  bool active = false;
  QString status = "This machine plays by itself";
  int level = 0;
  QVariantList machines;
signals:
  void changed();
};

class PhShowGroupPanelTest : public ::testing::Test {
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
    engine.rootContext()->setContextProperty("editorState", &state);
    engine.rootContext()->setContextProperty("showGroupModel", &model);
    QObject::connect(&engine, &QQmlEngine::warnings, &engine,
                     [this](const QList<QQmlError> &errors) {
                       for (const QQmlError &error : errors)
                         warnings += error.toString() + "\n";
                     });
    QQmlComponent component(&engine,
                            QUrl("qrc:/src/showgroup/ShowGroupPanel.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    panel.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(panel, nullptr);
    panel->setParentItem(window.contentItem());
    window.show();
    resize(900, 190);
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
  }
  void TearDown() override {
    panel.reset();
    EXPECT_EQ(warnings.toStdString(), "");
  }
  void resize(int width, int height) {
    window.resize(width, height);
    panel->setSize(QSizeF(width, height));
    settle();
  }
  void settle() {
    QCoreApplication::processEvents();
    window.grabWindow();
  }
  static void find(QQuickItem *item, const QString &name,
                   std::vector<QQuickItem *> &into) {
    if (item->objectName() == name && item->isVisible())
      into.push_back(item);
    for (QQuickItem *child : item->childItems())
      find(child, name, into);
  }
  std::vector<QQuickItem *> all(const QString &name) const {
    std::vector<QQuickItem *> found;
    find(panel.get(), name, found);
    return found;
  }
  void save(const char *variable) {
    if (const QString file = qEnvironmentVariable(variable); !file.isEmpty())
      EXPECT_TRUE(window.grabWindow().save(file));
  }

  PhTheme theme;
  State state;
  Machines model;
  QString warnings;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> panel;
};

} // namespace

TEST(PhShowGroupModelTest, EachMachineSaysWhatToLookInto) {
  const QVariantList rows = PhShowGroupModel::rowsOf(stage());
  ASSERT_EQ(rows.size(), 6);
  EXPECT_EQ(row(rows, 0)["role"].toString(), "Leader");
  EXPECT_EQ(row(rows, 0)["clock"].toString(), ""); // it is the clock
  EXPECT_EQ(row(rows, 0)["level"].toInt(), 0);
  EXPECT_EQ(row(rows, 1)["clock"].toString(), "± 0.17 ms");
  EXPECT_EQ(row(rows, 1)["rate"].toString(), "59.9 of 60");
  EXPECT_EQ(row(rows, 1)["level"].toInt(), 0);
  EXPECT_EQ(row(rows, 2)["state"].toString(), "It does not keep up");
  EXPECT_EQ(row(rows, 2)["dropped"].toString(), "312");
  EXPECT_EQ(row(rows, 3)["state"].toString(), "Its clock may be off");
  EXPECT_EQ(row(rows, 4)["state"].toString(),
            "Gone; last heard from 3 min ago");
  EXPECT_EQ(row(rows, 4)["level"].toInt(), 2);
  EXPECT_EQ(row(rows, 4)["rate"].toString(), "");
  EXPECT_EQ(row(rows, 5)["state"].toString(),
            "It has another project open: Old Show");
}

TEST_F(PhShowGroupPanelTest, ItSaysWhatItIsForUntilThereIsAGroup) {
  EXPECT_EQ(all("empty").size(), 1u);
  EXPECT_TRUE(all("machines").empty());
  save("PH_PANEL_IMAGE_EMPTY");
  QQuickItem *settings = all("settings").at(0);
  QTest::mouseClick(&window, Qt::LeftButton, {},
                    settings->mapToScene({10, 10}).toPoint());
  EXPECT_EQ(state.asked, 1);
}

TEST_F(PhShowGroupPanelTest, ItListsTheMachinesAtAnyWidth) {
  model.active = true;
  model.status = "Leading 4; 1 gone";
  model.level = 1;
  model.machines = PhShowGroupModel::rowsOf(stage());
  emit model.changed();
  settle();
  EXPECT_TRUE(all("empty").empty());
  // With what stands above them.
  EXPECT_EQ(all("name").size(), 7u);
  save("PH_PANEL_IMAGE");
  for (const int width : {900, 500, 300}) {
    resize(width, 190);
    for (const QQuickItem *cell : all("state")) {
      EXPECT_LE(cell->mapToScene({cell->width(), 0}).x(), width);
      EXPECT_GT(cell->width(), 30) << width;
    }
  }
  save("PH_PANEL_IMAGE_NARROW");
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  PhEditor::configureQtQuickControlsStyle();
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

#include "PhShowGroupPanelTest.moc"
