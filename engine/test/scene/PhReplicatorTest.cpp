// A prefab once for every row of a table, kept up with it.

#include "PhEngine.hpp"
#include "os/PhFilePath.hpp"
#include "resource/control/PhTableResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhReplicatorComponent3d.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/PhSceneCompositeArchive.hpp"
#include "scene/composite/components/PhLayoutLayerComponent.hpp"
#include "scene/composite/components/PhPrefabLayerComponent.hpp"
#include "scene/composite/components/PhReplicatorLayerComponent.hpp"
#include "scene/composite/components/PhSolidColorLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "scene/prefab/PhPrefabRows.hpp"
#include "scene/prefab/PhPrefabServer.hpp"
#include "scene/prefab/PhPrefabUse.hpp"
#include "PhProject.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Names = std::vector<std::string>;

class PhReplicatorTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.display = PhEngineDisplay::Off;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    root = fs::temp_directory_path() /
           (std::string("PhReplicatorTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Show"));
    ASSERT_NE(PhEngine::instance().openProject(PhFilePath::toUtf8(root)),
              nullptr);
    scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    scene = std::make_shared<PhSceneComposite>();
    open("Canvas.asset", scene);
    writeCard();
    table = std::make_shared<PhTableResource>();
    table->setTable("title, color\nAda, #ff0000\nBob, #00ff00\nCy, #0000ff");
  }
  void TearDown() override {
    table.reset();
    scene.reset();
    scenes->closeAllScenes();
    PhEngine::instance().closeProject();
    fs::remove_all(root);
  }

  std::string pathOf(const std::string &name) const {
    return PhFilePath::toUtf8(root / "assets" / name);
  }
  void open(const std::string &name, const std::shared_ptr<PhScene> &made) {
    ASSERT_TRUE(scenes->registerScene(pathOf(name), made));
    ASSERT_TRUE(scenes->loadScene(made->id()));
  }
  static bool waitFor(const std::function<bool()> &done) {
    const auto end = std::chrono::steady_clock::now() + 8s;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      PhEngine::instance().update();
      std::this_thread::sleep_for(3ms);
    }
    return true;
  }

  // A plate, `color`, with a line of text on it, `title`, and its number.
  void writeCard(float height = 20.0f, bool isNumbered = true) {
    PhLayer card("Card");
    card.setSize({100.0f, height});
    auto color = std::make_shared<PhSolidColorLayerComponent>();
    card.addComponent(color);
    auto title = std::make_shared<PhTextLayerComponent>();
    title->setText("Nobody");
    card.createChild("Title")->addComponent(title);
    auto number = std::make_shared<PhTextLayerComponent>();
    card.createChild("Number")->addComponent(number);
    PhPrefabDefinition made;
    made.path = PhFilePath::shorten(pathOf("Card.prefab"));
    made.root =
        PhSceneNodeArchive::saveNode(card, PhSceneNodeArchive::resolver());
    made.controls = {"title = @[" + title->id() + "].text",
                     "color = @[" + color->id() + "].color",
                     "row = @[" + number->id() + "].text"};
    if (!isNumbered)
      made.controls.pop_back();
    ASSERT_TRUE(
        PhEngine::instance().getSubsystem<PhPrefabServer>().write(made));
  }
  PhReplicatorLayerComponent *replicator() {
    PhLayer *list = scene->rootLayer()->createChild("List");
    list->setSize({100.0f, 400.0f});
    auto made = std::make_shared<PhReplicatorLayerComponent>();
    list->addComponent(made);
    made->setPrefab(pathOf("Card.prefab"));
    made->setTable(table);
    return made.get();
  }
  static PhLayer *rowOf(PhReplicatorLayerComponent *list, size_t row) {
    return static_cast<PhLayer *>(list->prefabRows().node(row));
  }
  static Names titlesOf(PhReplicatorLayerComponent *list) {
    Names titles;
    for (const PhSceneNode *child : list->layer()->childNodes())
      if (list->prefabRows().made(*child))
        titles.push_back(static_cast<const PhLayer *>(child)
                             ->getComponentInChildren<PhTextLayerComponent>()
                             ->text());
    return titles;
  }

  fs::path root;
  PhSceneServer *scenes = nullptr;
  std::shared_ptr<PhSceneComposite> scene;
  std::shared_ptr<PhTableResource> table;
};

