#include "PhEditor.hpp"
#include "PhEngine.hpp"
#include "viewport/PhSceneCompositeView.hpp"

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

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_SCALE_FACTOR", "1.5");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}