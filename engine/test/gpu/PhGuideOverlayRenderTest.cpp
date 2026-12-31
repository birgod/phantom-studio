#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/PhSceneCompositeRenderer.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGuideLayerComponent.hpp>
#include <scene/composite/components/PhTransformGizmoLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// A guide that does not draw is not a guide. The first attempt at this one
// registered itself the way the selection editors do -- through the priority
// handler list, from onStart -- and so drew never: that list is filled by the
// editor when a node is selected, and onStart only runs during play. Nothing
// about it failed loudly. So the test is simply: are there lines on the screen.
namespace {

constexpr int kView = 96;
constexpr PhColor kClear{0.0f, 0.0f, 0.0f, 1.0f};

class PhGuideOverlayRender : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }

  // A guide filling most of the view, so its lines cannot fall outside it.
  static PhGuideLayerComponent *addGuide(PhSceneComposite &scene) {
    auto *node =
        scene.rootLayer()->addChild(std::make_unique<PhLayer>("Guide"));
    node->setSize({kView * 0.75f, kView * 0.75f});
    auto guide = std::make_shared<PhGuideLayerComponent>();
    guide->setColumns(2);
    guide->setRows(2);
    guide->setColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f)); // unmistakable
    auto *raw = guide.get();
    node->addComponent(std::move(guide));
    return raw;
  }

  static int litPixels(const PhImage &image) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y)
      for (int x = 0; x < image.width(); ++x)
        if (image.getPixel(x, y).g > 0.25f)
          ++count;
    return count;
  }

  // PhImage is move-only, so the count comes back rather than the image.
  // -1 says the render itself failed, which no expectation should mistake for
  // "nothing was drawn".
  static int renderAndCountLit(PhSceneComposite &scene) {
    PhSceneCompositeRenderer renderer;
    renderer.setSize(kView, kView);
    renderer.setClearColor(kClear);
    scene.setViewportSize(kView, kView);
    if (!renderer.render(scene))
      return -1;
    const PhImage *image = renderer.image();
    return image ? litPixels(*image) : -1;
  }
};

bool PhGuideOverlayRender::_engineReady = false;

} // namespace

// The point of the fix: a guide draws because it is in the scene, not because
// anything selected it.
TEST_F(PhGuideOverlayRender, AGuideDrawsWithNothingSelected) {
  PhSceneComposite scene;
  addGuide(scene);

  EXPECT_GT(renderAndCountLit(scene), 0) << "the guide drew nothing at all";
}

