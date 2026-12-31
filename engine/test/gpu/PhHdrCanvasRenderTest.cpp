#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuSampler.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhColorConvertBlit.hpp>
#include <render/PhPremultipliedBlit.hpp>
#include <render/PhTargetTerms.hpp>
#include <render/PhTexturePool.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/PhSceneCapture.hpp>
#include <scene/PhSceneColorMode.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/PhSceneCompositeRenderer.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhColorAdjustLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <Eigen/Core>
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
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    _scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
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
        _scene->rootLayer()->addChild(std::make_unique<PhLayer>("Main"));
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
    return _scenes->findRuntimeForSceneId(_scenes->getSceneId(kScenePath))
        .get();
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
    auto master = _canvas->sharedGpuTexture();
    if (!master)
      return {};
    format = master->format();
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    std::lock_guard lock(PhGpuServer::renderMutex());
    auto cb = gs->device()->acquireCommandBuffer();
    std::vector<float> pixels(kSize * kSize * 4);
    if (format == PhGpuTextureFormat::RGBA16F) {
      std::vector<uint16_t> halves(pixels.size());
      if (!master->download(*cb, halves.data()))
        return {};
      for (size_t i = 0; i < halves.size(); ++i)
        pixels[i] = halfToFloat(halves[i]);
    } else {
      std::vector<uint8_t> bytes(pixels.size());
      if (!phDownload8Bits(*cb, *master, bytes.data()))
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
    EXPECT_EQ(target->colorTarget()->format(), PhGpuTextureFormat::RGBA8);
    return image->getPixel(kSize / 2, kSize / 2).r;
  }
};

bool PhHdrCanvasRender::_engineReady = false;

constexpr int centre(int channel) {
  return ((kSize / 2) * kSize + kSize / 2) * 4 + channel;
}

// An HDR scene of its own, and all that shows its canvas in 8 bits.
constexpr int kWide = 512;
struct Shown {
  PhSceneComposite scene;
  PhLayer *canvas = nullptr;
  PhCanvasLayerComponent *component = nullptr;

  Shown() {
    scene.setColorMode(PhSceneColorMode::Hdr);
    canvas = scene.rootLayer()->addChild(std::make_unique<PhLayer>("Main"));
    canvas->setSize({kWide, kWide});
    auto made = std::make_shared<PhCanvasLayerComponent>();
    component = made.get();
    component->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas->addComponent(std::move(made));
    scene.load();
  }

  PhLayer *add(const PhVector2f &at, const PhVector2f &size,
               const PhColor &color) {
    PhLayer *layer = canvas->createChild("Layer");
    layer->setPosition(at);
    layer->setSize(size);
    auto renderer = std::make_shared<PhRendererLayerComponent>();
    renderer->setTint(color);
    layer->addComponent(std::move(renderer));
    return layer;
  }

  // What the canvas holds.
  std::vector<float> light() {
    scene.advanceContent(1.0);
    scene.beginRenderEpoch();
    int width = 0, height = 0;
    const auto texture = component->renderToTexture(width, height);
    if (!texture || texture->format() != PhGpuTextureFormat::RGBA16F)
      return {};
    std::vector<uint16_t> halves(size_t{4} * width * height);
    auto commands = device()->acquireCommandBuffer();
    if (!commands || !texture->download(*commands, halves.data()))
      return {};
    std::vector<float> out(halves.size());
    std::ranges::transform(halves, out.begin(), halfToFloat);
    return out;
  }

  static PhGpuDevice *device() {
    return PhEngine::instance().findSubsystem<PhGpuServer>()->device();
  }

  template <typename Draw> std::vector<uint8_t> drawn(const Draw &draw) {
    const auto to =
        PhTexturePool::take(kWide, kWide, PhGpuTextureFormat::RGBA8);
    const auto sampler = PhColorConvertBlit::newSampler();
    auto commands = device()->acquireCommandBuffer();
    std::vector<uint8_t> out(size_t{4} * kWide * kWide);
    if (!to || !sampler || !commands ||
        !draw(*commands, *component->gpuTexture(), *sampler, *to) ||
        !to->download(*commands, out.data()))
      return {};
    return out;
  }

