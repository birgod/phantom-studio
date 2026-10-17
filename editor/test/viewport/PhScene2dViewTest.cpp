#include "PhScene2dView.hpp"
#include "PhSelectionModel.hpp"
#include <PhNode2d.hpp>
#include <PhScene2d.hpp>
#include <PhCropEditComponent2d.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSpriteComponent2d.hpp>
#include <PhVectorShapeComponent2d.hpp>
#include <PhWarpComponent2d.hpp>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <chrono>
#include <gtest/gtest.h>
#include <thread>

namespace {
template <typename Predicate> bool waitUntil(Predicate predicate) {
  QElapsedTimer timer;
  timer.start();
  while (!predicate() && timer.elapsed() < 2000) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return predicate();
}

class PhScene2dViewTest
    : public ::testing::TestWithParam<std::tuple<bool, bool>> {};

TEST_P(PhScene2dViewTest, SelectedLayerTracksEditableComponentChanges) {
  auto scene = std::make_shared<PhScene2d>();
  auto *node = scene->getRootNode()->createChild("Layer");
  const std::string nodeId = node->getId();
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  runtime->setThreaded(std::get<0>(GetParam()));
  PhSelectionModel selection;
  PhScene2dView view;
  view.setSceneId(scene->getId());
  view.setRuntime(runtime);
  view.setSelectionModel(&selection);
  selection.selectObjectId(PhSelectionModel::Kind::Node2d, nodeId,
                           scene->getId());
  runtime->runTaskSync([](PhScene &) {});
  QCoreApplication::processEvents();
  EXPECT_FALSE(view.selectionEditable());

  std::shared_ptr<PhComponent2d> component;
  if (std::get<1>(GetParam()))
    component = std::make_shared<PhVectorShapeComponent2d>();
  else
    component = std::make_shared<PhWarpComponent2d>();
  int editableChanges = 0;
  QObject::connect(&view, &PhScene2dView::selectionEditableChanged,
                   [&] { ++editableChanges; });
  runtime->runTaskSync([&](PhScene &) { node->addComponent(component); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionEditable(); }));
  EXPECT_EQ(editableChanges, 1);
  EXPECT_EQ(selection.activeId(), nodeId);

  view.setToolMode(PhScene2dView::Edit);
  runtime->runTaskSync([](PhScene &) {});
  QCoreApplication::processEvents();
  EXPECT_EQ(view.toolMode(), PhScene2dView::Edit);

  runtime->runTaskSync(
      [&](PhScene &) { node->removeComponent(component.get()); });
  EXPECT_TRUE(waitUntil([&] {
    return !view.selectionEditable() &&
           view.toolMode() == PhScene2dView::Select;
  }));
  EXPECT_EQ(editableChanges, 2);

  runtime->runTaskSync([&](PhScene &) { node->addComponent(component); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionEditable(); }));
  EXPECT_EQ(editableChanges, 3);
  EXPECT_EQ(selection.activeId(), nodeId);
  selection.clear();
  runtime->setThreaded(false);
  runtime->flush();
  view.clearScene();
}

INSTANTIATE_TEST_SUITE_P(RuntimeAndShapeModes, PhScene2dViewTest,
                         ::testing::Combine(::testing::Bool(),
                                            ::testing::Bool()));

class PhScene2dViewCropTest : public ::testing::TestWithParam<bool> {};

// Crop is there for a picture that can be cropped, puts the crop tool on it,
// and gives way to Select once the picture is gone -- not an empty overlay.
TEST_P(PhScene2dViewCropTest, CropModeFollowsTheSelectedPicture) {
  auto scene = std::make_shared<PhScene2d>();
  auto *node = scene->getRootNode()->createChild("Picture");
  const std::string nodeId = node->getId();
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  runtime->setThreaded(GetParam());
  PhSelectionModel selection;
  PhScene2dView view;
  view.setSceneId(scene->getId());
  view.setRuntime(runtime);
  view.setSelectionModel(&selection);
  selection.selectObjectId(PhSelectionModel::Kind::Node2d, nodeId,
                           scene->getId());
  runtime->runTaskSync([](PhScene &) {});
  QCoreApplication::processEvents();
  EXPECT_FALSE(view.selectionCroppable());

  // A warp alone is editable but has no picture to crop.
  auto warp = std::make_shared<PhWarpComponent2d>();
  runtime->runTaskSync([&](PhScene &) { node->addComponent(warp); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionEditable(); }));
  EXPECT_FALSE(view.selectionCroppable());

  auto sprite = std::make_shared<PhSpriteComponent2d>();
  runtime->runTaskSync([&](PhScene &) { node->addComponent(sprite); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionCroppable(); }));

  view.setToolMode(PhScene2dView::Crop);
  bool attached = false;
  EXPECT_TRUE(waitUntil([&] {
    runtime->runTaskSync([&](PhScene &) {
      attached = node->getComponent<PhCropEditComponent2d>() != nullptr;
    });
    return attached;
  }));
  EXPECT_EQ(view.toolMode(), PhScene2dView::Crop);

  runtime->runTaskSync([&](PhScene &) { node->removeComponent(sprite.get()); });
  EXPECT_TRUE(waitUntil([&] {
    return !view.selectionCroppable() &&
           view.toolMode() == PhScene2dView::Select;
  }));
  runtime->runTaskSync([&](PhScene &) {
    attached = node->getComponent<PhCropEditComponent2d>() != nullptr;
  });
  EXPECT_FALSE(attached) << "the crop tool left with the mode";

  selection.clear();
  runtime->setThreaded(false);
  runtime->flush();
  view.clearScene();
}

INSTANTIATE_TEST_SUITE_P(RuntimeModes, PhScene2dViewCropTest,
                         ::testing::Bool());
} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