// On an enlarged screen the picture has more pixels than the view: what is
// drawn over the scene is where it was, and as large, in more of them.
TEST_F(PhGuideOverlayRender, OverlaysKeepTheirSizeInAFinerPicture) {
  PhSceneComposite scene;
  addGuide(scene);
  scene.setViewportSize(kView, kView);
  auto *canvas = scene.rootLayer()->createChild("Canvas");
  canvas->setSize({kView * 0.5f, kView * 0.5f});
  auto component = std::make_shared<PhCanvasLayerComponent>();
  component->setBackgroundColor(kClear);
  canvas->addComponent(std::move(component));
  // Half of it beyond the canvas, where the gizmo has stripes.
  auto *layer = canvas->createChild("Layer");
  layer->setSize({kView * 0.4f, kView * 0.2f});
  layer->setPosition({kView * 0.25f, 0.0f});
  auto gizmo = std::make_shared<PhTransformGizmoLayerComponent>();
  layer->addComponent(gizmo);
  scene.addPriorityEventHandler(gizmo.get());

  // The picture made as small as the view again.
  const auto drawn = [&](int ratio) {
    PhSceneCompositeRenderer renderer;
    renderer.setSize(kView * ratio, kView * ratio, static_cast<float>(ratio));
    renderer.setClearColor(kClear);
    std::vector<PhColor> pixels;
    if (!renderer.render(scene) || !renderer.image())
      return pixels;
    const float part = 1.0f / static_cast<float>(ratio * ratio);
    for (int y = 0; y < kView; ++y)
      for (int x = 0; x < kView; ++x) {
        PhColor sum(0.0f, 0.0f, 0.0f, 1.0f);
        for (int i = 0; i < ratio * ratio; ++i) {
          const PhColor c = renderer.image()->getPixel(x * ratio + i % ratio,
                                                       y * ratio + i / ratio);
          sum.r += c.r * part;
          sum.g += c.g * part;
          sum.b += c.b * part;
        }
        pixels.push_back(sum);
      }
    return pixels;
  };
  const std::vector<PhColor> plain = drawn(1);
  ASSERT_FALSE(plain.empty());
  for (const int ratio : {2, 3}) {
    const std::vector<PhColor> fine = drawn(ratio);
    ASSERT_EQ(fine.size(), plain.size());
    float sums[2][3] = {};
    int others = 0;
    for (size_t i = 0; i < plain.size(); ++i) {
      const PhColor &a = plain[i], &b = fine[i];
      const float channels[2][3] = {{a.r, a.g, a.b}, {b.r, b.g, b.b}};
      float apart = 0.0f;
      for (int c = 0; c < 3; ++c) {
        sums[0][c] += channels[0][c];
        sums[1][c] += channels[1][c];
        apart = std::max(apart, std::abs(channels[0][c] - channels[1][c]));
      }
      others += apart > 0.6f;
    }
    // The gizmo and its stripes, the guide, the stripes.
    for (int c = 0; c < 3; ++c) {
      EXPECT_GT(sums[0][c], 10.0f) << c;
      EXPECT_NEAR(sums[1][c] / sums[0][c], 1.0f, 0.12f) << ratio << " " << c;
    }
    EXPECT_LT(others, 12) << ratio;
  }
  scene.removePriorityEventHandler(gizmo.get());
}
// Switching it off stops the drawing, which is the same switch that stops the
// snapping -- one act, as a person would expect.
TEST_F(PhGuideOverlayRender, DisablingTheGuideStopsTheDrawing) {
  PhSceneComposite scene;
  auto *guide = addGuide(scene);

  ASSERT_GT(renderAndCountLit(scene), 0);

  guide->setEnabled(false);
  EXPECT_EQ(renderAndCountLit(scene), 0)
      << "a disabled guide is still on screen";
}

// A guide is an editor aid. It draws in the viewport overlay, never into a
// canvas -- a canvas is the picture that leaves the machine, and a guide
// projected onto a wall looks exactly like a guide until someone is in the
// room.
TEST_F(PhGuideOverlayRender, AGuideNeverReachesACanvas) {
  PhSceneComposite scene;

  auto *canvasLayer =
      scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  canvasLayer->setSize({static_cast<float>(kView), static_cast<float>(kView)});
  auto canvas = std::make_shared<PhCanvasLayerComponent>();
  canvas->setBackgroundColor(kClear);
  auto *canvasComponent = canvas.get();
  canvasLayer->addComponent(std::move(canvas));

  // Inside the canvas's own subtree, which is what a canvas composites.
  auto *guideNode = canvasLayer->addChild(std::make_unique<PhLayer>("Guide"));
  guideNode->setSize({kView * 0.75f, kView * 0.75f});
  auto guide = std::make_shared<PhGuideLayerComponent>();
  guide->setColumns(2);
  guide->setRows(2);
  guide->setColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  guideNode->addComponent(std::move(guide));

  ASSERT_GE(renderAndCountLit(scene), 0);

  // The master texture is what a projector would receive. Read it rather than
  // the viewport, which legitimately shows the guide.
  int width = 0, height = 0;
  auto master = canvasComponent->renderToTexture(width, height);
  ASSERT_NE(master, nullptr);
  PhImage surface(width, height, PhImage::Format::RGBA8);
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  ASSERT_NE(gs, nullptr);
  auto cb = gs->device()->acquireCommandBuffer();
  ASSERT_TRUE(cb && cb->isValid());
  ASSERT_TRUE(phDownload8Bits(*cb, *master, surface.data()));
  cb->submit(/*waitForIdle=*/true);

  EXPECT_EQ(litPixels(surface), 0)
      << "the guide was drawn into the picture that leaves the machine";
}
