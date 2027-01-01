#include "outliner/PhOutlinerModel.hpp"

#include "PhEditor.hpp"
#include "common/PhSelectionModel.hpp"
#include <PhEngine.hpp>
#include <os/PhFilePath.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/vector/PhLottieResource.hpp>
#include <resource/vector/PhSvgResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhSceneExporter3d.hpp>
#include <scene/3d/components/PhModelComponent3d.hpp>
#include <scene/PhSceneNodeArchive.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhLottieLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSvgLayerComponent.hpp>
#include <scene/prefab/PhPrefabUse.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);
} // namespace

namespace {

class SlowDirectoryScene3d : public PhScene3d {
public:
  void delayNextDirectoryPublish() {
    _delayNextPublish.store(true, std::memory_order_release);
  }

  std::vector<PhObject *> collectObjects() const override {
    if (_delayNextPublish.exchange(false, std::memory_order_acq_rel))
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
    return PhScene3d::collectObjects();
  }

private:
  mutable std::atomic<bool> _delayNextPublish{false};
};

bool containsDisplay(const PhOutlinerModel &model, const QString &display,
                     const QModelIndex &parent = {}) {
  for (int row = 0; row < model.rowCount(parent); ++row) {
    const QModelIndex index = model.index(row, 0, parent);
    if (model.data(index, Qt::DisplayRole).toString() == display ||
        containsDisplay(model, display, index))
      return true;
  }
  return false;
}

QModelIndex findSceneIndex(const PhOutlinerModel &model,
                           const QString &display) {
  for (int row = 0; row < model.rowCount(); ++row) {
    const QModelIndex index = model.index(row, 0);
    if (model.data(index, Qt::DisplayRole).toString() == display)
      return index;
  }
  return {};
}

QModelIndex findChildIndex(const PhOutlinerModel &model,
                           const QModelIndex &parent, const QString &display) {
  for (int row = 0; row < model.rowCount(parent); ++row) {
    const QModelIndex index = model.index(row, 0, parent);
    if (model.data(index, Qt::DisplayRole).toString() == display)
      return index;
  }
  return {};
}

QStringList childDisplays(const PhOutlinerModel &model,
                          const QModelIndex &parent) {
  QStringList displays;
  for (int row = 0; row < model.rowCount(parent); ++row)
    displays.push_back(
        model.data(model.index(row, 0, parent), Qt::DisplayRole).toString());
  return displays;
}

class PhOutlinerModelTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }

  static void TearDownTestSuite() { PhEngine::instance().finalize(); }
};

TEST_F(PhOutlinerModelTest, AddedNodeAppearsAfterThreadedDirectoryPublish) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);

  constexpr auto sceneName = "outliner-publish-test";
  auto scene = std::make_shared<SlowDirectoryScene3d>();
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  runtime->setThreaded(true);

  PhOutlinerModel model;
  model.refresh();
  const QModelIndex sceneIndex = findSceneIndex(model, sceneName);
  ASSERT_TRUE(sceneIndex.isValid());

  scene->delayNextDirectoryPublish();
  model.addNode(sceneIndex, "Added Node");

  QElapsedTimer timeout;
  timeout.start();
  while (!containsDisplay(model, "Added Node") && timeout.elapsed() < 2000) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }

  runtime->setThreaded(false);
  scenes->unregisterScene(sceneName);
  EXPECT_TRUE(containsDisplay(model, "Added Node"));
}