  // In each of the ways there are.
  std::vector<std::pair<std::string, std::vector<uint8_t>>> pictures() {
    std::vector<std::pair<std::string, std::vector<uint8_t>>> out;
    const auto bytesOf = [](const PhImage *image) -> std::vector<uint8_t> {
      if (!image || image->width() != kWide || image->height() != kWide)
        return {};
      return {image->data(), image->data() + size_t{4} * kWide * kWide};
    };
    PhSceneCompositeRenderer view;
    view.setSize(kWide, kWide);
    view.setEditorOverlays(false);
    PhMatrix4f toNdc = PhMatrix4f::Identity();
    toNdc(0, 0) = toNdc(1, 1) = 2.0f / kWide;
    view.setView(toNdc);
    out.emplace_back("the view", view.render(scene) ? bytesOf(view.image())
                                                    : std::vector<uint8_t>{});
    PhSceneCaptureRequest request;
    request.viewId = canvas->id();
    out.emplace_back(
        "a capture",
        bytesOf(PhSceneCapture::capture(scene, request, {}).image.get()));
    out.emplace_back(
        "a texture",
        drawn([](auto &commands, auto &from, auto &sampler, auto &to) {
          return PhColorConvertBlit::draw(commands, from, sampler, to, true);
        }));
    out.emplace_back(
        "a panel",
        drawn([](auto &commands, auto &from, auto &sampler, auto &to) {
          return PhPremultipliedBlit::draw(commands, from, sampler, to);
        }));
    return out;
  }
};

} // namespace

