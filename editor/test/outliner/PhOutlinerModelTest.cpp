#include "PhOutlinerModel.hpp"

#include <PhEngine.hpp>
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

} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