TEST_F(PhOutlinerModelTest,
       MoveAndReparentReturnPublishedIndexesWithThreadedRuntime) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);

  constexpr auto sceneName = "outliner-move-publish-test";
  auto scene = std::make_shared<SlowDirectoryScene3d>();
  auto *root = scene->rootNode();
  ASSERT_NE(root, nullptr);
  root->createChild("Parent");
  root->createChild("First");
  root->createChild("Second");
  root->createChild("Third");

  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  runtime->setThreaded(true);

  PhOutlinerModel model;
  model.refresh();
  const QModelIndex sceneIndex = findSceneIndex(model, sceneName);
  ASSERT_TRUE(sceneIndex.isValid());

  QModelIndex firstIndex = findChildIndex(model, sceneIndex, "First");
  ASSERT_TRUE(firstIndex.isValid());
  scene->delayNextDirectoryPublish();
  QModelIndex movedIndex = model.moveNode(firstIndex, sceneIndex, 3);

  ASSERT_TRUE(movedIndex.isValid());
  EXPECT_EQ(childDisplays(model, sceneIndex),
            (QStringList{"Parent", "Second", "First", "Third"}));
  EXPECT_EQ(model.data(movedIndex, Qt::DisplayRole).toString(), "First");

  const QModelIndex parentIndex = findChildIndex(model, sceneIndex, "Parent");
  ASSERT_TRUE(parentIndex.isValid());
  scene->delayNextDirectoryPublish();
  movedIndex = model.reparentNode(movedIndex, parentIndex);

  runtime->setThreaded(false);
  scenes->unregisterScene(sceneName);
  ASSERT_TRUE(movedIndex.isValid());
  EXPECT_EQ(model.parentIndex(movedIndex), parentIndex);
  EXPECT_EQ(childDisplays(model, parentIndex), (QStringList{"First"}));
}

TEST_F(PhOutlinerModelTest,
       ReparentAndUnparentAdjacentSiblingRefreshHierarchy) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);

  constexpr auto sceneName = "outliner-adjacent-reparent-test";
  auto scene = std::make_shared<SlowDirectoryScene3d>();
  auto *root = scene->rootNode();
  ASSERT_NE(root, nullptr);
  root->createChild("Parent");
  root->createChild("Child");

  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  runtime->setThreaded(true);

  PhOutlinerModel model;
  model.refresh();
  const QModelIndex sceneIndex = findSceneIndex(model, sceneName);
  ASSERT_TRUE(sceneIndex.isValid());
  QModelIndex parentIndex = findChildIndex(model, sceneIndex, "Parent");
  QModelIndex childIndex = findChildIndex(model, sceneIndex, "Child");
  ASSERT_TRUE(parentIndex.isValid());
  ASSERT_TRUE(childIndex.isValid());

  scene->delayNextDirectoryPublish();
  childIndex = model.reparentNode(childIndex, parentIndex);

  ASSERT_TRUE(childIndex.isValid());
  EXPECT_EQ(childDisplays(model, sceneIndex), (QStringList{"Parent"}));
  parentIndex = findChildIndex(model, sceneIndex, "Parent");
  ASSERT_TRUE(parentIndex.isValid());
  EXPECT_EQ(model.parentIndex(childIndex), parentIndex);
  EXPECT_EQ(childDisplays(model, parentIndex), (QStringList{"Child"}));

  scene->delayNextDirectoryPublish();
  childIndex = model.moveNode(childIndex, sceneIndex, 1);

  runtime->setThreaded(false);
  scenes->unregisterScene(sceneName);
  ASSERT_TRUE(childIndex.isValid());
  EXPECT_EQ(model.parentIndex(childIndex), sceneIndex);
  EXPECT_EQ(childDisplays(model, sceneIndex), (QStringList{"Parent", "Child"}));
  EXPECT_TRUE(childDisplays(model, parentIndex).isEmpty());
}

TEST_F(PhOutlinerModelTest, StableKeyResolvesCurrentIndexAfterTreeReset) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);

  constexpr auto sceneName = "outliner-stable-drag-test";
  auto scene = std::make_shared<SlowDirectoryScene3d>();
  scene->rootNode()->createChild("Dragged");
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));

  PhOutlinerModel model;
  model.refresh();
  const QModelIndex sceneIndex = findSceneIndex(model, sceneName);
  ASSERT_TRUE(sceneIndex.isValid());
  const QModelIndex draggedIndex = findChildIndex(model, sceneIndex, "Dragged");
  ASSERT_TRUE(draggedIndex.isValid());
  const QString draggedKey = model.stableKey(draggedIndex);
  ASSERT_FALSE(draggedKey.isEmpty());

  model.resetTree();
  const QModelIndex resolvedIndex = model.indexForStableKey(draggedKey);
  const bool resolved = resolvedIndex.isValid();
  const QString resolvedName =
      resolved ? model.data(resolvedIndex, Qt::DisplayRole).toString()
               : QString{};

  scenes->unregisterScene(sceneName);
  EXPECT_TRUE(resolved);
  EXPECT_EQ(resolvedName, "Dragged");
}

