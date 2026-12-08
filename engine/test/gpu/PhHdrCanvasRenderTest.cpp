#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/PhSceneColorMode.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>

#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// An HDR scene draws its canvas in linear light, RGBA16F, 1.0 the reference
// white: what an SDR scene draws as a signal arrives decoded, and what is
// brighter than white is kept rather than clipped. Whatever reads the canvas
// as a signal -- an RGBA8 texture, a capture -- gets it tone mapped back down,
// so the same picture looks the same in either mode.
namespace {

constexpr const char *kScenePath = "scenes/hdr-canvas.scene";
constexpr int kSize = 16;
constexpr PhColor kGrey{0.5f, 0.5f, 0.5f, 1.0f};

float halfToFloat(uint16_t half) {
  const uint32_t sign = (half >> 15) & 1u;
  const int exponent = (half >> 10) & 0x1f;
  const uint32_t mantissa = half & 0x3ffu;
  float value;
  if (exponent == 0)
    value = std::ldexp(static_cast<float>(mantissa), -24);
  else if (exponent == 31)
    value = mantissa ? NAN : INFINITY;
  else
    value = std::ldexp(static_cast<float>(mantissa | 0x400u), exponent - 25);
  return sign ? -value : value;
}

class PhHdrCanvasRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhSceneServer *_scenes = nullptr;
  std::shared_ptr<PhSceneComposite> _scene;
  PhCanvasLayerComponent *_canvas = nullptr;
  PhRendererLayerComponent *_fill = nullptr;
  std::shared_ptr<PhRenderTextureResource> _reader;
  bool _registered = false;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    _scenes = PhEngine::getInstance().findSubsystem<PhSceneServer>();
    ASSERT_NE(_scenes, nullptr);
  }

  void TearDown() override {
    if (_registered)
      _scenes->unregisterScene(kScenePath);
    _scene.reset();
    _reader.reset();
  }

  // One canvas, filled edge to edge with `tint`.
  void load(PhSceneColorMode mode, const PhColor &tint) {
    _scene = std::make_shared<PhSceneComposite>();
    _scene->setColorMode(mode);

    auto *canvasNode =
        _scene->getRootLayer()->addChild(std::make_unique<PhLayer>("Main"));
    canvasNode->setSize({static_cast<float>(kSize), static_cast<float>(kSize)});
    auto canvas = std::make_shared<PhCanvasLayerComponent>();
    _canvas = canvas.get();
    canvasNode->addComponent(std::move(canvas));

    auto *fill = canvasNode->addChild(std::make_unique<PhLayer>("Fill"));
    fill->setSize({static_cast<float>(kSize), static_cast<float>(kSize)});
    auto renderer = std::make_shared<PhRendererLayerComponent>();
    renderer->setTint(tint);
    _fill = renderer.get();
    fill->addComponent(std::move(renderer));

    ASSERT_TRUE(_scenes->registerScene(kScenePath, _scene));
    _registered = true;
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kScenePath)));

    // A canvas nothing reads is never drawn: an SDR texture showing it keeps
    // the runtime rendering it, the way a 3D surface would.
    _reader = std::make_shared<PhRenderTextureResource>();
    _reader->setSize(kSize, kSize);
    edit([&] { _canvas->setTargetTexture(_reader); });
  }

  PhSceneRuntime *runtime() {
    return _scenes->getRuntimeForSceneId(_scenes->getSceneId(kScenePath)).get();
  }

  void edit(std::function<void()> change) {
    auto *rt = runtime();
    ASSERT_NE(rt, nullptr);
    ASSERT_TRUE(rt->runTaskSync([&](PhScene &) { change(); }));
    rt->update();
  }

  // The canvas's own texture, a float canvas as floats. Empty when it never
  // rendered.
  std::vector<float> canvasPixels(PhGpuTextureFormat &format) {
    auto master = _canvas->getSharedGpuTexture();
    if (!master)
      return {};
    format = master->format();
    auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
    std::lock_guard lock(PhGpuServer::renderMutex());
    auto cb = gs->getDevice()->acquireCommandBuffer();
    std::vector<float> pixels(kSize * kSize * 4);
    if (format == PhGpuTextureFormat::RGBA16F) {
      std::vector<uint16_t> halves(pixels.size());
      if (!master->download(*cb, halves.data()))
        return {};
      for (size_t i = 0; i < halves.size(); ++i)
        pixels[i] = halfToFloat(halves[i]);
    } else {
      std::vector<uint8_t> bytes(pixels.size());
      if (!master->download(*cb, bytes.data()))
        return {};
      for (size_t i = 0; i < bytes.size(); ++i)
        pixels[i] = bytes[i] / 255.0f;
    }
    return pixels;
  }

  // The canvas copied into an RGBA8 render texture, the way a 3D material
  // would read it, red at the centre.
  float centreThroughAnSdrTexture() {
    auto target = std::make_shared<PhRenderTextureResource>();
    target->setSize(kSize, kSize);
    edit([&] { _canvas->setTargetTexture(target); });
    auto image = target->acquireImage();
    edit([&] { _canvas->setTargetTexture({}); });
    if (!image)
      return NAN;
    EXPECT_EQ(target->getColorTarget()->format(), PhGpuTextureFormat::RGBA8);
    return image->getPixel(kSize / 2, kSize / 2).r;
  }
};

