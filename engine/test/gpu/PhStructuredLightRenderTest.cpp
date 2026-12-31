#include <PhEngine.hpp>
#include <calibration/PhGrayCode.hpp>
#include <command/calibration/PhFitWarpToScanCommand.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/calibration/PhStructuredLightResource.hpp>
#include <resource/calibration/PhTestPatternResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>
#include <scene/composite/components/PhWarpLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <cmath>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// Through the real thing: a Test Pattern on a Sprite on a canvas, as it goes to
// a projector. A scan is only as good as each projector pixel being the
// pattern's. And a warp fitted to a scan, drawn, and looked at through the same
// room.
namespace {

constexpr int kWidth = 512;
constexpr int kHeight = 320;

class PhStructuredLightRender : public ::testing::Test {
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
};

bool PhStructuredLightRender::_engineReady = false;

struct Canvas {
  PhSceneComposite scene;
  PhCanvasLayerComponent *canvas = nullptr;
  PhLayer *layer = nullptr;
  PhSpriteLayerComponent *sprite = nullptr;

  explicit Canvas(std::shared_ptr<PhTextureResource> texture) {
    const PhVector2f size{static_cast<float>(kWidth),
                          static_cast<float>(kHeight)};
    auto *canvasLayer =
        scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvasLayer->setSize(size);
    auto canvasComponent = std::make_shared<PhCanvasLayerComponent>();
    canvasComponent->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas = canvasComponent.get();
    canvasLayer->addComponent(std::move(canvasComponent));
    layer = canvasLayer->addChild(std::make_unique<PhLayer>("Layer"));
    layer->setSize(size);
    auto spriteComponent = std::make_shared<PhSpriteLayerComponent>();
    sprite = spriteComponent.get();
    spriteComponent->setTexture(PhRef<PhTextureResource>(texture));
    layer->addComponent(std::move(spriteComponent));
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    scene.load(); // what runs updateContent, as a runtime has it
  }

  std::shared_ptr<PhImage> read() {
    scene.updateContent();
    scene.beginRenderEpoch();
    int w = 0, h = 0;
    auto target = canvas->renderToTexture(w, h);
    auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!target || !server || !server->device())
      return nullptr;
    auto commands = server->device()->acquireCommandBuffer();
    if (!commands || !commands->isValid())
      return nullptr;
    auto out = std::make_shared<PhImage>(w, h, PhPixelFormat::RGBA8);
    if (!phDownload8Bits(*commands, *target, out->data()))
      return nullptr;
    commands->submit(/*waitForIdle=*/true);
    return out;
  }
};

} // namespace

// Pixel for pixel: the finest stripes are one pixel wide, and one blended pixel
// is a column read wrong.
TEST_F(PhStructuredLightRender, EachPixelOfThePatternIsAPixelOfTheCanvas) {
  auto pattern = std::make_shared<PhTestPatternResource>();
  pattern->setWidth(kWidth);
  pattern->setHeight(kHeight);
  pattern->setPattern(PhTestPatternKind::GrayCode);
  pattern->enable();
  {
    Canvas canvas(pattern);
    for (int step = 0; step < pattern->stepCount(); ++step) {
      pattern->setStep(step);
      const auto shown = canvas.read();
      ASSERT_NE(shown, nullptr);
      ASSERT_EQ(shown->width(), kWidth);
      const auto expected = pattern->acquireImage();
      int wrong = 0;
      for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) {
          const uint8_t got = shown->data()[(y * kWidth + x) * 4];
          const uint8_t want = expected->data()[(y * kWidth + x) * 4];
          if (std::abs(got - want) > 2)
            ++wrong;
        }
      EXPECT_EQ(wrong, 0) << "step " << step;
    }
  }
  pattern->disable();
}