TEST_F(PhReplicatorTest, ThereIsOneForEachRowAsTheRowHasIt) {
  auto *list = replicator();
  EXPECT_EQ(titlesOf(list), (Names{"Ada", "Bob", "Cy"}));
  EXPECT_EQ(list->count(), 3);
  EXPECT_EQ(list->status().severity, PhSeverity::Ok);
  EXPECT_EQ(rowOf(list, 1)
                ->getComponentInChildren<PhSolidColorLayerComponent>()
                ->color(),
            PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  // The row's number, where no column is called that.
  EXPECT_EQ(rowOf(list, 2)
                ->getChild(0)
                ->findChild("Number")
                ->getComponentInChildren<PhTextLayerComponent>()
                ->text(),
            "3");
  // A number is text where text is wanted, and an empty cell is as the prefab.
  table->setValue(0, "title", PhVariant(12));
  table->setValue(1, "title", PhVariant());
  EXPECT_TRUE(
      waitFor([&] { return titlesOf(list) == Names{"12", "Nobody", "Cy"}; }));
}

TEST_F(PhReplicatorTest, ARowThatStaysGoesOnWhereverItIsThen) {
  auto *list = replicator();
  PhLayer *ada = rowOf(list, 0);
  PhLayer *cy = rowOf(list, 2);
  table->removeRow(1);
  ASSERT_TRUE(waitFor([&] { return list->count() == 2; }));
  EXPECT_EQ(rowOf(list, 0), ada);
  EXPECT_EQ(rowOf(list, 1), cy);
  // One before them.
  table->setCurrent("title\nNew\nCy\nAda");
  ASSERT_TRUE(waitFor([&] { return list->count() == 3; }));
  EXPECT_EQ(titlesOf(list), (Names{"New", "Cy", "Ada"}));
  table->setCurrent("title\nNewer\nNew\nCy\nAda");
  PhLayer *fresh = rowOf(list, 0);
  ada = rowOf(list, 2);
  ASSERT_TRUE(waitFor([&] { return list->count() == 4; }));
  EXPECT_EQ(rowOf(list, 1), fresh);
  EXPECT_EQ(rowOf(list, 3), ada);
  EXPECT_EQ(titlesOf(list), (Names{"Newer", "New", "Cy", "Ada"}));
  // One that changes is the same one still.
  table->setValue(3, "title", PhVariant(std::string("Eve")));
  ASSERT_TRUE(waitFor([&] { return titlesOf(list).back() == "Eve"; }));
  EXPECT_EQ(rowOf(list, 3), ada);
}

TEST_F(PhReplicatorTest, WithAKeyARowIsKnownWhateverElseChangesInIt) {
  table->setTable("id, title\n1, Ada\n2, Bob\n3, Cy");
  auto *list = replicator();
  list->setKey("id");
  PhLayer *ada = rowOf(list, 0);
  PhLayer *cy = rowOf(list, 2);
  table->setCurrent("id, title\n3, Cyril\n4, Dan\n1, Adele");
  ASSERT_TRUE(waitFor(
      [&] { return titlesOf(list) == Names{"Cyril", "Dan", "Adele"}; }));
  EXPECT_EQ(rowOf(list, 0), cy);
  EXPECT_EQ(rowOf(list, 2), ada);
}

TEST_F(PhReplicatorTest, ALayoutPutsThemInTheirPlaces) {
  auto *list = replicator();
  auto column = std::make_shared<PhLayoutLayerComponent>();
  column->setDirection(PhLayoutDirection::Column);
  column->setSpacing({0.0f, 5.0f});
  column->setPadding({0.0f, 0.0f});
  column->setFill(false);
  list->layer()->addComponent(column);
  scene->updateContent();
  EXPECT_FLOAT_EQ(
      std::abs(rowOf(list, 2)->position().y() - rowOf(list, 1)->position().y()),
      25.0f);
  // As a new size of the prefab has it.
  writeCard(40.0f);
  EXPECT_TRUE(waitFor([&] {
    scene->updateContent();
    return std::abs(rowOf(list, 2)->position().y() -
                    rowOf(list, 1)->position().y()) == 45.0f;
  }));
}

TEST_F(PhReplicatorTest, ItSaysWhatIsLeftOutAndWhatFits) {
  auto *list = replicator();
  list->setLimit(2);
  EXPECT_EQ(list->count(), 2);
  EXPECT_EQ(list->status().severity, PhSeverity::Warning);
  list->setLimit(100);
  EXPECT_EQ(list->status().severity, PhSeverity::Ok);
  table->setCurrent("nothing\n1");
  ASSERT_TRUE(waitFor([&] { return list->count() == 1; }));
  // The number is the row's, whatever the columns are.
  EXPECT_EQ(list->status().severity, PhSeverity::Ok);
  writeCard(20.0f, false);
  EXPECT_TRUE(
      waitFor([&] { return list->status().severity == PhSeverity::Warning; }));
  list->setPrefab("NotThere.prefab");
  EXPECT_EQ(list->status().severity, PhSeverity::Error);
  list->setTable({});
  EXPECT_EQ(list->count(), 0);
  EXPECT_EQ(list->layer()->childCount(), 0u);
}

TEST_F(PhReplicatorTest, RowsAreNotSavedAndAreTheSameOnesNextTime) {
  auto *list = replicator();
  list->layer()->createChild("Own");
  table->setValue(0, "title", PhVariant(std::string("Zoe")));
  ASSERT_TRUE(waitFor([&] { return titlesOf(list).front() == "Zoe"; }));
  const std::string row = rowOf(list, 1)->id();
  const std::string content = rowOf(list, 1)->getChild(0)->id();
  const PhArchive archive = PhSceneCompositeArchive::saveScene(*scene);
  EXPECT_EQ(archive.toJson().find("PrefabLayerComponent"), std::string::npos);
  EXPECT_NE(archive.toJson().find("Own"), std::string::npos);
  list->setTable({});
  list->setTable(table);
  EXPECT_EQ(rowOf(list, 1)->id(), row);
  EXPECT_EQ(rowOf(list, 1)->getChild(0)->id(), content);
  // Taken off, they go with it, and what else is there stays.
  PhLayer *layer = list->layer();
  layer->removeComponent(list);
  ASSERT_EQ(layer->childCount(), 1u);
  EXPECT_EQ(layer->getChild(0)->name(), "Own");
}

TEST_F(PhReplicatorTest, WhileItPlaysOnlyWhatIsNewStarts) {
  auto *list = replicator();
  ASSERT_TRUE(scenes->startScene(scene->id()));
  ASSERT_TRUE(waitFor(
      [&] { return scene->sceneState() == PhScene::SceneState::Running; }));
  const auto text = [&](size_t row) {
    return rowOf(list, row)->getComponentInChildren<PhTextLayerComponent>();
  };
  auto *ada = text(0);
  EXPECT_TRUE(ada->isStarted());
  // What is done to it as it plays is still there after others came.
  ada->setFontSize(99);
  table->setCurrent("title\nNew\nAda");
  ASSERT_TRUE(waitFor([&] { return titlesOf(list) == Names{"New", "Ada"}; }));
  table->setCurrent("title\nNew\nNewer\nAda");
  ada = text(1);
  ASSERT_TRUE(waitFor([&] { return list->count() == 3; }));
  EXPECT_EQ(text(2), ada);
  EXPECT_TRUE(text(1)->isStarted());
  EXPECT_TRUE(ada->isStarted());
  ASSERT_TRUE(scenes->stopScene(scene->id()));
  ASSERT_TRUE(waitFor(
      [&] { return scene->sceneState() == PhScene::SceneState::Stopped; }));
  EXPECT_NE(text(2)->fontSize(), 99);
  EXPECT_FALSE(text(2)->isStarted());
}

TEST_F(PhReplicatorTest, APrefabMayHaveOneInItButNotOfItself) {
  auto *list = replicator();
  PhLayer panel("Panel");
  auto inner = std::make_shared<PhReplicatorLayerComponent>();
  panel.addComponent(inner);
  inner->setPrefab(pathOf("Card.prefab"));
  ASSERT_TRUE(PhSceneNodeArchive::savePrefab(panel, pathOf("Panel.prefab")));
  PhLayer *use = scene->rootLayer()->createChild("Use");
  ASSERT_TRUE(PhPrefabUse::place(*use, pathOf("Panel.prefab")));
  auto &prefab = use->getComponent<PhPrefabLayerComponent>()->prefabUse();
  auto *held = static_cast<PhLayer *>(prefab.content())
                   ->getComponent<PhReplicatorLayerComponent>();
  ASSERT_TRUE(held);
  held->setTable(table);
  EXPECT_EQ(held->count(), 3);
  // Edited, its rows are its own still.
  prefab.setEditing(true);
  EXPECT_TRUE(phIsListed(*held->layer()));
  EXPECT_FALSE(phIsListed(*held->prefabRows().node(0)));
  held->setPrefab(pathOf("Panel.prefab"));
  ASSERT_TRUE(prefab.save());
  PhEngine::instance().update();
  held = static_cast<PhLayer *>(prefab.content())
             ->getComponent<PhReplicatorLayerComponent>();
  held->setTable(table);
  EXPECT_EQ(held->count(), 0);
  EXPECT_EQ(held->status().severity, PhSeverity::Error);
  // Nor by rows of what has it.
  list->setPrefab(pathOf("Panel.prefab"));
  EXPECT_EQ(list->count(), 3);
}

TEST_F(PhReplicatorTest, In3dEachIsAStepFurther) {
  PhNode3d lamp("Lamp");
  lamp.transform().setPosition({0.0f, 2.0f, 0.0f});
  auto light = std::make_shared<PhLightComponent3d>();
  lamp.addComponent(light);
  PhPrefabDefinition made;
  made.path = PhFilePath::shorten(pathOf("Lamp.prefab"));
  made.root =
      PhSceneNodeArchive::saveNode(lamp, PhSceneNodeArchive::resolver());
  made.controls = {"power = @[" + light->id() + "].intensity"};
  ASSERT_TRUE(PhEngine::instance().getSubsystem<PhPrefabServer>().write(made));
  auto stage = std::make_shared<PhScene3d>();
  open("Stage.asset", stage);
  auto list = std::make_shared<PhReplicatorComponent3d>();
  stage->rootNode()->createChild("Lamps")->addComponent(list);
  list->setPrefab(pathOf("Lamp.prefab"));
  auto powers = std::make_shared<PhTableResource>();
  powers->setTable("power\n1\n2.5\n4");
  list->setTable(powers);
  ASSERT_EQ(list->count(), 3);
  const auto at = [&](size_t row) {
    return static_cast<PhNode3d *>(list->prefabRows().node(row));
  };
  EXPECT_EQ(at(2)->transform().position(), PhVector3f(2.0f, 2.0f, 0.0f));
  EXPECT_EQ(at(1)->getComponentInChildren<PhLightComponent3d>()->intensity(),
            2.5f);
  list->setSpacing({0.0f, 0.0f, 3.0f});
  EXPECT_EQ(at(2)->transform().position(), PhVector3f(0.0f, 2.0f, 6.0f));
  powers->removeRow(0);
  ASSERT_TRUE(waitFor([&] { return list->count() == 2; }));
  EXPECT_EQ(at(1)->transform().position(), PhVector3f(0.0f, 2.0f, 3.0f));
}

} // namespace
