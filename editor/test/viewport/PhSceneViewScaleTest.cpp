#include "PhEditor.hpp"
#include "PhEngine.hpp"
#include "viewport/PhScene2dView.hpp"
#include "viewport/PhScene3dView.hpp"
#include "viewport/PhSceneCompositeView.hpp"
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhCameraComponent2d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QGuiApplication>
#include <QQuickWindow>

#include <gtest/gtest.h>

namespace {
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

class View : public PhSceneCompositeView {
public:
  using PhSceneView::askForScreenPixels;
  using PhSceneView::pictureRect;
  int asked = 0;

protected:
  void refreshRenderRequest() override { ++asked; }
};
} // namespace

// On a screen enlarged to 150 % (main) a view's picture has all of the screen's
// pixels, and lies on them one to one.
TEST(PhSceneViewScaleTest, APictureHasThePixelsOfTheScreen) {
  View view;
  view.setSize({731, 431});
  PhSceneRenderRequest request;
  view.askForScreenPixels(request);
  EXPECT_EQ(request.width, 731) << "in no window yet";
  EXPECT_FLOAT_EQ(request.pixelRatio, 1.0f);

  QQuickWindow window;
  ASSERT_DOUBLE_EQ(window.effectiveDevicePixelRatio(), 1.5);
  view.asked = 0;
  view.setParentItem(window.contentItem());
  EXPECT_GT(view.asked, 0) << "for another picture, in the window";
  view.askForScreenPixels(request);
  EXPECT_EQ(request.width, 1097);
  EXPECT_EQ(request.height, 647);
  EXPECT_FLOAT_EQ(request.pixelRatio, 1.5f);
  EXPECT_TRUE(request.enabled);
  EXPECT_DOUBLE_EQ(view.pictureRect().width() * 1.5, request.width);
  EXPECT_DOUBLE_EQ(view.pictureRect().height() * 1.5, request.height);

  view.setSize({0, 0});
  view.askForScreenPixels(request);
  EXPECT_FALSE(request.enabled);
  view.setParentItem(nullptr);
}

// What a view shows while the picture of its new size is on its way.
TEST(PhSceneViewScaleTest, APictureOfAnotherSizeIsNotStretched) {
  struct View3d : PhScene3dView {
    using PhSceneView::placeOf;
  } view;
  view.setSize({800, 400});
  const auto same = view.placeOf({800, 400});
  EXPECT_EQ(same.rect, QRectF(0, 0, 800, 400));
  EXPECT_EQ(same.part, QRectF(0, 0, 800, 400));

  const auto narrower = view.placeOf({1000, 400});
  EXPECT_EQ(narrower.rect, QRectF(0, 0, 800, 400));
  EXPECT_EQ(narrower.part, QRectF(100, 0, 800, 400)) << "its sides are gone";

  const auto wider = view.placeOf({600, 400});
  EXPECT_EQ(wider.rect, QRectF(100, 0, 600, 400));
  EXPECT_EQ(wider.part, QRectF(0, 0, 600, 400));

  // Half as high: a lens has as much in its height as before.
  const auto lower = view.placeOf({800, 800});
  EXPECT_EQ(lower.rect, QRectF(200, 0, 400, 400));
  EXPECT_EQ(lower.part, QRectF(0, 0, 800, 800));
}

// As the scene will have it: as large as before, or kept in view.
TEST(PhSceneViewScaleTest, APictureIsAsLargeAsTheNextWillHaveIt) {
  struct View2d : PhScene2dView {
    using PhSceneView::scaleBetween;
  } view;
  auto scene = std::make_shared<PhScene2d>();
  auto node = std::make_unique<PhNode2d>("Camera");
  node->addComponent(std::make_shared<PhCameraComponent2d>());
  scene->rootNode()->addChild(std::move(node));
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  view.setSize({900, 500});
  view.setRuntime(runtime);
  view.setSceneId(scene->id());
  const auto settle = [&] {
    for (int i = 0; i < 4; ++i) {
      runtime->flush();
      QCoreApplication::processEvents();
    }
  };

  view.resetView();
  settle();
  ASSERT_TRUE(view.isViewFitted());
  for (const QSizeF to :
       {QSizeF(900, 300), QSizeF(300, 300), QSizeF(300, 800)}) {
    const QSizeF from = view.size();
    const float before = scene->viewScale();
    const qreal told = view.scaleBetween(from, to);
    view.setSize(to);
    settle();
    EXPECT_NEAR(told, scene->viewScale() / before, 1e-4) << to.width();
  }

  scene->setViewScale(70.0f);
  view.setSize({900, 500});
  settle();
  ASSERT_FALSE(view.isViewFitted());
  EXPECT_DOUBLE_EQ(view.scaleBetween({900, 500}, {300, 300}), 1.0);
  EXPECT_FLOAT_EQ(scene->viewScale(), 70.0f);

  view.clearScene();
  runtime->flush();
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_SCALE_FACTOR", "1.5");
  QGuiApplication app(argc, argv);
  PhEngine::instance().registerSubsystem(std::make_unique<PhSettingsServer>());
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}