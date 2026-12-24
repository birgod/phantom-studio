#include "viewport/PhSceneCompositeView.hpp"

#include "PhEditor.hpp"
#include "PhEngine.hpp"
#include "common/PhSelectionModel.hpp"
#include <scene/PhSceneRuntime.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCropEditLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>
#include <scene/composite/components/PhWarpLayerComponent.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <QMouseEvent>
#include <chrono>
#include <thread>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);
} // namespace

namespace {
template <typename Predicate> bool waitUntil(Predicate predicate) {
  QElapsedTimer timer;
  timer.start();
  while (!predicate() && timer.elapsed() < 2000) {
    // What the editor's loop does when a scene steps: the views look.
    PhEditor::instance().updateEngine();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return predicate();
}

class PhSceneCompositeViewTest
    : public ::testing::TestWithParam<std::tuple<bool, bool>> {};

TEST_P(PhSceneCompositeViewTest, SelectedLayerTracksEditableComponentChanges) {
  auto scene = std::make_shared<PhSceneComposite>();
  auto *node = scene->rootLayer()->createChild("Layer");
  const std::string nodeId = node->id();
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  runtime->setThreaded(std::get<0>(GetParam()));
  PhSelectionModel selection;
  PhSceneCompositeView view;
  view.setSceneId(scene->id());
  view.setRuntime(runtime);
  view.setSelectionModel(&selection);
  selection.selectObjectId(PhSelectionModel::Kind::Node, nodeId, scene->id());
  runtime->runTaskSync([](PhScene &) {});
  QCoreApplication::processEvents();
  EXPECT_FALSE(view.selectionEditable());

  std::shared_ptr<PhLayerComponent> component;
  auto shape = std::make_shared<PhShapeLayerComponent>();
  shape->setKind(PhShapeLayerComponent::Kind::Path);
  if (std::get<1>(GetParam()))
    component = shape;
  else
    component = std::make_shared<PhWarpLayerComponent>();
  int editableChanges = 0;
  QObject::connect(&view, &PhSceneCompositeView::selectionEditableChanged,
                   [&] { ++editableChanges; });
  runtime->runTaskSync([&](PhScene &) { node->addComponent(component); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionEditable(); }));
  EXPECT_EQ(editableChanges, 1);
  EXPECT_EQ(selection.activeId(), nodeId);

  view.setToolMode(PhSceneCompositeView::Edit);
  runtime->runTaskSync([](PhScene &) {});
  QCoreApplication::processEvents();
  EXPECT_EQ(view.toolMode(), PhSceneCompositeView::Edit);

  runtime->runTaskSync(
      [&](PhScene &) { node->removeComponent(component.get()); });
  EXPECT_TRUE(waitUntil([&] {
    return !view.selectionEditable() &&
           view.toolMode() == PhSceneCompositeView::Select;
  }));
  EXPECT_EQ(editableChanges, 2);

  runtime->runTaskSync([&](PhScene &) { node->addComponent(component); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionEditable(); }));
  EXPECT_EQ(editableChanges, 3);
  EXPECT_EQ(selection.activeId(), nodeId);

  // A shape that is no path has no points: Edit gives way to Select.
  if (component == shape) {
    runtime->runTaskSync([&](PhScene &) {
      shape->setKind(PhShapeLayerComponent::Kind::Ellipse);
    });
    view.setToolMode(PhSceneCompositeView::Edit);
    EXPECT_TRUE(waitUntil(
        [&] { return view.toolMode() == PhSceneCompositeView::Select; }));
  }
  selection.clear();
  runtime->setThreaded(false);
  runtime->flush();
  view.clearScene();
}

INSTANTIATE_TEST_SUITE_P(RuntimeAndShapeModes, PhSceneCompositeViewTest,
                         ::testing::Combine(::testing::Bool(),
                                            ::testing::Bool()));

