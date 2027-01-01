// A prefab used in several places: each is as its file has it, but for what
// the prefab lets out.

#include "PhEngine.hpp"
#include "animation/PhAnimationBinding.hpp"
#include "command/PhCommandServer.hpp"
#include "command/component/PhDetachPrefabCommand.hpp"
#include "command/component/PhRemoveComponentCommand.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "graph/PhGraphValue.hpp"
#include "os/PhFilePath.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhPrefabComponent3d.hpp"
#include "scene/PhDropServer.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/PhSceneCompositeArchive.hpp"
#include "scene/composite/components/PhPrefabLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShaderGraphLayerComponent.hpp"
#include "scene/composite/components/PhSolidColorLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "scene/prefab/PhPrefabServer.hpp"
#include "scene/prefab/PhPrefabUse.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Members = std::map<std::string, PhVariant>;

constexpr uint32_t kToSelect = static_cast<uint32_t>(PhNodeFlag::NotSelectable);

PhVariant valuesOf(Members values) {
  return PhVariant(std::make_shared<Members>(std::move(values)));
}

class PhPrefabTest : public ::testing::Test {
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
           (std::string("PhPrefabTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Show"));
    ASSERT_NE(PhEngine::instance().openProject(PhFilePath::toUtf8(root)),
              nullptr);
    scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    scene = std::make_shared<PhSceneComposite>();
    open("Canvas.asset", scene);
  }
  void TearDown() override {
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
  bool waitFor(const std::function<bool()> &done) {
    const auto end = std::chrono::steady_clock::now() + 8s;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      PhEngine::instance().update();
      std::this_thread::sleep_for(3ms);
    }
    return true;
  }

  // A plate with a line of text on it, which it lets out as "title", and its
  // colour, "plate".
  void writePlate(const std::string &text = "Name",
                  const std::string &name = "Plate.prefab") {
    auto plate = std::make_unique<PhLayer>("Plate");
    plate->setPosition({40.0f, 30.0f});
    plate->setSize({200.0f, 50.0f});
    auto color = std::make_shared<PhSolidColorLayerComponent>();
    color->setColor({0.0f, 0.0f, 1.0f, 1.0f});
    plate->addComponent(color);
    PhLayer *line = plate->createChild("Title");
    auto title = std::make_shared<PhTextLayerComponent>();
    title->setText(text);
    line->addComponent(title);
    PhPrefabDefinition made;
    made.path = PhFilePath::shorten(pathOf(name));
    made.root =
        PhSceneNodeArchive::saveNode(*plate, PhSceneNodeArchive::resolver());
    made.controls = {"title = @[" + title->id() + "].text: What it says",
                     "plate = @[" + color->id() + "].color"};
    ASSERT_TRUE(prefabs().write(made));
  }
  static PhPrefabServer &prefabs() {
    return PhEngine::instance().getSubsystem<PhPrefabServer>();
  }
  // As dropping the file into the scene does.
  PhLayer *drop(const std::string &name = "Plate.prefab") {
    PhDropPayload payload;
    payload.kind = PhDropPayload::Kind::Asset;
    payload.path = pathOf(name);
    auto outcome = PhEngine::instance().getSubsystem<PhDropServer>().resolve(
        PhDropTarget::SceneComposite, payload);
    return outcome.node2d
               ? scene->rootLayer()->addChild(std::move(outcome.node2d))
               : nullptr;
  }
  static PhPrefabLayerComponent *useOf(PhLayer *layer) {
    return layer ? layer->getComponent<PhPrefabLayerComponent>() : nullptr;
  }
  static PhLayer *contentOf(PhLayer *layer) {
    return static_cast<PhLayer *>(useOf(layer)->prefabUse().content());
  }
  static std::string textOf(PhLayer *layer) {
    auto *text = layer->getComponentInChildren<PhTextLayerComponent>();
    return text ? text->text() : "none";
  }

  fs::path root;
  PhSceneServer *scenes = nullptr;
  std::shared_ptr<PhSceneComposite> scene;
};