TEST_F(PhOutlinerModelTest, SelectingCurrentItemActivatesItAgain) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);

  constexpr auto sceneName = "outliner-reactivate-selection-test";
  auto scene = std::make_shared<PhScene3d>();
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));

  PhSelectionModel selection;
  PhOutlinerModel model;
  model.setSelectionModel(&selection);
  model.refresh();
  const QModelIndex sceneIndex = findSceneIndex(model, sceneName);
  ASSERT_TRUE(sceneIndex.isValid());

  int changedCount = 0;
  int activatedCount = 0;
  QObject::connect(&selection, &PhSelectionModel::changed,
                   [&changedCount](const auto &) { ++changedCount; });
  QObject::connect(&selection, &PhSelectionModel::activated,
                   [&activatedCount](const auto &) { ++activatedCount; });

  model.selectItem(sceneIndex);
  model.selectItem(sceneIndex);

  scenes->unregisterScene(sceneName);
  EXPECT_EQ(changedCount, 1);
  EXPECT_EQ(activatedCount, 2);
}

// A non-threaded runtime: the outliner's synchronous edits run on the spot.
struct SetScene {
  explicit SetScene(const char *name) : name(name) {
    scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    scene = std::make_shared<PhScene3d>();
    auto *root = scene->rootNode();
    for (const char *child : {"Parent", "A", "B", "C", "D"})
      root->createChild(child);
    scenes->registerScene(name, scene);
    model.setSelectionModel(&selection);
    model.refresh();
    sceneIndex = findSceneIndex(model, name);
  }
  ~SetScene() { scenes->unregisterScene(name); }

  QModelIndex row(const QString &display) const {
    return findChildIndex(model, sceneIndex, display);
  }
  std::string id(const QString &display) const {
    for (size_t i = 0; i < scene->rootNode()->childCount(); ++i) {
      auto *child = scene->rootNode()->getChild(i);
      if (QString::fromStdString(child->name()) == display)
        return child->id();
    }
    return {};
  }
  // Every row as the tree shows it fully expanded, as the panel passes it.
  QStringList rowKeys() const {
    QStringList keys{model.stableKey(sceneIndex)};
    for (int r = 0; r < model.rowCount(sceneIndex); ++r)
      keys << model.stableKey(model.index(r, 0, sceneIndex));
    return keys;
  }
  bool highlighted(const QString &display) const {
    return model.data(row(display), PhOutlinerModel::SelectedRole).toBool();
  }

  const char *name;
  PhSceneServer *scenes = nullptr;
  std::shared_ptr<PhScene3d> scene;
  PhSelectionModel selection;
  PhOutlinerModel model;
  QModelIndex sceneIndex;
};