// Two clicks on a point of the path being edited are the path's: here they make
// its corner round.
TEST(PhSceneCompositeViewEditTest, ADoubleClickReachesTheShapeEditor) {
  auto scene = std::make_shared<PhSceneComposite>();
  auto *node = scene->rootLayer()->createChild("Path");
  node->setSize({200.0f, 100.0f});
  auto shape = std::make_shared<PhShapeLayerComponent>();
  shape->setKind(PhShapeLayerComponent::Kind::Path);
  shape->setVectorShape(PhVectorShape2d()); // corners at 0.2 and 0.8
  node->addComponent(shape);
  const std::string nodeId = node->id();
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  PhSelectionModel selection;
  PhSceneCompositeView view;
  view.setSize({400.0, 300.0});
  view.setSceneId(scene->id());
  view.setRuntime(runtime);
  view.setSelectionModel(&selection);
  selection.selectObjectId(PhSelectionModel::Kind::Node, nodeId, scene->id());
  EXPECT_TRUE(waitUntil([&] { return view.selectionEditable(); }));

  // The one at 0.2 each way, the layer in the middle of the view.
  const QPointF corner(140.0, 180.0);
  runtime->runTaskSync([&](PhScene &) {
    scene->setViewportSize(400, 300);
    scene->setViewZoom(1.0f);
    scene->setViewOffset(0.0f, 0.0f);
  });
  const auto doubleClick = [&] {
    QMouseEvent event(QEvent::MouseButtonDblClick, corner, corner,
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&view, &event);
    runtime->runTaskSync([](PhScene &) {});
  };
  doubleClick();
  EXPECT_EQ(shape->interpolation(), PhSplineInterpolation::Linear)
      << "selecting, not editing";
  view.setToolMode(PhSceneCompositeView::Edit);
  runtime->runTaskSync([](PhScene &) {});
  QCoreApplication::processEvents(); // brings the view its editor
  doubleClick();
  EXPECT_EQ(shape->interpolation(), PhSplineInterpolation::Bezier);
  EXPECT_TRUE(shape->vectorShape().outline().isSmooth(0));
  EXPECT_EQ(view.toolMode(), PhSceneCompositeView::Edit);

  selection.clear();
  runtime->flush();
  view.clearScene();
}

class PhSceneCompositeViewCropTest : public ::testing::TestWithParam<bool> {};

// Crop is there for a picture that can be cropped, puts the crop tool on it,
// and gives way to Select once the picture is gone -- not an empty overlay.
TEST_P(PhSceneCompositeViewCropTest, CropModeFollowsTheSelectedPicture) {
  auto scene = std::make_shared<PhSceneComposite>();
  auto *node = scene->rootLayer()->createChild("Picture");
  const std::string nodeId = node->id();
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  runtime->setThreaded(GetParam());
  PhSelectionModel selection;
  PhSceneCompositeView view;
  view.setSceneId(scene->id());
  view.setRuntime(runtime);
  view.setSelectionModel(&selection);
  selection.selectObjectId(PhSelectionModel::Kind::Node, nodeId, scene->id());
  runtime->runTaskSync([](PhScene &) {});
  QCoreApplication::processEvents();
  EXPECT_FALSE(view.selectionCroppable());

  // A warp alone is editable but has no picture to crop.
  auto warp = std::make_shared<PhWarpLayerComponent>();
  runtime->runTaskSync([&](PhScene &) { node->addComponent(warp); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionEditable(); }));
  EXPECT_FALSE(view.selectionCroppable());

  auto sprite = std::make_shared<PhSpriteLayerComponent>();
  runtime->runTaskSync([&](PhScene &) { node->addComponent(sprite); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionCroppable(); }));

  view.setToolMode(PhSceneCompositeView::Crop);
  bool attached = false;
  EXPECT_TRUE(waitUntil([&] {
    runtime->runTaskSync([&](PhScene &) {
      attached = node->getComponent<PhCropEditLayerComponent>() != nullptr;
    });
    return attached;
  }));
  EXPECT_EQ(view.toolMode(), PhSceneCompositeView::Crop);

  runtime->runTaskSync([&](PhScene &) { node->removeComponent(sprite.get()); });
  EXPECT_TRUE(waitUntil([&] {
    return !view.selectionCroppable() &&
           view.toolMode() == PhSceneCompositeView::Select;
  }));
  runtime->runTaskSync([&](PhScene &) {
    attached = node->getComponent<PhCropEditLayerComponent>() != nullptr;
  });
  EXPECT_FALSE(attached) << "the crop tool left with the mode";

  selection.clear();
  runtime->setThreaded(false);
  runtime->flush();
  view.clearScene();
}

INSTANTIATE_TEST_SUITE_P(RuntimeModes, PhSceneCompositeViewCropTest,
                         ::testing::Bool());
} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