TEST_F(PhPrefabTest, EveryUseFollowsTheFile) {
  writePlate();
  PhLayer *one = drop();
  PhLayer *other = drop();
  ASSERT_TRUE(useOf(one) && useOf(other));
  EXPECT_EQ(one->name(), "Plate");
  EXPECT_EQ(one->position(), PhVector2f(40.0f, 30.0f));
  EXPECT_EQ(one->size(), PhVector2f(200.0f, 50.0f));
  EXPECT_EQ(contentOf(one)->position(), PhVector2f(0.0f, 0.0f));
  EXPECT_EQ(textOf(one), "Name");
  EXPECT_NE(contentOf(one)->id(), contentOf(other)->id());
  writePlate("Another");
  EXPECT_TRUE(waitFor(
      [&] { return textOf(one) == "Another" && textOf(other) == "Another"; }));
  // Gone, it stays as it was, and says so.
  fs::remove(pathOf("Plate.prefab"));
  EXPECT_TRUE(waitFor(
      [&] { return useOf(one)->status().severity == PhSeverity::Error; }));
  EXPECT_EQ(textOf(one), "Another");
  writePlate("Back");
  EXPECT_TRUE(waitFor([&] { return textOf(one) == "Back"; }));
}

TEST_F(PhPrefabTest, WhatItLetsOutIsEachOnesOwn) {
  writePlate();
  PhLayer *one = drop();
  PhLayer *other = drop();
  auto *use = useOf(one);
  EXPECT_EQ(phValueJson(use->parameters()),
            R"([{"default":"Name","description":"What it says","name":"title",)"
            R"("type":"text"},{"default":[0.0,0.0,1.0,1.0],"description":"",)"
            R"("name":"plate","type":"color"}])");
  use->setValues(valuesOf({{"title", PhVariant(std::string("Ada"))},
                           {"plate", *phValueFromJson("[1, 0, 0, 0.5]")}}));
  EXPECT_EQ(textOf(one), "Ada");
  EXPECT_EQ(textOf(other), "Name");
  EXPECT_EQ(contentOf(one)->getComponent<PhSolidColorLayerComponent>()->color(),
            PhColor(1.0f, 0.0f, 0.0f, 0.5f));
  // It is kept as the prefab changes, and what is not given follows.
  writePlate("Another");
  ASSERT_TRUE(waitFor([&] { return textOf(other) == "Another"; }));
  EXPECT_EQ(textOf(one), "Ada");
  use->setValues({});
  EXPECT_EQ(textOf(one), "Another");
  EXPECT_EQ(contentOf(one)->getComponent<PhSolidColorLayerComponent>()->color(),
            PhColor(0.0f, 0.0f, 1.0f, 1.0f));
}

TEST_F(PhPrefabTest, TheSceneSavesTheUseAndNotWhatItShows) {
  writePlate();
  PhLayer *one = drop();
  useOf(one)->setValues(valuesOf({{"title", PhVariant(std::string("Ada"))}}));
  const std::string contentId = contentOf(one)->id();
  const PhArchive archive = PhSceneCompositeArchive::saveScene(*scene);
  EXPECT_EQ(archive.toJson().find("TextLayerComponent"), std::string::npos);

  writePlate("Another");
  auto again = std::make_shared<PhSceneComposite>();
  scenes->unregisterScene(pathOf("Canvas.asset"));
  scene = again;
  ASSERT_TRUE(PhSceneCompositeArchive::loadScene(*again, archive));
  open("Again.asset", again);
  one = again->rootLayer()->getChild(0);
  ASSERT_TRUE(useOf(one));
  EXPECT_EQ(textOf(one), "Ada");
  // The ids are the same wherever it is opened.
  EXPECT_NE(contentOf(one)->id(), "");
  EXPECT_EQ(contentOf(one)->id().size(), contentId.size());
}

TEST_F(PhPrefabTest, WhatItShowsHasTheSameIdsEachTimeItIsMade) {
  writePlate();
  PhLayer *one = drop();
  const std::string before = contentOf(one)->id();
  const std::string child = contentOf(one)->getChild(0)->id();
  const std::string path = useOf(one)->prefab();
  useOf(one)->setPrefab("");
  EXPECT_EQ(contentOf(one), nullptr);
  EXPECT_EQ(one->childCount(), 0u);
  useOf(one)->setPrefab(path);
  EXPECT_EQ(contentOf(one)->id(), before);
  EXPECT_EQ(contentOf(one)->getChild(0)->id(), child);
}

