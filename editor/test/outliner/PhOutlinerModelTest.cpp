#include "PhOutlinerModel.hpp"
#include "PhSelectionModel.hpp"

#include <PhEngine.hpp>
#include <PhNode3d.hpp>
#include <PhScene3d.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <thread>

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
    ASSERT_TRUE(PhEngine::getInstance().initialize());
  }

  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }
};

TEST_F(PhOutlinerModelTest, AddedNodeAppearsAfterThreadedDirectoryPublish) {
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);

  constexpr auto sceneName = "outliner-publish-test";
  auto scene = std::make_shared<SlowDirectoryScene3d>();
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->getRuntimeForSceneId(scene->getId());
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
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);

  constexpr auto sceneName = "outliner-move-publish-test";
  auto scene = std::make_shared<SlowDirectoryScene3d>();
  auto *root = scene->getRootNode();
  ASSERT_NE(root, nullptr);
  root->createChild("Parent");
  root->createChild("First");
  root->createChild("Second");
  root->createChild("Third");

  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->getRuntimeForSceneId(scene->getId());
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
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);

  constexpr auto sceneName = "outliner-adjacent-reparent-test";
  auto scene = std::make_shared<SlowDirectoryScene3d>();
  auto *root = scene->getRootNode();
  ASSERT_NE(root, nullptr);
  root->createChild("Parent");
  root->createChild("Child");

  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->getRuntimeForSceneId(scene->getId());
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
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);

  constexpr auto sceneName = "outliner-stable-drag-test";
  auto scene = std::make_shared<SlowDirectoryScene3d>();
  scene->getRootNode()->createChild("Dragged");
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
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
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

} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