TEST_F(PhOutlinerModelTest, WhatAPrefabShowsIsListedOnlyWhileItIsEdited) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  const auto file =
      std::filesystem::temp_directory_path() / "PhOutlinerModelTest.prefab";
  const std::string path = PhFilePath::toUtf8(file);
  std::filesystem::remove(file);
  PhNode3d lamp("Lamp");
  lamp.createChild("Bulb");
  ASSERT_TRUE(PhSceneNodeArchive::savePrefab(lamp, path));

  constexpr auto sceneName = "outliner-prefab-test";
  auto scene = std::make_shared<PhScene3d>();
  PhNode3d *use = scene->rootNode()->createChild("Use");
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  ASSERT_TRUE(scenes->loadScene(scene->id()));
  ASSERT_TRUE(PhPrefabUse::place(*use, path));
  use->setName("Use");

  PhOutlinerModel model;
  const auto shown = [&] {
    scenes->findRuntimeForSceneId(scene->id())->flush();
    model.refresh();
    return findChildIndex(model, findSceneIndex(model, sceneName), "Use");
  };
  ASSERT_TRUE(shown().isValid());
  EXPECT_EQ(model.rowCount(shown()), 0);
  EXPECT_EQ(model.prefabState(shown()), "linked");

  model.changePrefab(shown(), "edit");
  ASSERT_EQ(childDisplays(model, shown()), QStringList("Lamp"));
  QModelIndex inside = findChildIndex(model, shown(), "Lamp");
  EXPECT_EQ(childDisplays(model, inside), QStringList("Bulb"));
  // From what is in it, too.
  EXPECT_EQ(model.prefabState(inside), "editing");
  use->childNode(0)->childNode(0)->setName("Tube");
  model.changePrefab(findChildIndex(model, shown(), "Lamp"), "save");
  EXPECT_EQ(model.rowCount(shown()), 0);

  model.changePrefab(shown(), "detach");
  EXPECT_EQ(model.prefabState(shown()), "");
  inside = findChildIndex(model, shown(), "Lamp");
  EXPECT_EQ(childDisplays(model, inside), QStringList("Tube"));
  scenes->unregisterScene(sceneName);
  std::filesystem::remove(file);
}

TEST_F(PhOutlinerModelTest, AModelIsOneRowUntilItIsUnpacked) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  const auto file =
      std::filesystem::temp_directory_path() / "PhOutlinerModelTest.obj";
  std::ofstream(file) << "o Left\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"
                         "o Right\nv 3 0 0\nv 4 0 0\nv 3 1 0\nf 4 5 6\n";
  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadSource(PhFilePath::toUtf8(file)));
  std::filesystem::remove(file);

  constexpr auto sceneName = "outliner-model-test";
  auto scene = std::make_shared<PhScene3d>();
  auto placed = PhModelComponent3d::place(container);
  ASSERT_NE(placed, nullptr);
  placed->setName("Pair");
  PhNode3d *node = scene->rootNode()->addChild(std::move(placed));
  ASSERT_GT(node->childCount(), 0u);
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  ASSERT_TRUE(scenes->loadScene(scene->id()));

  PhOutlinerModel model;
  const auto shown = [&] {
    scenes->findRuntimeForSceneId(scene->id())->flush();
    model.refresh();
    return findChildIndex(model, findSceneIndex(model, sceneName), "Pair");
  };
  ASSERT_TRUE(shown().isValid());
  EXPECT_EQ(model.rowCount(shown()), 0);
  EXPECT_EQ(model.prefabState(shown()), "model");
  // What is a prefab's to do is nothing to it.
  model.changePrefab(shown(), "edit");
  EXPECT_EQ(model.prefabState(shown()), "model");

  // Its parts, shown, are rows of the file's: none is named, moved or deleted.
  model.changePrefab(shown(), "show");
  EXPECT_EQ(model.prefabState(shown()), "modelShown");
  ASSERT_EQ(model.rowCount(shown()), static_cast<int>(node->childCount()));
  const auto part = [&] { return model.index(0, 0, shown()); };
  const QString name = model.nameOf(part());
  EXPECT_EQ(model.prefabState(part()), "modelPart");
  EXPECT_FALSE(model.canDelete(part()));
  EXPECT_FALSE(model.data(part(), PhOutlinerModel::MovableRole).toBool());
  EXPECT_FALSE(model.data(part(), PhOutlinerModel::EditableRole).toBool());
  model.renameNode(part(), "Mine");
  EXPECT_EQ(model.nameOf(part()), name);
  EXPECT_FALSE(
      model.moveNode(part(), findSceneIndex(model, sceneName), 0).isValid());
  EXPECT_EQ(model.rowCount(shown()), static_cast<int>(node->childCount()));
  // What is another on one is made the file's again.
  EXPECT_FALSE(model.isModelChanged(shown()));
  model.setData(part(), false, PhOutlinerModel::ActiveRole);
  shown();
  EXPECT_TRUE(model.isModelChanged(shown()));
  EXPECT_TRUE(model.isModelChanged(part()));
  EXPECT_FALSE(model.isModelChanged(model.index(1, 0, shown())));
  model.changePrefab(part(), "reset");
  shown();
  EXPECT_FALSE(model.isModelChanged(shown()));
  EXPECT_TRUE(node->children().front()->isActive());

  // A thing on one of them is under the model once those are put away.
  model.addNode(part(), "Hat");
  shown();
  EXPECT_EQ(childDisplays(model, part()), QStringList("Hat"));
  model.changePrefab(shown(), "hide");
  shown();
  EXPECT_EQ(childDisplays(model, shown()), QStringList("Hat"));

  model.changePrefab(shown(), "detach");
  EXPECT_EQ(model.prefabState(shown()), "");
  EXPECT_EQ(model.rowCount(shown()), static_cast<int>(node->childCount()));
  scenes->unregisterScene(sceneName);
}