TEST_F(PhPrefabTest, NobodyPicksWhatIsInIt) {
  writePlate();
  PhLayer *one = drop();
  one->setPosition({500.0f, 300.0f});
  EXPECT_EQ(scene->pickLayer({500.0f, 300.0f}, kToSelect), one);
  // A pointer of a running scene is another matter.
  EXPECT_NE(scene->pickLayer({500.0f, 300.0f}), one);
  EXPECT_EQ(scene->pickLayersInRect({0, 0}, {900, 900}, kToSelect).size(), 1u);
  const PhSceneObjectDirectory listed = scenes->getObjectDirectory(scene->id());
  for (const auto &entry : listed.objects)
    if (entry.name == "Title") {
      EXPECT_TRUE(entry.hiddenInHierarchy);
    }
}

TEST_F(PhPrefabTest, EditingAUseChangesThePrefab) {
  writePlate();
  PhLayer *one = drop();
  PhLayer *other = drop();
  useOf(one)->setValues(valuesOf({{"title", PhVariant(std::string("Ada"))}}));
  auto *use = useOf(one);
  use->setEditing(true);
  ASSERT_TRUE(use->isEditing());
  // As the prefab has it, to be seen and saved with the scene.
  EXPECT_EQ(textOf(one), "Name");
  EXPECT_TRUE(phIsListed(*contentOf(one)));
  EXPECT_EQ(use->exposed(),
            (std::vector<std::string>{"title = @Title.text: What it says",
                                      "plate = @Plate.color"}));
  // Written back as it reads, it is of the same.
  const std::string line = "note = @Title.text";
  auto lines = use->exposed();
  const auto held = use->controls();
  lines.push_back(line);
  use->setExposed(lines);
  lines.pop_back();
  use->setExposed(lines);
  EXPECT_EQ(use->controls(), held);
  auto *text = one->getComponentInChildren<PhTextLayerComponent>();
  text->setText("Changed");
  text->setFontSize(77);
  use->expose(text->id(), "fontSize");
  EXPECT_TRUE(use->isExposed(text->id(), "fontSize"));
  use->unexpose(
      contentOf(one)->getComponent<PhSolidColorLayerComponent>()->id(),
      "color");
  EXPECT_EQ(textOf(other), "Name");
  ASSERT_TRUE(use->savePrefab());
  EXPECT_FALSE(use->isEditing());
  EXPECT_EQ(textOf(one), "Ada");
  ASSERT_TRUE(waitFor([&] { return textOf(other) == "Changed"; }));
  useOf(other)->setValues(valuesOf({{"fontSize", PhVariant(20)}}));
  EXPECT_EQ(other->getComponentInChildren<PhTextLayerComponent>()->fontSize(),
            20);
  EXPECT_EQ(one->getComponentInChildren<PhTextLayerComponent>()->fontSize(),
            77);
  EXPECT_EQ(phValueJson(useOf(other)->parameters()).find("plate"),
            std::string::npos);
  // One put in now stands where the first did.
  EXPECT_EQ(drop()->position(), PhVector2f(40.0f, 30.0f));
}

TEST_F(PhPrefabTest, WhatIsBeingEditedIsSavedWithTheScene) {
  writePlate();
  PhLayer *one = drop();
  useOf(one)->setEditing(true);
  one->getComponentInChildren<PhTextLayerComponent>()->setText("Half done");
  const PhArchive archive = PhSceneCompositeArchive::saveScene(*scene);
  auto again = std::make_shared<PhSceneComposite>();
  scenes->unregisterScene(pathOf("Canvas.asset"));
  scene = again;
  ASSERT_TRUE(PhSceneCompositeArchive::loadScene(*again, archive));
  open("Again.asset", again);
  one = again->rootLayer()->getChild(0);
  ASSERT_TRUE(useOf(one)->isEditing());
  EXPECT_EQ(one->childCount(), 1u);
  EXPECT_EQ(textOf(one), "Half done");
  EXPECT_EQ(useOf(one)->exposed().size(), 2u);
  useOf(one)->setEditing(false);
  EXPECT_EQ(textOf(one), "Name");
  EXPECT_EQ(one->childCount(), 1u);
}