// The canvas of an SDR scene holds the signal, in steps finer than 8 bits where
// the GPU can and the scene does not ask for 8.
TEST_F(PhHdrCanvasRender, AnSdrSceneDrawsASignal) {
  for (const auto mode : {PhSceneColorMode::Sdr, PhSceneColorMode::Sdr8}) {
    SCOPED_TRACE(static_cast<int>(mode));
    load(mode, kGrey);
    edit([] {});
    PhGpuTextureFormat format{};
    auto pixels = canvasPixels(format);
    if (pixels.empty())
      GTEST_SKIP() << "offscreen render unavailable";
    EXPECT_EQ(format, mode == PhSceneColorMode::Sdr8 ? PhGpuTextureFormat::RGBA8
                                                     : phSignalTargetFormat());
    EXPECT_NEAR(pixels[centre(0)], 0.5f, 2.0f / 255.0f);
    _scenes->unregisterScene(kScenePath);
    _registered = false;
  }
  EXPECT_FALSE(phHoldsLinearLight(phSignalTargetFormat()));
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
  ASSERT_EQ(format, phSignalTargetFormat());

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

// Light has steps between those of 8 bits. What shows it there is as bright on
// the whole, or a slow falloff would come out as bands.
TEST_F(PhHdrCanvasRender, ASlowFalloffIsShownWithoutBands) {
  Shown shown;
  auto *layer = shown.add({0.0f, 0.0f}, {kWide, kWide}, PhColor(1, 1, 1, 1.0f));
  auto shape = std::make_shared<PhShapeLayerComponent>();
  shape->setFill(PhShapeLayerComponent::Fill::Linear);
  shape->setFillGradient(
      PhGradient({{0.0f, PhColor(0.02f, 0.03f, 0.05f, 1.0f)},
                  {1.0f, PhColor(0.05f, 0.05f, 0.06f, 1.0f)}}));
  layer->addComponent(std::move(shape));
  const std::vector<float> light = shown.light();
  ASSERT_EQ(light.size(), size_t{4} * kWide * kWide);
  EXPECT_GT(light[(size_t{kWide} * 256 + 256) * 4], 0.0f);

  constexpr int kBlock = 16;
  for (const auto &[name, picture] : shown.pictures()) {
    SCOPED_TRACE(name);
    ASSERT_EQ(picture.size(), light.size());
    double most = 0.0;
    for (int x = 0; x + kBlock <= kWide; x += kBlock)
      for (int channel = 0; channel < 3; ++channel) {
        double off = 0.0;
        for (int i = 0; i < kBlock * kBlock; ++i) {
          const size_t at =
              (size_t{kWide} * (240 + i / kBlock) + x + i % kBlock) * 4 +
              channel;
          off += picture[at] - 255.0 * std::pow(light[at], 1.0 / 2.2);
        }
        most = std::max(most, std::abs(off) / (kBlock * kBlock));
      }
    EXPECT_LE(most, 0.1);
  }
}

// A colour of 8 bits comes back as it was, and in every pixel of it.
TEST_F(PhHdrCanvasRender, AColourOf8BitsIsShownAsItIs) {
  Shown shown;
  constexpr int kTiles = 16, kTile = kWide / kTiles;
  for (int i = 0; i < kTiles * kTiles; ++i) {
    const float value = static_cast<float>(i) / 255.0f;
    shown.add({(i % kTiles + 0.5f) * kTile - kWide * 0.5f,
               kWide * 0.5f - (i / kTiles + 0.5f) * kTile},
              {kTile, kTile}, PhColor(value, value, value, 1.0f));
  }
  ASSERT_FALSE(shown.light().empty());
  for (const auto &[name, picture] : shown.pictures()) {
    SCOPED_TRACE(name);
    ASSERT_EQ(picture.size(), size_t{4} * kWide * kWide);
    int others = 0;
    for (int y = 0; y < kWide; ++y)
      for (int x = 0; x < kWide; ++x) {
        const int value = y / kTile * kTiles + x / kTile;
        const size_t at = (size_t{kWide} * y + x) * 4;
        // What is brighter is toned down (toneMapToSdr).
        others += value <= 220 && picture[at] != value;
        EXPECT_EQ(picture[at + 3], 255);
      }
    EXPECT_EQ(others, 0);
  }
}

namespace {

// The canvas of an SDR scene that a picture of light is on, pixel for pixel,
// and each of the ways there are to draw one.
struct Way {
  const char *name;
  float behind; // the grey of the canvas
  std::function<void(PhLayer &, PhRendererLayerComponent &)> make;
  // What the canvas shows of a signal.
  std::function<float(float)> shown;
};

std::vector<uint8_t>
onAnSdrCanvas(const Way &way, const std::function<float(int, int)> &signalAt,
              int across = 0, std::vector<uint8_t> *inAView = nullptr) {
  auto image = std::make_shared<PhImage>(kWide, kWide, PhPixelFormat::RGBA16F);
  auto *halves = reinterpret_cast<Eigen::half *>(image->data());
  for (int y = 0; y < kWide; ++y)
    for (int x = 0; x < kWide; ++x) {
      const auto light =
          static_cast<Eigen::half>(std::pow(signalAt(x, y), 2.2f));
      auto *pixel = halves + (size_t{kWide} * y + x) * 4;
      std::fill_n(pixel, 3, light);
      pixel[3] = Eigen::half(1.0f);
    }
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(std::move(image));
  texture->update();

  Shown shown;
  shown.scene.setColorMode(PhSceneColorMode::Sdr);
  shown.component->setBackgroundColor(
      PhColor(way.behind, way.behind, way.behind, 1.0f));
  PhLayer *layer =
      shown.add({0.0f, 0.0f}, {kWide, kWide}, PhColor(1, 1, 1, 1.0f));
  auto sprite = std::make_shared<PhSpriteLayerComponent>();
  sprite->setTexture(PhRef<PhTextureResource>(texture));
  layer->addComponent(std::move(sprite));
  way.make(*layer, *layer->getComponent<PhRendererLayerComponent>());
  shown.scene.advanceContent(1.0);
  shown.scene.beginRenderEpoch();
  int width = 0, height = 0;
  const auto canvas = shown.component->renderToTexture(width, height);
  if (!canvas || phHoldsLinearLight(canvas->format()) || width != kWide ||
      height != kWide)
    return {};
  std::vector<uint8_t> out(size_t{4} * kWide * kWide);
  auto commands = Shown::device()->acquireCommandBuffer();
  if (!commands || !phDownload8Bits(*commands, *canvas, out.data()))
    return {};
  if (inAView) {
    commands->submit();
    PhSceneCompositeRenderer view;
    view.setSize(across, across);
    view.setEditorOverlays(false);
    PhMatrix4f toNdc = PhMatrix4f::Identity();
    toNdc(0, 0) = toNdc(1, 1) = 2.0f / kWide;
    view.setView(toNdc);
    if (view.render(shown.scene) && view.image())
      inAView->assign(view.image()->data(),
                      view.image()->data() + size_t{4} * across * across);
  }
  return out;
}

std::vector<Way> ways() {
  using Blend = PhRendererLayerComponent::BlendMode;
  const auto half = [](PhLayer &layer, auto &) { layer.setOpacity(0.5f); };
  return {{"as it is", 0.0f, [](auto &, auto &) {}, [](float s) { return s; }},
          {"half there", 0.2f, half, [](float s) { return s * 0.5f + 0.1f; }},
          {"hardly there", 0.2f,
           [](PhLayer &layer, auto &) { layer.setOpacity(0.1f); },
           [](float s) { return s * 0.1f + 0.18f; }},
          {"added", 0.2f,
           [](PhLayer &layer, PhRendererLayerComponent &renderer) {
             renderer.setBlendMode(Blend::Additive);
             layer.setOpacity(0.5f);
           },
           [](float s) { return s * 0.5f + 0.2f; }},
          {"multiplied", 1.0f,
           [](auto &, PhRendererLayerComponent &renderer) {
             renderer.setBlendMode(Blend::Multiply);
           },
           [](float s) { return s; }},
          {"corrected", 0.0f,
           [](PhLayer &layer, auto &) {
             auto adjust = std::make_shared<PhColorAdjustLayerComponent>();
             adjust->setGain(PhColor(0.8f, 0.8f, 0.8f, 1.0f));
             layer.addComponent(std::move(adjust));
           },
           [](float s) { return s * 0.8f; }}};
}

} // namespace

// The canvas of an SDR scene has 8 bits, and a picture of light has steps
// between: however it is drawn, a slow falloff in it comes out without bands.
TEST_F(PhHdrCanvasRender, APictureOfLightHasNoBandsOnAnSdrCanvas) {
  const auto signalAt = [](int x, int) {
    return 0.1f + 0.03f * static_cast<float>(x) / kWide;
  };
  constexpr int kBlock = 16;
  for (const Way &way : ways()) {
    SCOPED_TRACE(way.name);
    const auto picture = onAnSdrCanvas(way, signalAt);
    ASSERT_EQ(picture.size(), size_t{4} * kWide * kWide);
    double least = 255.0, most = -255.0;
    for (int left = kBlock; left < kWide; left += kBlock) {
      double off = 0.0;
      for (int i = 0; i < kBlock * kBlock; ++i) {
        const int x = left + i % kBlock, y = 240 + i / kBlock;
        off += picture[(size_t{kWide} * y + x) * 4] -
               255.0 * way.shown(signalAt(x, y));
      }
      least = std::min(least, off / (kBlock * kBlock));
      most = std::max(most, off / (kBlock * kBlock));
    }
    // A GPU may round what it blends the same way everywhere, which is no band.
    EXPECT_LE(most - least, 0.15);
    EXPECT_LE(std::max(most, -least), 0.35);
  }
}

// What 8 bits hold exactly is there as it was, in every pixel.
TEST_F(PhHdrCanvasRender, AColourOf8BitsInLightIsAsItWasOnAnSdrCanvas) {
  constexpr int kTiles = 16, kTile = kWide / kTiles;
  const auto valueAt = [](int x, int y) {
    return y / kTile * kTiles + x / kTile;
  };
  for (const Way &way : ways()) {
    if (way.shown(0.5f) != 0.5f)
      continue;
    SCOPED_TRACE(way.name);
    const auto picture = onAnSdrCanvas(way, [&](int x, int y) {
      return static_cast<float>(valueAt(x, y)) / 255.0f;
    });
    ASSERT_EQ(picture.size(), size_t{4} * kWide * kWide);
    int others = 0;
    for (int y = 0; y < kWide; ++y)
      for (int x = 0; x < kWide; ++x) {
        const int value = valueAt(x, y);
        // What is brighter is toned down (toneMapToSdr).
        others += value <= 220 && picture[(size_t{kWide} * y + x) * 4] != value;
      }
    EXPECT_EQ(others, 0);
  }
}

// Nor in a view that shows the canvas smaller, where what was dithered comes to
// values between the steps again.
TEST_F(PhHdrCanvasRender, ASmallerViewOfAnSdrCanvasHasNoBands) {
  const auto signalAt = [](double x) {
    return static_cast<float>(0.1 + 0.03 * x / kWide);
  };
  constexpr int kBlock = 16;
  for (const int across : {kWide, 400, 266, kWide / 2, 140}) {
    SCOPED_TRACE(across);
    std::vector<uint8_t> view;
    onAnSdrCanvas(
        ways().front(), [&](int x, int) { return signalAt(x); }, across, &view);
    ASSERT_EQ(view.size(), size_t{4} * across * across);
    for (int left = 0; left + kBlock <= across; left += kBlock) {
      double off = 0.0;
      for (int i = 0; i < kBlock * kBlock; ++i) {
        const int x = left + i % kBlock, y = 60 + i / kBlock;
        off += view[(size_t(across) * y + x) * 4] -
               255.0 * signalAt((x + 0.5) * kWide / across - 0.5);
      }
      EXPECT_NEAR(off / (kBlock * kBlock), 0.0, 0.15) << left;
    }
  }
}