TEST_F(PhOutlinerModelTest, AnSvgBecomesShapesUnderItsLayer) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  const auto file =
      std::filesystem::temp_directory_path() / "PhOutlinerModelTest.svg";
  std::ofstream(file) << "<svg xmlns='http://www.w3.org/2000/svg' "
                         "viewBox='0 0 20 20'><rect id='Box' width='9' "
                         "height='9'/><path id='Way' d='M0 0L9 15H2Z'/></svg>";
  auto picture = std::make_shared<PhSvgResource>();
  picture->loadSource(PhFilePath::toUtf8(file));
  picture->load();
  std::filesystem::remove(file);

  constexpr auto sceneName = "outliner-shapes-test";
  auto scene = std::make_shared<PhSceneComposite>();
  PhLayer *layer = scene->rootLayer()->createChild("Icon");
  layer->setSize({40.0f, 40.0f});
  auto svg = std::make_shared<PhSvgLayerComponent>();
  svg->setPicture(PhRef<PhSvgResource>(picture));
  layer->addComponent(std::move(svg));
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  scene->rootLayer()->createChild("Plain");
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  ASSERT_TRUE(scenes->loadScene(scene->id()));

  PhOutlinerModel model;
  const auto shown = [&](const char *name) {
    scenes->findRuntimeForSceneId(scene->id())->flush();
    model.refresh();
    return findChildIndex(model, findSceneIndex(model, sceneName), name);
  };
  EXPECT_FALSE(model.canConvertToShapes(shown("Plain")));
  EXPECT_FALSE(model.canConvertToShapes(findSceneIndex(model, sceneName)));
  ASSERT_TRUE(model.canConvertToShapes(shown("Icon")));
  model.convertToShapes(shown("Icon"));
  EXPECT_FALSE(model.canConvertToShapes(shown("Icon")));
  EXPECT_EQ(childDisplays(model, shown("Icon")), (QStringList{"Box", "Way"}));
  scenes->unregisterScene(sceneName);
}

TEST_F(PhOutlinerModelTest, ALottieBecomesShapesUnderItsLayer) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  const auto file =
      std::filesystem::temp_directory_path() / "PhOutlinerModelTest.json";
  std::ofstream(file)
      << R"({"fr":30,"ip":0,"op":30,"w":40,"h":40,"layers":[{"ty":4,)"
         R"("nm":"Ball","ip":0,"op":30,"ks":{"p":{"a":1,"k":[{"t":0,)"
         R"("s":[10,10]},{"t":30,"s":[30,30]}]}},"shapes":[{"ty":"el",)"
         R"("p":{"k":[0,0]},"s":{"k":[9,9]}},{"ty":"fl","c":{"k":[1,0,0]},)"
         R"("o":{"k":100}}]}]})";
  auto animation = std::make_shared<PhLottieResource>();
  animation->loadSource(PhFilePath::toUtf8(file));
  animation->load();
  std::filesystem::remove(file);

  constexpr auto sceneName = "outliner-lottie-test";
  auto scene = std::make_shared<PhSceneComposite>();
  PhLayer *layer = scene->rootLayer()->createChild("Icon");
  layer->setSize({40.0f, 40.0f});
  auto lottie = std::make_shared<PhLottieLayerComponent>();
  lottie->setAnimation(PhRef<PhLottieResource>(animation));
  layer->addComponent(std::move(lottie));
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  ASSERT_TRUE(scenes->loadScene(scene->id()));

  PhOutlinerModel model;
  const auto shown = [&] {
    scenes->findRuntimeForSceneId(scene->id())->flush();
    model.refresh();
    return findChildIndex(model, findSceneIndex(model, sceneName), "Icon");
  };
  ASSERT_TRUE(model.canConvertToShapes(shown()));
  model.convertToShapes(shown());
  EXPECT_FALSE(model.canConvertToShapes(shown()));
  EXPECT_EQ(childDisplays(model, shown()), QStringList("Ball"));
  scenes->unregisterScene(sceneName);
}