TEST_F(PhPrefabTest, DetachedItIsNodesAsAnyAndBackAgain) {
  writePlate();
  PhLayer *one = drop();
  useOf(one)->setValues(valuesOf({{"title", PhVariant(std::string("Ada"))}}));
  PhLayer *content = contentOf(one);
  PhDetachPrefabCommand detach(one);
  detach.execute();
  EXPECT_EQ(useOf(one), nullptr);
  ASSERT_EQ(one->childCount(), 1u);
  EXPECT_TRUE(phIsListed(*content));
  EXPECT_EQ(textOf(one), "Ada");
  writePlate("Another");
  std::this_thread::sleep_for(600ms);
  PhEngine::instance().update();
  EXPECT_EQ(textOf(one), "Ada");
  detach.undo();
  ASSERT_TRUE(useOf(one));
  EXPECT_EQ(one->childCount(), 1u);
  EXPECT_FALSE(phIsListed(*contentOf(one)));
  // Taken off without that, what it showed goes with it.
  one->removeComponent(useOf(one));
  EXPECT_EQ(one->childCount(), 0u);
}

TEST_F(PhPrefabTest, ItIsTakenOffAndPutBackWithTheCommandsOfAnyComponent) {
  writePlate();
  PhLayer *one = drop();
  PhRemoveComponentCommand remove(one, 0);
  remove.execute();
  EXPECT_EQ(one->childCount(), 0u);
  remove.undo();
  ASSERT_TRUE(useOf(one));
  EXPECT_EQ(one->childCount(), 1u);
  EXPECT_EQ(textOf(one), "Name");
}

TEST_F(PhPrefabTest, AnAnimationMovesWhatItLetsOut) {
  writePlate();
  PhLayer *one = drop();
  PhAnimationBinding binding("values[plate]", useOf(one)->id());
  binding.resolve(scene.get());
  ASSERT_TRUE(binding.valid());
  binding.apply(PhVariant(std::make_shared<PhColor>(0.5f, 0.25f, 0.0f, 1.0f)));
  EXPECT_EQ(contentOf(one)->getComponent<PhSolidColorLayerComponent>()->color(),
            PhColor(0.5f, 0.25f, 0.0f, 1.0f));
  EXPECT_EQ(textOf(one), "Name");
}

// By its name, in brackets, as a timeline has it.
TEST_F(PhPrefabTest, AValueOfAGraphIsLetOutToo) {
  auto look = std::make_unique<PhLayer>("Look");
  auto drawn = std::make_shared<PhShaderGraphLayerComponent>();
  drawn->setValue("rays", PhVariant(12.0));
  drawn->setValue("ink", PhVariant(std::make_shared<std::vector<PhVariant>>(
                             std::vector<PhVariant>{0.1, 0.2, 0.3, 1.0})));
  drawn->setValue("other", PhVariant(5.0));
  look->addComponent(drawn);
  PhPrefabDefinition made;
  made.path = PhFilePath::shorten(pathOf("Look.prefab"));
  made.root =
      PhSceneNodeArchive::saveNode(*look, PhSceneNodeArchive::resolver());
  made.controls = {"rays = @[" + drawn->id() + "].values[rays]: How many",
                   "ink = @[" + drawn->id() + "].values[ink]",
                   "speed = @[" + drawn->id() + "].values[speed]"};
  ASSERT_TRUE(prefabs().write(made));

  PhLayer *one = drop("Look.prefab");
  PhLayer *two = drop("Look.prefab");
  PhPrefabUse *use = PhPrefabUse::of(*useOf(one));
  ASSERT_TRUE(use);
  const auto valueOf = [&](PhLayer *layer, const std::string &name) {
    const auto all =
        contentOf(layer)->getComponent<PhShaderGraphLayerComponent>()->values();
    const auto members = all.getAs<Members>();
    const auto found = members->find(name);
    return found == members->end() ? std::string("none")
                                   : phValueText(found->second);
  };
  const std::string ink = valueOf(two, "ink");
  EXPECT_EQ(use->controlNames(),
            (std::vector<std::string>{"rays", "ink", "speed"}));
  const PhVariant described = use->parameters();
  const auto list = described.getAs<std::vector<PhVariant>>();
  ASSERT_EQ(list->size(), 3u);
  const auto first = list->at(0).getAs<Members>();
  EXPECT_EQ(first->at("type").toString(), "float");
  EXPECT_EQ(first->at("description").toString(), "How many");
  EXPECT_EQ(first->at("default").toDouble(), 12.0);
  EXPECT_EQ(list->at(1).getAs<Members>()->at("type").toString(), "float4");

  // One use has it otherwise; what it does not name, and the other, stay.
  use->setValues(valuesOf(
      {{"rays", 30.0},
       {"speed", 2.0},
       {"ink", PhVariant(std::make_shared<PhColor>(1.0f, 0.0f, 0.0f, 1.0f))}}));
  EXPECT_EQ(valueOf(one, "rays"), phValueText(PhVariant(30.0)));
  EXPECT_EQ(valueOf(one, "speed"), phValueText(PhVariant(2.0)));
  EXPECT_NE(valueOf(one, "ink"), ink);
  EXPECT_EQ(valueOf(one, "other"), phValueText(PhVariant(5.0)));
  EXPECT_EQ(valueOf(two, "rays"), phValueText(PhVariant(12.0)));
  // And as the prefab has it again: one it gives none is the graph's own.
  use->setValues(valuesOf({}));
  EXPECT_EQ(valueOf(one, "rays"), phValueText(PhVariant(12.0)));
  EXPECT_EQ(valueOf(one, "ink"), ink);
  EXPECT_EQ(valueOf(one, "speed"), "none");

  // As a person reads and writes them.
  use->setEditing(true);
  const auto shown = use->shownControls();
  ASSERT_EQ(shown.size(), 3u);
  EXPECT_TRUE(shown[0].ends_with(".values[rays]: How many")) << shown[0];
  EXPECT_EQ(shown[0].find(drawn->id()), std::string::npos) << shown[0];
  const auto lines = use->controls();
  use->setControls({});
  use->setShownControls(shown);
  EXPECT_EQ(use->controls(), lines);
  auto *own = contentOf(one)->getComponent<PhShaderGraphLayerComponent>();
  EXPECT_TRUE(PhPrefabUse::canLetOut(*own, "values[other]"));
  EXPECT_FALSE(PhPrefabUse::canLetOut(*own, "values[noSuchThing]"));
  EXPECT_FALSE(PhPrefabUse::canLetOut(*own, "nothing[rays]"));
  use->letOut(own->id(), "values[other]");
  EXPECT_TRUE(use->isLetOut(own->id(), "values[other]"));
  EXPECT_EQ(use->controlNames().back(), "other");
}

