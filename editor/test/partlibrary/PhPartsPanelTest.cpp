// A library of parts as the panel shows it, and a part dropped into a project.

#include "PhEditor.hpp"
#include "common/PhDragItem.hpp"
#include "common/PhIconProvider.hpp"
#include "partlibrary/PhPartsModel.hpp"
#include "partlibrary/PhSavePartDialog.hpp"
#include "theme/PhTheme.hpp"
#include "timeline/PhPartMotions.hpp"
#include <PhEngine.hpp>
#include <animation/PhAnimationTrack.hpp>
#include <animation/PhTimeline.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <command/PhCommand.hpp>
#include <math/PhExpression.hpp>
#include <os/PhFilePath.hpp>
#include <scene/PhSceneNodeArchive.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>
#include <scene/prefab/PhPartLibrary.hpp>
#include <scene/prefab/PhPrefabServer.hpp>
#include <scene/prefab/PhPrefabUse.hpp>
#include <PhProject.hpp>

#include <QApplication>
#include <QImage>
#include <QLineEdit>
#include <QPushButton>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

// What the panel asks of the editor.
class Editor : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool projectOpen MEMBER projectOpen NOTIFY changed)
public:
  bool projectOpen = true;
  Q_INVOKABLE QString makeAssetDrag(const QString &path, const QString &type) {
    return QString("%1|%2").arg(path, type);
  }
  Q_INVOKABLE QString dragPreview(const QVariantMap &) { return {}; }
  Q_INVOKABLE void beginDrag(const QString &) {}
  Q_INVOKABLE void endDrag() {}
signals:
  void changed();
};

class PhPartsPanelTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    top = fs::temp_directory_path() /
          (std::string("PhPartsPanelTest_") +
           ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(top);
    fs::create_directories(top / "project/assets");
    userBefore = PhFilePath::userRoot();
    exeBefore = PhFilePath::exeRoot();
    PhFilePath::setUserRoot(top / "user");
    PhFilePath::setExeRoot(top / "exe");
    ASSERT_TRUE(PhProject::create(text(top / "project"), "Show"));
    ASSERT_NE(PhEngine::instance().openProject(text(top / "project")), nullptr);
    model = std::make_unique<PhPartsModel>();
  }
  void TearDown() override {
    panel.reset();
    model.reset();
    PhEngine::instance().closeProject();
    PhFilePath::setUserRoot(userBefore);
    PhFilePath::setExeRoot(exeBefore);
    fs::remove_all(top);
    EXPECT_EQ(warnings.toStdString(), "");
  }

  static std::string text(const fs::path &path) {
    return PhFilePath::toUtf8(path);
  }
  void addPart(const std::string &name, const std::string &description,
               const QColor &color = {},
               const std::vector<std::string> &tags = {}) {
    const PhLayer layer(name);
    const std::string prefab = text(top / (name + ".prefab"));
    ASSERT_TRUE(PhSceneNodeArchive::savePrefab(layer, prefab));
    std::string error;
    const std::string folder =
        PhEngine::instance().getSubsystem<PhPartLibrary>().save(
            prefab, name, description, tags, error);
    ASSERT_NE(folder, "") << error;
    if (color.isValid()) {
      QImage picture(256, 96, QImage::Format_ARGB32);
      picture.fill(color);
      ASSERT_TRUE(
          picture.save(QString::fromStdString(folder + "/picture.png")));
    }
  }

  void open() {
    ASSERT_TRUE(theme.load(qEnvironmentVariable("PH_PANEL_THEME", "dark")));
    qmlRegisterSingletonType<QObject>(
        "Phantom", 1, 0, "Theme",
        [this](QQmlEngine *, QJSEngine *) -> QObject * {
          QQmlEngine::setObjectOwnership(&theme, QQmlEngine::CppOwnership);
          return &theme;
        });
    engine.addImageProvider("phicon", new PhIconProvider);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("editorState", &editor);
    engine.rootContext()->setContextProperty("editor", &editor);
    engine.rootContext()->setContextProperty("partsModel", model.get());
    QObject::connect(&engine, &QQmlEngine::warnings, &engine,
                     [this](const QList<QQmlError> &errors) {
                       for (const QQmlError &error : errors)
                         warnings += error.toString() + "\n";
                     });
    QQmlComponent component(&engine,
                            QUrl("qrc:/src/partlibrary/PartsPanel.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    panel.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(panel, nullptr);
    panel->setParentItem(window.contentItem());
    window.show();
    resize(560, 330);
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
  }
  void resize(int width, int height) {
    window.resize(width, height);
    panel->setSize(QSizeF(width, height));
    settle();
  }
  void settle() {
    QTest::qWait(60); // the pictures are read beside
    window.grabWindow();
  }
  void picture(const char *variable) {
    if (const QString file = qEnvironmentVariable(variable); !file.isEmpty())
      EXPECT_TRUE(window.grabWindow().save(file));
  }
  int shown() {
    return panel->findChild<QQuickItem *>("grid")->property("count").toInt();
  }

  fs::path top, userBefore, exeBefore;
  PhTheme theme;
  Editor editor;
  std::unique_ptr<PhPartsModel> model;
  QString warnings;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> panel;
};

TEST_F(PhPartsPanelTest, ThePartsAreThereAndASearchLeavesTheOnesThatFit) {
  model->refresh();
  open();
  EXPECT_EQ(shown(), 0);
  EXPECT_TRUE(model->isEmpty());
  picture("PH_PANEL_IMAGE_EMPTY");
  addPart("Name Title", "Says who is speaking", "#c0392b");
  addPart("Clock", "The time of day", "#2980b9");
  addPart("時計とカウントダウン", "残り時間", "#27ae60");
  addPart("Plain", "");
  model->refresh();
  settle();
  EXPECT_EQ(shown(), 4);
  picture("PH_PANEL_IMAGE");
  auto *grid = panel->findChild<QQuickItem *>("grid");
  grid->setProperty("chosenId", model->parts()[0].toMap()["id"]);
  settle();
  EXPECT_EQ(panel->findChild<QQuickItem *>("about")->property("text"),
            "The time of day");
  resize(170, 420);
  picture("PH_PANEL_IMAGE_NARROW");
  model->setSearch("time DAY");
  settle();
  EXPECT_EQ(shown(), 1);
  model->setSearch("nothing");
  settle();
  EXPECT_EQ(shown(), 0);
  EXPECT_FALSE(model->isEmpty());
}

TEST_F(PhPartsPanelTest, ATagLeavesThePartsThatHaveIt) {
  addPart("Gold", "", "#c0392b", {"title", "awards"});
  addPart("Clock", "", "#2980b9", {"time"});
  addPart("Bars", "", "#27ae60", {"lower third", "title", "title"});
  addPart("Strip", "", "#8e44ad", {"title", "lower third"});
  model->refresh();
  open();
  // One of a single part is no choice.
  EXPECT_EQ(model->tags(), (QStringList{"title", "lower third"}));
  const auto press = [&](const QString &tag) {
    for (QQuickItem *chip :
         panel->findChild<QQuickItem *>("tags")->childItems())
      if (chip->property("modelData") == tag) {
        const QPointF at = chip->mapToScene({chip->width() / 2, 5});
        QTest::mouseClick(&window, Qt::LeftButton, {}, at.toPoint());
        settle();
        return;
      }
    FAIL() << tag.toStdString();
  };
  press("lower third");
  EXPECT_EQ(model->tag().toStdString(), "lower third");
  EXPECT_EQ(shown(), 2);
  picture("PH_PANEL_IMAGE_TAGS");
  model->setSearch("bars");
  settle();
  EXPECT_EQ(shown(), 1);
  press("title");
  model->setSearch("");
  settle();
  EXPECT_EQ(shown(), 3);
  press("title");
  EXPECT_EQ(model->tag(), "");
  EXPECT_EQ(shown(), 4);
  model->setTag("time");
  EXPECT_EQ(model->tag(), "");
}

// A prefab that has a "shown", as the titles of the library do.
TEST_F(PhPartsPanelTest, ATitleComesAndGoesInATimeline) {
  PhLayer made("Title");
  PhPrefabDefinition definition;
  definition.path = "assets://Title.prefab";
  definition.root =
      PhSceneNodeArchive::saveNode(made, PhSceneNodeArchive::resolver());
  definition.controls = {"shown = @[" + made.id() + "].opacity"};
  auto &prefabs = PhEngine::instance().getSubsystem<PhPrefabServer>();
  ASSERT_TRUE(prefabs.write(definition));
  definition.path = "assets://Still.prefab";
  definition.controls = {"size = @[" + made.id() + "].opacity"};
  ASSERT_TRUE(prefabs.write(definition));

  PhSceneComposite scene;
  PhLayer *canvas = scene.createLayer("Canvas");
  auto host = std::make_shared<PhTimelineLayerComponent>();
  host->setAutoPlay(false);
  canvas->addComponent(host);
  PhLayer *title = canvas->createChild("Title");
  PhLayer *still = canvas->createChild("Still");
  ASSERT_TRUE(PhPrefabUse::place(*title, "assets://Title.prefab"));
  ASSERT_TRUE(PhPrefabUse::place(*still, "assets://Still.prefab"));
  PhComponent *part = PhPartMotions::partOf(*title);
  ASSERT_NE(part, nullptr);
  EXPECT_EQ(PhPartMotions::partOf(*part), part);
  EXPECT_EQ(PhPartMotions::partOf(*still), nullptr);
  EXPECT_EQ(PhPartMotions::partOf(*canvas), nullptr);

  std::vector<std::unique_ptr<PhCommand>> steps;
  const auto put = [&](const char *motion, double time) {
    const auto *found = PhPartMotions::find(motion);
    ASSERT_TRUE(found);
    auto placed = PhPartMotions::placed(
        scene, host.get(), {title->id(), still->id()}, *found, time, "Test");
    ASSERT_TRUE(placed.step);
    EXPECT_EQ(placed.keys.size(), 2u);
    placed.step->execute();
    steps.push_back(std::move(placed.step));
  };
  const auto at = [&](double time) {
    const auto &tracks = host->player().activeTimeline().tracks();
    EXPECT_EQ(tracks.size(), 1u);
    EXPECT_EQ(tracks[0].target, part->id());
    for (const PhTimelineClip &clip : tracks[0].clips)
      if (const auto *keys = clip.animation.findTrack("values[shown]"))
        return PhExpressionValue::from(keys->sample(time - clip.start))->v[0];
    return -1.0;
  };
  put("templateIn", 1.0);
  EXPECT_NEAR(at(0.0), 0.0, 1e-6);
  EXPECT_NEAR(at(1.6), 0.5, 1e-3);
  EXPECT_NEAR(at(5.0), 1.0, 1e-6);
  put("templateOut", 4.0);
  EXPECT_NEAR(at(3.0), 1.0, 1e-6);
  EXPECT_NEAR(at(4.4), 0.5, 1e-3);
  EXPECT_NEAR(at(9.0), 0.0, 1e-6);
  // One that is still on its way goes from where it is.
  put("templateOut", 1.6);
  EXPECT_NEAR(at(1.6), 0.5, 1e-3);
  EXPECT_NEAR(at(2.4), 0.0, 1e-6);
  while (!steps.empty()) {
    steps.back()->undo();
    steps.pop_back();
  }
  EXPECT_TRUE(host->player().activeTimeline().tracks().empty());
}

TEST_F(PhPartsPanelTest, ADroppedPartIsTheProjectsAndAnyOtherItemStays) {
  addPart("Clock", "");
  model->refresh();
  const PhDragItem items[] = {
      PhDragItem::asset(model->parts()[0].toMap()["prefab"].toString(), ""),
      PhDragItem::asset("/somewhere/a.png", "ImageTextureResource")};
  const auto brought =
      PhDragItem::parseAll(PhDragItem::brought(PhDragItem::describe(items)));
  ASSERT_EQ(brought.size(), 2u);
  EXPECT_EQ(PhFilePath::shorten(brought[0].path.toStdString()),
            "assets://Parts/Clock/Clock.prefab");
  EXPECT_TRUE(fs::exists(brought[0].path.toStdString()));
  EXPECT_EQ(brought[1].path, "/somewhere/a.png");
  const QString other = PhDragItem::describe(std::span(items + 1, 1));
  EXPECT_EQ(PhDragItem::brought(other), other);
}

TEST_F(PhPartsPanelTest, OneAddedToTheProjectIsShownThere) {
  addPart("Clock", "");
  model->refresh();
  QString added;
  QObject::connect(model.get(), &PhPartsModel::added,
                   [&](const QString &path) { added = path; });
  model->addToProject(model->parts()[0].toMap()["id"].toString());
  EXPECT_EQ(PhFilePath::shorten(added.toStdString()),
            "assets://Parts/Clock/Clock.prefab");
}

TEST_F(PhPartsPanelTest, SavingSaysWhenItWouldTakeAnothersPlace) {
  addPart("Clock", "");
  PhSavePartDialog dialog("Clock");
  auto *save = dialog.findChild<QPushButton *>();
  for (QPushButton *button : dialog.findChildren<QPushButton *>())
    if (button->text() == "Replace")
      save = button;
  EXPECT_EQ(save->text(), "Replace");
  auto *name = dialog.findChildren<QLineEdit *>().at(0);
  name->setText("Clock 2");
  EXPECT_EQ(save->text(), "Save");
  name->setText("  ");
  EXPECT_FALSE(save->isEnabled());
  dialog.findChildren<QLineEdit *>().at(2)->setText("time, , big show ");
  EXPECT_EQ(dialog.tags(), (std::vector<std::string>{"time", "big show"}));
}

} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  PhEditor::configureQtQuickControlsStyle();
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

#include "PhPartsPanelTest.moc"