TEST_F(PhOutlinerModelTest, ModifierClicksBuildASet) {
  SetScene set("outliner-modifier-clicks-test");
  ASSERT_TRUE(set.sceneIndex.isValid());

  set.model.clickItem(set.row("A"), false, false, {});
  set.model.clickItem(set.row("C"), true, false, {});
  EXPECT_EQ(set.selection.current().objectIds(),
            (std::vector<std::string>{set.id("A"), set.id("C")}));
  EXPECT_TRUE(set.highlighted("A"));
  EXPECT_FALSE(set.highlighted("B"));
  EXPECT_TRUE(set.highlighted("C"));

  // Shift ranges from the last click; the scene row in between is not a node.
  set.model.clickItem(set.row("D"), false, true, set.rowKeys());
  EXPECT_EQ(set.selection.current().objectIds(),
            (std::vector<std::string>{set.id("C"), set.id("D")}));
  set.model.clickItem(set.row("A"), true, true, set.rowKeys());
  EXPECT_EQ(set.selection.current().objectIds().size(), 4u);
  EXPECT_EQ(set.selection.activeId(), set.id("A"));
  EXPECT_FALSE(set.highlighted("Parent"));
}

TEST_F(PhOutlinerModelTest, WhatAnUndoTakesOutIsNoLongerSelected) {
  SetScene set("outliner-gone-selection-test");
  ASSERT_TRUE(set.sceneIndex.isValid());
  set.model.clickItem(set.row("B"), false, false, {});
  set.model.clickItem(set.row("C"), true, false, {});

  auto *root = set.scene->rootNode();
  auto runtime = set.scenes->findRuntimeForSceneId(set.scene->id());
  std::vector<std::unique_ptr<PhSceneNode>> taken;
  auto take = [&](const char *name) {
    runtime->runTaskSync([&](PhScene &) {
      taken.push_back(root->takeChildNode(root->findChildNode(name)));
    });
    set.model.refresh();
  };
  take("C");
  EXPECT_EQ(set.selection.current().objectIds(),
            std::vector<std::string>{set.id("B")});

  // One a search hides is there all the same.
  set.model.setSearchText("D");
  EXPECT_EQ(set.selection.activeId(), set.id("B"));
  set.model.setSearchText("");

  take("B");
  EXPECT_EQ(set.selection.kind(), PhSelectionModel::Kind::Scene);
  EXPECT_EQ(set.selection.sceneId(), set.scene->id());
}

TEST_F(PhOutlinerModelTest, EditsOnASelectedRowApplyToTheWholeSet) {
  SetScene set("outliner-set-edits-test");
  ASSERT_TRUE(set.sceneIndex.isValid());

  set.model.clickItem(set.row("B"), false, false, {});
  set.model.clickItem(set.row("C"), true, false, {});
  set.model.duplicateNode(set.row("B"));
  EXPECT_EQ(childDisplays(set.model, set.sceneIndex),
            (QStringList{"Parent", "A", "B", "B (1)", "C", "C (1)", "D"}));
  // The copies are the selection now.
  EXPECT_EQ(set.selection.current().objectIds(),
            (std::vector<std::string>{set.id("B (1)"), set.id("C (1)")}));

  set.model.removeNode(set.row("C (1)"));
  set.sceneIndex = findSceneIndex(set.model, set.name);
  EXPECT_EQ(childDisplays(set.model, set.sceneIndex),
            (QStringList{"Parent", "A", "B", "C", "D"}));

  // A row outside the selection is edited on its own.
  set.model.clickItem(set.row("A"), false, false, {});
  set.model.clickItem(set.row("B"), true, false, {});
  set.model.duplicateNode(set.row("D"));
  EXPECT_EQ(childDisplays(set.model, set.sceneIndex),
            (QStringList{"Parent", "A", "B", "C", "D", "D (1)"}));
}