TEST_F(PhPrefabTest, OnlyWhatCanBeWrittenDownIsLetOut) {
  writePlate();
  PhLayer *one = drop();
  auto *text = one->getComponentInChildren<PhTextLayerComponent>();
  EXPECT_TRUE(PhPrefabUse::canLetOut(*text, "text"));
  EXPECT_TRUE(PhPrefabUse::canLetOut(*text, "align"));
  EXPECT_TRUE(PhPrefabUse::canLetOut(*text->layer(), "position"));
  EXPECT_FALSE(PhPrefabUse::canLetOut(*text, "noSuchThing"));
  EXPECT_FALSE(PhPrefabUse::canLetOut(*useOf(one), "status"));
}

TEST_F(PhPrefabTest, WhatPlayingDidToItIsGoneOnceTheSceneStops) {
  writePlate();
  PhLayer *one = drop();
  ASSERT_TRUE(scenes->startScene(scene->id()));
  ASSERT_TRUE(waitFor(
      [&] { return scene->sceneState() == PhScene::SceneState::Running; }));
  one->getComponentInChildren<PhTextLayerComponent>()->setText("Played");
  contentOf(one)->setPosition({9.0f, 9.0f});
  ASSERT_TRUE(scenes->stopScene(scene->id()));
  ASSERT_TRUE(waitFor([&] { return textOf(one) == "Name"; }));
  EXPECT_EQ(contentOf(one)->position(), PhVector2f(0.0f, 0.0f));
  EXPECT_EQ(one->childCount(), 1u);
}