// The whole of the third part: a room, a scan of it, a warp fitted to the scan.
// A spot at each place of the picture has to appear, through the room, at that
// place of what the camera was told to fill.
TEST_F(PhStructuredLightRender, AFittedWarpLooksSquareFromTheCamera) {
  // Camera pixel -> projector pixel, on a wall that bulges and is seen askew.
  const auto sees = [](float x, float y) {
    const float nx = (x - 320.0f) / 320.0f;
    const float ny = (y - 180.0f) / 320.0f;
    const float w = 1.0f + 0.12f * nx - 0.08f * ny;
    const float r = nx * nx + ny * ny;
    const float along = (nx + 0.1f * ny) / w * (1.0f + 0.1f * r);
    const float upDown = (ny - 0.06f * nx) / w * (1.0f + 0.1f * r);
    return PhVector2f(256.0f + 300.0f * along, 160.0f + 300.0f * upDown);
  };

  // What a scan of it would have found.
  PhGrayCodeLayout layout;
  layout.pictureWidth = layout.width = kWidth;
  layout.pictureHeight = layout.height = kHeight;
  PhGrayCodeMap map;
  map.width = 640;
  map.height = 360;
  map.projectorWidth = kWidth;
  map.projectorHeight = kHeight;
  map.u.assign(640 * 360, -1.0f);
  map.v.assign(640 * 360, -1.0f);
  for (int y = 0; y < 360; ++y)
    for (int x = 0; x < 640; ++x) {
      const PhVector2f p = sees(static_cast<float>(x), static_cast<float>(y));
      if (p.x() >= 0.0f && p.y() >= 0.0f && p.x() <= kWidth - 1.0f &&
          p.y() <= kHeight - 1.0f) {
        map.u[y * 640 + x] = p.x();
        map.v[y * 640 + x] = p.y();
      }
    }
  auto scanner = std::make_shared<PhStructuredLightResource>();
  scanner->setSamples(phSampleProjection(map, layout, 8));

  // A picture of spots: where each ends up says where that part went.
  constexpr int kPicture = 400;
  constexpr int kPictureDown = 300;
  auto picture =
      std::make_shared<PhImage>(kPicture, kPictureDown, PhPixelFormat::RGBA8);
  picture->fill(0, 0, 0, 255);
  struct Spot {
    int column;
    int row;
  };
  std::vector<Spot> spots;
  for (int row = 1; row < 6; ++row)
    for (int column = 1; column < 8; ++column)
      spots.push_back({column * kPicture / 8, row * kPictureDown / 6});
  for (const Spot &spot : spots)
    for (int y = -5; y <= 5; ++y)
      for (int x = -5; x <= 5; ++x) {
        const float value = 255.0f * std::exp(-(x * x + y * y) / 8.0f);
        uint8_t *p =
            picture->data() +
            (static_cast<size_t>(spot.row + y) * kPicture + spot.column + x) *
                4;
        p[0] = p[1] = p[2] = static_cast<uint8_t>(value);
      }
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(picture);
  texture->update();

  Canvas canvas(texture);
  auto warp = std::make_shared<PhWarpLayerComponent>();
  auto *warpComponent = warp.get();
  canvas.layer->addComponent(std::move(warp));
  warpComponent->setTessellation(8);
  const PhVector4f region(120.0f, 60.0f, 400.0f, 240.0f);
  scanner->setWarpRegion(region);

  const auto before = canvas.read();
  ASSERT_NE(before, nullptr);

  PhFitWarpToScanCommand fit(scanner.get(), warpComponent);
  fit.execute();
  EXPECT_EQ(warpComponent->warpMode(), PhWarpMode::Warp);
  EXPECT_EQ(warpComponent->grid().x(), 17);
  EXPECT_EQ(warpComponent->grid().y(), 11);

  const auto thrown = canvas.read();
  ASSERT_NE(thrown, nullptr);

  // Through the room, back to the camera.
  const auto seen = [&](float x, float y) {
    const PhVector2f p = sees(x, y);
    const int px = static_cast<int>(std::lround(p.x()));
    const int py = static_cast<int>(std::lround(p.y()));
    if (px < 0 || py < 0 || px >= kWidth || py >= kHeight)
      return 0.0f;
    return static_cast<float>(thrown->data()[(py * kWidth + px) * 4]);
  };
  double worst = 0.0;
  double sum = 0.0;
  for (const Spot &spot : spots) {
    const float wantX =
        region.x() + region.z() * (spot.column + 0.5f) / kPicture;
    const float wantY =
        region.y() + region.w() * (spot.row + 0.5f) / kPictureDown;
    double total = 0.0, sx = 0.0, sy = 0.0;
    for (int y = -12; y <= 12; ++y)
      for (int x = -12; x <= 12; ++x) {
        const float value =
            seen(wantX + static_cast<float>(x), wantY + static_cast<float>(y));
        total += value;
        sx += value * x;
        sy += value * y;
      }
    ASSERT_GT(total, 0.0) << spot.column << "," << spot.row;
    const double off = std::hypot(sx / total, sy / total);
    worst = std::max(worst, off);
    sum += off;
  }
  std::cout << "mean " << sum / spots.size() << " px, worst " << worst
            << " px of the camera\n";
  EXPECT_LT(worst, 1.0);

  // One undo gets the warp back.
  fit.undo();
  EXPECT_EQ(warpComponent->grid().x(), 2);
  const auto undone = canvas.read();
  ASSERT_NE(undone, nullptr);
  EXPECT_EQ(std::memcmp(undone->data(), before->data(), undone->totalBytes()),
            0);
}