bool PhHdrCanvasRender::_engineReady = false;

constexpr int centre(int channel) {
  return ((kSize / 2) * kSize + kSize / 2) * 4 + channel;
}

} // namespace

// An SDR scene is as it always was: an 8-bit canvas holding the signal.
TEST_F(PhHdrCanvasRender, AnSdrSceneKeepsAn8BitCanvas) {
  load(PhSceneColorMode::Sdr, kGrey);
  edit([] {});
  PhGpuTextureFormat format{};
  auto pixels = canvasPixels(format);
  if (pixels.empty())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_EQ(format, PhGpuTextureFormat::RGBA8);
  EXPECT_NEAR(pixels[centre(0)], 0.5f, 2.0f / 255.0f);
}

// An HDR scene's canvas is float, and the grey a user picked as a signal
// arrives decoded: 0.5 is 0.5^2.2 of reference white.
TEST_F(PhHdrCanvasRender, AnHdrSceneDrawsLinearLightIntoAFloatCanvas) {
  load(PhSceneColorMode::Hdr, kGrey);
  edit([] {});
  PhGpuTextureFormat format{};
  auto pixels = canvasPixels(format);
  if (pixels.empty())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_EQ(format, PhGpuTextureFormat::RGBA16F);
  const float expected = std::pow(0.5f, 2.2f);
  for (int c = 0; c < 3; ++c)
    EXPECT_NEAR(pixels[centre(c)], expected, 0.01f) << "channel " << c;
  EXPECT_NEAR(pixels[centre(3)], 1.0f, 0.001f);
}

// Brighter than white survives: an SDR canvas would clip it at 1.
TEST_F(PhHdrCanvasRender, AnHdrCanvasKeepsLightAboveReferenceWhite) {
  load(PhSceneColorMode::Hdr, PhColor{2.0f, 2.0f, 2.0f, 1.0f});
  edit([] {});
  PhGpuTextureFormat format{};
  auto pixels = canvasPixels(format);
  if (pixels.empty())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_EQ(format, PhGpuTextureFormat::RGBA16F);
  EXPECT_NEAR(pixels[centre(1)], std::pow(2.0f, 2.2f), 0.05f);
}

// Switching the mode on a running scene rebuilds the canvas in the new format.
TEST_F(PhHdrCanvasRender, SwitchingTheModeRebuildsTheCanvas) {
  load(PhSceneColorMode::Sdr, kGrey);
  edit([] {});
  PhGpuTextureFormat format{};
  if (canvasPixels(format).empty())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_EQ(format, PhGpuTextureFormat::RGBA8);

  edit([&] { _scene->setColorMode(PhSceneColorMode::Hdr); });
  // A change of its own, so the step has to draw whether or not the mode
  // asked for it.
  edit([&] { _fill->setTint(PhColor{0.25f, 0.25f, 0.25f, 1.0f}); });
  auto pixels = canvasPixels(format);
  ASSERT_FALSE(pixels.empty());
  EXPECT_EQ(format, PhGpuTextureFormat::RGBA16F);
  EXPECT_NEAR(pixels[centre(0)], std::pow(0.25f, 2.2f), 0.01f);
}

// Read as a signal, the HDR canvas is the SDR one again: an RGBA8 texture
// showing either gets about the same grey. Tone mapping bends it a little.
TEST_F(PhHdrCanvasRender, AnSdrTextureSeesTheSamePictureInEitherMode) {
  load(PhSceneColorMode::Sdr, kGrey);
  const float sdr = centreThroughAnSdrTexture();
  if (std::isnan(sdr))
    GTEST_SKIP() << "offscreen render unavailable";
  _scenes->unregisterScene(kScenePath);
  _registered = false;

  load(PhSceneColorMode::Hdr, kGrey);
  const float hdr = centreThroughAnSdrTexture();
  ASSERT_FALSE(std::isnan(hdr));
  EXPECT_NEAR(sdr, 0.5f, 2.0f / 255.0f);
  EXPECT_NEAR(hdr, sdr, 0.05f) << "the HDR canvas reads as another picture";
}