// Nobody can set by hand what a prefab made, so there is nothing to keep apart
// from what the expressions come to.
TEST_F(PhPrefabTest, WhatItsExpressionsComeToShowsInAStoppedScene) {
  auto plate = std::make_unique<PhLayer>("Plate");
  plate->setSize({200.0f, 50.0f});
  PhLayer *line = plate->createChild("Title");
  auto title = std::make_shared<PhTextLayerComponent>();
  title->setText("Name");
  title->setFontSize(30);
  line->addComponent(title);
  PhLayer *bar = plate->createChild("Bar");
  bar->setSize({5.0f, 8.0f});
  PhObjectExpressions::set(*bar, "size.x",
                           "@[" + title->id() + "].fontSize * 4");
  PhPrefabDefinition made;
  made.path = PhFilePath::shorten(pathOf("Fit.prefab"));
  made.root =
      PhSceneNodeArchive::saveNode(*plate, PhSceneNodeArchive::resolver());
  made.controls = {"big = @[" + title->id() + "].fontSize"};
  ASSERT_TRUE(prefabs().write(made));

  PhLayer *own = scene->rootLayer()->createChild("Own");
  own->setSize({10.0f, 10.0f});
  PhObjectExpressions::set(*own, "size.x", "70");
  PhLayer *one = drop("Fit.prefab");
  ASSERT_TRUE(useOf(one));
  const auto wide = [&] {
    PhLayer *content = contentOf(one);
    return content && content->childCount() == 2
               ? content->getChild(1)->size().x()
               : -1.0f;
  };
  EXPECT_TRUE(waitFor([&] { return wide() == 120.0f; }));
  useOf(one)->setValues(valuesOf({{"big", PhVariant(50)}}));
  EXPECT_TRUE(waitFor([&] { return wide() == 200.0f; }));
  // What is set by hand stays as it is until the scene plays.
  EXPECT_EQ(own->size().x(), 10.0f);
  ASSERT_TRUE(scenes->startScene(scene->id()));
  EXPECT_TRUE(waitFor([&] { return own->size().x() == 70.0f; }));
  ASSERT_TRUE(scenes->stopScene(scene->id()));
  EXPECT_TRUE(
      waitFor([&] { return own->size().x() == 10.0f && wide() == 200.0f; }));

  // One that is edited is as it was made, and is written so.
  useOf(one)->setEditing(true);
  EXPECT_TRUE(waitFor([&] { return wide() == 5.0f; }));
  for (int i = 0; i < 20; ++i) {
    PhEngine::instance().update();
    std::this_thread::sleep_for(3ms);
  }
  EXPECT_EQ(wide(), 5.0f);
  ASSERT_TRUE(useOf(one)->savePrefab());
  EXPECT_EQ(prefabs().find(made.path)->root.toJson().find("200.0, 8.0"),
            std::string::npos);
  EXPECT_TRUE(waitFor([&] { return wide() == 200.0f; }));
}

TEST_F(PhPrefabTest, APrefabMayHaveOthersInItButNotItself) {
  writePlate();
  auto pair = std::make_unique<PhLayer>("Pair");
  auto *left = pair->createChild("Left");
  ASSERT_TRUE(PhPrefabUse::place(*left, pathOf("Plate.prefab")));
  ASSERT_TRUE(PhSceneNodeArchive::savePrefab(*pair, pathOf("Pair.prefab")));
  PhLayer *one = drop("Pair.prefab");
  EXPECT_EQ(textOf(one), "Name");
  writePlate("Another");
  EXPECT_TRUE(waitFor([&] { return textOf(one) == "Another"; }));
  // Edited, the one in it still is of its own prefab.
  useOf(one)->setEditing(true);
  PhLayer *inner = contentOf(one)->getChild(0);
  EXPECT_TRUE(phIsListed(*inner));
  EXPECT_FALSE(phIsListed(*contentOf(inner)));
  // And the pair is put into itself.
  PhPrefabUse::place(*contentOf(one)->createChild("Me"), pathOf("Pair.prefab"));
  ASSERT_TRUE(useOf(one)->savePrefab());
  PhEngine::instance().update();
  auto *me = contentOf(one)->findChild("Pair");
  ASSERT_TRUE(useOf(me));
  EXPECT_EQ(useOf(me)->status().severity, PhSeverity::Error);
  EXPECT_EQ(textOf(one), "Another");
}

TEST_F(PhPrefabTest, AnotherSizeIsThatOfWhatItIsMadeOf) {
  writePlate();
  PhLayer *one = drop();
  one->setSize({640.0f, 90.0f});
  useOf(one)->onUpdateContent();
  EXPECT_EQ(contentOf(one)->size(), PhVector2f(640.0f, 90.0f));
}