TEST_F(PhOutlinerModelTest, DraggingASelectedRowMovesTheSetInTreeOrder) {
  SetScene set("outliner-set-move-test");
  ASSERT_TRUE(set.sceneIndex.isValid());

  // Selected out of order; they keep their order in the tree.
  set.model.clickItem(set.row("C"), false, false, {});
  set.model.clickItem(set.row("A"), true, false, {});
  set.model.clickItem(set.row("Parent"), true, false, {});
  // Dropped into one of its own members: that one stays where it is.
  ASSERT_TRUE(
      set.model.reparentNode(set.row("A"), set.row("Parent")).isValid());

  const QModelIndex parent = set.row("Parent");
  EXPECT_EQ(childDisplays(set.model, set.sceneIndex),
            (QStringList{"Parent", "B", "D"}));
  EXPECT_EQ(childDisplays(set.model, parent), (QStringList{"A", "C"}));
}

TEST_F(PhOutlinerModelTest, ATagIsSearchedForAsTheSceneLooksItUp) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  constexpr auto sceneName = "outliner-tag-test";
  auto scene = std::make_shared<PhScene3d>();
  scene->createNode("Rock")->setTag("obstacle");
  scene->createNode("Wall")->setTag("obstacles");
  scene->createNode("obstacle by name");
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));

  PhOutlinerModel model;
  const auto found = [&](const char *search) {
    model.setSearchText(search);
    return childDisplays(model, findSceneIndex(model, sceneName));
  };
  model.refresh();
  EXPECT_EQ(found("obstacle"),
            (QStringList{"Rock", "Wall", "obstacle by name"}));
  EXPECT_EQ(found("tag:obstacle"), QStringList{"Rock"});
  EXPECT_EQ(found("tag: obstacles"), QStringList{"Wall"});
  EXPECT_EQ(found("tag:"), (QStringList{"Rock", "Wall"}));
  EXPECT_EQ(found("tag:Obstacle"), QStringList());
  scenes->unregisterScene(sceneName);
}

// Keeps what it was given in place of writing it.
class NamesExporter : public PhSceneExporter3dInterface {
public:
  const char *name() const override { return "names"; }
  const std::vector<std::string> &extensions() const override {
    static const std::vector<std::string> extensions{"names"};
    return extensions;
  }
  PhSceneExport3d write(const PhNode3d &root,
                        const std::string &path) override {
    names.clear();
    if (root.parent())
      names.push_back(root.name());
    for (const PhNode3d *child : root.children())
      names.push_back(child->name());
    written = path;
    return {true, {}, {}};
  }
  std::vector<std::string> names;
  std::string written;
};

TEST_F(PhOutlinerModelTest, ExportsTheSceneOrANodeOfIt) {
  SetScene set("outliner-export-test");
  ASSERT_TRUE(set.sceneIndex.isValid());
  const auto exporter = std::make_shared<NamesExporter>();
  PhSceneExporters3d().add(exporter);

  EXPECT_TRUE(set.model.canExport(set.sceneIndex));
  EXPECT_TRUE(set.model.exportTo(set.sceneIndex, "a.names").done);
  EXPECT_EQ(exporter->names,
            (std::vector<std::string>{"Parent", "A", "B", "C", "D"}));
  EXPECT_EQ(exporter->written, "a.names");
  EXPECT_TRUE(set.model.exportTo(set.row("B"), "b.NAMES").done);
  EXPECT_EQ(exporter->names, (std::vector<std::string>{"B"}));

  const PhSceneExport3d other = set.model.exportTo(set.row("B"), "b.nothing");
  EXPECT_FALSE(other.done);
  EXPECT_FALSE(other.error.empty());
  PhSceneExporters3d().remove("names");
}

} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