TEST_F(PhPrefabTest, ACopyOfAUseIsAUseOfItsOwn) {
  writePlate();
  PhLayer *one = drop();
  const auto copyOf = [&](PhLayer *layer) {
    auto made = PhSceneNodeArchive::instantiateNode(
        PhSceneNodeArchive::saveNode(*layer, PhSceneNodeArchive::resolver()),
        [&] { return layer->makeNode(""); });
    auto *copy = static_cast<PhLayer *>(made.get());
    scene->rootLayer()->insertChildNode(std::move(made), 0);
    return copy;
  };
  PhLayer *copy = copyOf(one);
  ASSERT_TRUE(useOf(copy));
  EXPECT_EQ(copy->childCount(), 1u);
  EXPECT_EQ(textOf(copy), "Name");
  EXPECT_NE(contentOf(copy)->id(), contentOf(one)->id());
  // Of one that is edited, too, with what was done to it.
  useOf(one)->setEditing(true);
  one->getComponentInChildren<PhTextLayerComponent>()->setText("Half done");
  copy = copyOf(one);
  ASSERT_TRUE(useOf(copy)->isEditing());
  EXPECT_EQ(copy->childCount(), 1u);
  EXPECT_EQ(textOf(copy), "Half done");
  EXPECT_NE(contentOf(copy)->id(), contentOf(one)->id());
}

TEST_F(PhPrefabTest, SavingAnotherDoesNotTakeAPrefabInUseAway) {
  writePlate();
  PhLayer *one = drop();
  // Of itself.
  EXPECT_EQ(
      fs::path(PhPrefabUse::saveAs(*one, pathOf("Plate.prefab"))).filename(),
      "Plate 2.prefab");
  // The first lets things out, which another's nodes do not have.
  PhLayer other("Plate");
  EXPECT_EQ(
      fs::path(PhPrefabUse::saveAs(other, pathOf("Plate.prefab"))).filename(),
      "Plate 2.prefab");
  EXPECT_EQ(textOf(one), "Name");
}

TEST_F(PhPrefabTest, NodesOfA3dSceneAreUsedTheSameWay) {
  auto lamp = std::make_unique<PhNode3d>("Lamp");
  lamp->transform().setPosition({1.0f, 2.0f, 3.0f});
  PhNode3d *bulb = lamp->addChild(std::make_unique<PhNode3d>("Bulb"));
  auto light = std::make_shared<PhLightComponent3d>();
  bulb->addComponent(light);
  PhPrefabDefinition made;
  made.path = PhFilePath::shorten(pathOf("Lamp.prefab"));
  made.root =
      PhSceneNodeArchive::saveNode(*lamp, PhSceneNodeArchive::resolver());
  made.controls = {"brightness = @[" + light->id() + "].intensity"};
  ASSERT_TRUE(prefabs().write(made));

  auto stage = std::make_shared<PhScene3d>();
  open("Stage.asset", stage);
  PhDropPayload payload;
  payload.kind = PhDropPayload::Kind::Asset;
  payload.path = pathOf("Lamp.prefab");
  auto outcome = PhEngine::instance().getSubsystem<PhDropServer>().resolve(
      PhDropTarget::Scene3d, payload);
  ASSERT_TRUE(outcome.node3d);
  PhNode3d *node = stage->rootNode()->addChild(std::move(outcome.node3d));
  auto *use = node->getComponent<PhPrefabComponent3d>();
  ASSERT_TRUE(use);
  EXPECT_EQ(node->transform().position(), PhVector3f(1.0f, 2.0f, 3.0f));
  auto *content = static_cast<PhNode3d *>(use->prefabUse().content());
  ASSERT_TRUE(content);
  EXPECT_EQ(content->transform().position(), PhVector3f(0.0f, 0.0f, 0.0f));
  use->setValues(valuesOf({{"brightness", PhVariant(4.5)}}));
  const auto brightness = [&] {
    return node->getComponentInChildren<PhLightComponent3d>()->intensity();
  };
  EXPECT_EQ(brightness(), 4.5f);
  // As any value of a 3D scene it is back as it was once the scene stops.
  ASSERT_TRUE(scenes->startScene(stage->id()));
  ASSERT_TRUE(waitFor(
      [&] { return stage->sceneState() == PhScene::SceneState::Running; }));
  use->setValues(valuesOf({{"brightness", PhVariant(9.0)}}));
  EXPECT_EQ(brightness(), 9.0f);
  ASSERT_TRUE(scenes->stopScene(stage->id()));
  EXPECT_TRUE(waitFor([&] { return brightness() == 4.5f; }));
  // In a scene of another kind there is nothing to show.
  writePlate();
  PhNode3d *wrong = stage->rootNode()->addChild(std::make_unique<PhNode3d>());
  EXPECT_FALSE(PhPrefabUse::place(*wrong, pathOf("Plate.prefab")));
}

} // namespace
