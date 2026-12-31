#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhColorSpace.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhOutputCompositor.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>
#include <vector>

#include <Eigen/Core>
#include <gtest/gtest.h>

// The compositor is what every output shares: crop, aspect-fit placement and
// edge blending happen here once, for a window swapchain or for the offscreen
// image an NDI / DeckLink target reads back. None of that is observable except
// in pixels, and the edge-blend ramp in particular is a claim about a shader
// identity (paired ramps summing to one), so these render for real and read the
// result back.
namespace {

class PhOutputCompositorRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhGpuDevice *_device = nullptr;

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
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    ASSERT_NE(gs, nullptr);
    _device = gs->device();
    ASSERT_NE(_device, nullptr);
  }

  // A sampleable RGBA8 texture holding `image`.
  std::unique_ptr<PhGpuTexture> makeSource(const PhImage &image) {
    auto texture = _device->newTexture();
    texture->setFormat(PhGpuTextureFormat::RGBA8);
    texture->setSize(image.width(), image.height());
    texture->setUsage(PhGpuTextureUsage::Sampler);
    if (!texture->create())
      return nullptr;
    auto cb = _device->acquireCommandBuffer();
    if (!cb || !texture->uploadFromImage(*cb, image))
      return nullptr;
    cb->submit();
    return texture;
  }

  std::unique_ptr<PhGpuTexture> makeTarget(int width, int height) {
    auto texture = _device->newTexture();
    texture->setFormat(PhGpuTextureFormat::RGBA8);
    texture->setSize(static_cast<uint32_t>(width),
                     static_cast<uint32_t>(height));
    texture->setUsage(PhGpuTextureUsage::ColorTarget |
                      PhGpuTextureUsage::Sampler);
    if (!texture->create())
      return nullptr;
    return texture;
  }

  // Composite `layers` into a fresh target and read the pixels back (RGBA8,
  // tightly packed, row 0 = top).
  std::vector<uint8_t> composite(const std::vector<PhOutputFeed> &layers,
                                 int width, int height) {
    auto target = makeTarget(width, height);
    EXPECT_NE(target, nullptr);
    if (!target)
      return {};

    PhOutputCompositor compositor;
    auto cb = _device->acquireCommandBuffer();
    EXPECT_TRUE(cb && cb->isValid());
    if (!cb || !cb->isValid())
      return {};
    EXPECT_TRUE(compositor.render(*cb, *target, layers));

    std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4, 0);
    EXPECT_TRUE(target->download(*cb, pixels.data()));
    // The compositor's GPU objects must go before the device outlives them.
    compositor.invalidate();
    return pixels;
  }
};

bool PhOutputCompositorRender::_engineReady = false;

// An HDR output's surface: what the compositor writes for a PQ or HLG signal,
// read back as 10-bit channels (0..1). Free functions rather than another
// fixture, which would initialize the engine a second time.

// A float texture -- an HDR canvas, linear light -- cleared to `light`.
std::unique_ptr<PhGpuTexture> makeLinearSource(PhGpuDevice &device,
                                               float light) {
  auto texture = device.newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA16F);
  texture->setSize(16, 16);
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  if (!texture->create())
    return nullptr;
  auto cb = device.acquireCommandBuffer();
  PhGpuColorTargetInfo color;
  color.texture = texture.get();
  color.clearColor = PhColor(light, light, light, 1.0f);
  color.clear = true;
  color.store = true;
  if (!cb || !cb->beginRenderPass(&color, 1))
    return nullptr;
  cb->endRenderPass();
  cb->submit();
  return texture;
}

// The middle row of `layers` composited for `output` into a size x size
// RGB10A2 target.
std::vector<PhRgbF> compositeRow(PhGpuDevice &device,
                                 const std::vector<PhOutputFeed> &layers,
                                 const PhColorSpace &output, int size = 16) {
  auto target = device.newTexture();
  target->setFormat(PhGpuTextureFormat::RGB10A2);
  target->setSize(size, size);
  target->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  EXPECT_TRUE(target->create());

  PhOutputCompositor compositor;
  auto cb = device.acquireCommandBuffer();
  EXPECT_TRUE(compositor.render(*cb, *target, layers,
                                PhColor(0.0f, 0.0f, 0.0f, 1.0f), output));
  std::vector<uint32_t> words(static_cast<size_t>(size) * size, 0);
  EXPECT_TRUE(target->download(*cb, words.data()));
  compositor.invalidate();
  std::vector<PhRgbF> row;
  for (int x = 0; x < size; ++x) {
    const uint32_t word = words[static_cast<size_t>(size / 2) * size + x];
    row.push_back({(word & 0x3ff) / 1023.0f, (word >> 10 & 0x3ff) / 1023.0f,
                   (word >> 20 & 0x3ff) / 1023.0f});
  }
  return row;
}

// The centre of `layer` composited for `output` into RGB10A2.
PhRgbF compositeCentre(PhGpuDevice &device, const PhOutputFeed &layer,
                       const PhColorSpace &output) {
  constexpr int kSize = 16;
  return compositeRow(device, {layer}, output, kSize)[kSize / 2];
}

const PhColorSpace kPq{PhColorPrimaries::BT2020, PhColorTransfer::Pq};
const PhColorSpace kHlg{PhColorPrimaries::BT2020, PhColorTransfer::Hlg};

// One 10-bit step either way, and the GPU's float rounding.
constexpr float kTenBitTolerance = 1.5f / 1023.0f;

void expectSignal(const PhRgbF &got, const PhRgbF &want, const char *what) {
  EXPECT_NEAR(got.r, want.r, kTenBitTolerance) << what << ": red";
  EXPECT_NEAR(got.g, want.g, kTenBitTolerance) << what << ": green";
  EXPECT_NEAR(got.b, want.b, kTenBitTolerance) << what << ": blue";
}

PhImage solidImage(int width, int height, uint8_t r, uint8_t g, uint8_t b) {
  PhImage image;
  image.resize(width, height, PhImage::Format::RGBA8);
  auto *p = image.data();
  for (int i = 0; i < width * height; ++i) {
    p[i * 4 + 0] = r;
    p[i * 4 + 1] = g;
    p[i * 4 + 2] = b;
    p[i * 4 + 3] = 255;
  }
  return image;
}

// Left half red, right half green -- so a horizontal crop is visible in one
// channel comparison rather than a gradient guess.
PhImage splitImage(int width, int height) {
  PhImage image;
  image.resize(width, height, PhImage::Format::RGBA8);
  auto *p = image.data();
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      const size_t i = (static_cast<size_t>(y) * width + x) * 4;
      const bool left = x < width / 2;
      p[i + 0] = left ? 255 : 0;
      p[i + 1] = left ? 0 : 255;
      p[i + 2] = 0;
      p[i + 3] = 255;
    }
  }
  return image;
}

// A signal as an HDR canvas holds it: light, premultiplied, in half floats.
constexpr int kLit = 256;
struct Lit {
  std::unique_ptr<PhGpuTexture> texture;
  std::vector<float> held; // the signal of each pixel and how much covers it
};
Lit makeLight(
    PhGpuDevice &device,
    const std::function<std::pair<float, float>(int, int)> &signalAt) {
  PhImage image(kLit, kLit, PhPixelFormat::RGBA16F);
  auto *halves = reinterpret_cast<Eigen::half *>(image.data());
  Lit lit;
  for (int y = 0; y < kLit; ++y)
    for (int x = 0; x < kLit; ++x) {
      const auto [signal, cover] = signalAt(x, y);
      const size_t at = (size_t{kLit} * y + x) * 4;
      for (int channel = 0; channel < 3; ++channel)
        halves[at + channel] =
            static_cast<Eigen::half>(std::pow(signal, 2.2f) * cover);
      halves[at + 3] = static_cast<Eigen::half>(cover);
      lit.held.insert(lit.held.end(), {signal, cover});
    }
  lit.texture = device.newTexture();
  lit.texture->setFormat(PhGpuTextureFormat::RGBA16F);
  lit.texture->setSize(kLit, kLit);
  lit.texture->setUsage(PhGpuTextureUsage::Sampler);
  auto cb = device.acquireCommandBuffer();
  if (!lit.texture->create() || !cb ||
      !lit.texture->uploadFromImage(*cb, image))
    return {};
  cb->submit();
  return lit;
}

uint8_t channelAt(const std::vector<uint8_t> &pixels, int width, int x, int y,
                  int channel) {
  return pixels[(static_cast<size_t>(y) * width + x) * 4 + channel];
}

} // namespace

// A layer with no crop, no blend and a matching aspect covers the target
// exactly: whatever the source is, that is what comes out.
TEST_F(PhOutputCompositorRender, FullFrameLayerFillsTarget) {
  auto source = makeSource(solidImage(64, 64, 40, 160, 220));
  ASSERT_NE(source, nullptr);

  PhOutputFeed layer;
  layer.texture = source.get();
  auto pixels = composite({layer}, 64, 64);
  ASSERT_EQ(pixels.size(), 64u * 64u * 4u);

  for (int y : {0, 31, 63}) {
    for (int x : {0, 31, 63}) {
      EXPECT_NEAR(channelAt(pixels, 64, x, y, 0), 40, 2)
          << "x=" << x << " y=" << y;
      EXPECT_NEAR(channelAt(pixels, 64, x, y, 1), 160, 2)
          << "x=" << x << " y=" << y;
      EXPECT_NEAR(channelAt(pixels, 64, x, y, 2), 220, 2)
          << "x=" << x << " y=" << y;
    }
  }
}

// dst places the layer in a sub-rect of the target; everything outside it keeps
// the clear. This is the video-wall / multiviewer cell.
TEST_F(PhOutputCompositorRender, DstRectPlacesLayerAndLeavesRestCleared) {
  // 32x64 source in a half-width cell of a 64x64 target: aspects match, so the
  // cell is filled exactly and any letterbox would be a failure, not rounding.
  auto source = makeSource(solidImage(32, 64, 255, 255, 255));
  ASSERT_NE(source, nullptr);

  PhOutputFeed layer;
  layer.texture = source.get();
  layer.dstX = 0.0f;
  layer.dstW = 0.5f;
  auto pixels = composite({layer}, 64, 64);
  ASSERT_EQ(pixels.size(), 64u * 64u * 4u);

  for (int y : {0, 32, 63}) {
    EXPECT_NEAR(channelAt(pixels, 64, 2, y, 1), 255, 2) << "left, y=" << y;
    EXPECT_NEAR(channelAt(pixels, 64, 29, y, 1), 255, 2) << "left, y=" << y;
    EXPECT_EQ(channelAt(pixels, 64, 34, y, 1), 0) << "right, y=" << y;
    EXPECT_EQ(channelAt(pixels, 64, 63, y, 1), 0) << "right, y=" << y;
  }
}

// src crops the source before placement: one big canvas, each output showing
// its own tile.
TEST_F(PhOutputCompositorRender, SrcRectCropsSource) {
  auto source = makeSource(splitImage(64, 64));
  ASSERT_NE(source, nullptr);

  PhOutputFeed layer;
  layer.texture = source.get();
  layer.srcX = 0.5f; // right half only -> green
  layer.srcW = 0.5f;
  // 32x64 crop into a 32x64 target: matching aspect, so the crop fills it.
  auto pixels = composite({layer}, 32, 64);
  ASSERT_EQ(pixels.size(), 32u * 64u * 4u);

  for (int y : {0, 32, 63}) {
    for (int x : {2, 16, 29}) {
      EXPECT_LT(channelAt(pixels, 32, x, y, 0), 8) << "red leaked at x=" << x;
      EXPECT_GT(channelAt(pixels, 32, x, y, 1), 240) << "not green at x=" << x;
    }
  }
}

// The edge ramp is a symmetric S-gain, not a bare pow: zero slope at both ends
// (no Mach band) and 0.5 at the midpoint. A bare pow(t, 2.2) would read ~0.22
// at the midpoint instead.
TEST_F(PhOutputCompositorRender, EdgeBlendRampIsSymmetricSGain) {
  auto source = makeSource(solidImage(64, 64, 255, 255, 255));
  ASSERT_NE(source, nullptr);

  PhOutputFeed layer;
  layer.texture = source.get();
  layer.blend.widthL = 1.0f; // ramp across the whole image
  layer.blend.gammaL = 2.2f;
  auto pixels = composite({layer}, 64, 64);
  ASSERT_EQ(pixels.size(), 64u * 64u * 4u);

  // Midpoint is half brightness for any gamma.
  EXPECT_NEAR(channelAt(pixels, 64, 32, 32, 1), 128, 6);
  // Quarter point: 0.5 * (2*0.25)^2.2 = 0.109 -> ~28.
  EXPECT_NEAR(channelAt(pixels, 64, 16, 32, 1), 28, 8);
  // Ends are dark and full, and the ramp is monotonic between them.
  EXPECT_LT(channelAt(pixels, 64, 0, 32, 1), 12);
  EXPECT_GT(channelAt(pixels, 64, 63, 32, 1), 243);
  EXPECT_LT(channelAt(pixels, 64, 16, 32, 1), channelAt(pixels, 64, 32, 32, 1));
  EXPECT_LT(channelAt(pixels, 64, 32, 32, 1), channelAt(pixels, 64, 48, 32, 1));
}

// The property the whole soft-edge scheme rests on: two projectors overlapping,
// one ramping in from the left and the other from the right, sum to a uniform
// image. It needs both halves to hold -- the shader identity f(t)+f(1-t)==1 and
// additive compositing -- so this fails if either regresses.
TEST_F(PhOutputCompositorRender, PairedEdgeRampsSumToUniform) {
  auto source = makeSource(solidImage(64, 64, 255, 255, 255));
  ASSERT_NE(source, nullptr);

  PhOutputFeed left;
  left.texture = source.get();
  left.blend.widthL = 1.0f;

  PhOutputFeed right;
  right.texture = source.get();
  right.blend.widthR = 1.0f;

  auto pixels = composite({left, right}, 64, 64);
  ASSERT_EQ(pixels.size(), 64u * 64u * 4u);

  for (int x : {0, 8, 16, 32, 48, 56, 63}) {
    EXPECT_NEAR(channelAt(pixels, 64, x, 32, 1), 255, 3)
        << "seam at x=" << x << " (paired ramps must sum to full brightness)";
  }
}

// An SDR canvas on an HDR output: its white is reference white (203 cd/m2),
// which PQ puts at 58% and HLG at 75% (BT.2408), and a grey keeps its place
// below it. The CPU's formulas say what the codes are.
TEST_F(PhOutputCompositorRender, AnSdrCanvasLandsOnReferenceWhite) {
  for (const uint8_t level : {uint8_t{255}, uint8_t{128}}) {
    auto source = makeSource(solidImage(16, 16, level, level, level));
    ASSERT_NE(source, nullptr);
    PhOutputFeed layer;
    layer.texture = source.get();
    const float light = std::pow(level / 255.0f, 2.2f);
    for (const PhColorSpace &output : {kPq, kHlg}) {
      const PhRgbF want = phLinearToSignal({light, light, light}, output);
      expectSignal(compositeCentre(*_device, layer, output), want,
                   output == kPq ? "PQ" : "HLG");
    }
  }
  // The anchor itself, so the formulas are not only checked against
  // themselves: 203 cd/m2 is PQ code 0.58.
  EXPECT_NEAR(phLinearToSignal({1, 1, 1}, kPq).g, 0.5806f, 0.001f);
}

// The signal is BT.2020: a BT.709 red is a mix there, so green and blue are
// not zero. A primaries conversion left out shows as pure red.
TEST_F(PhOutputCompositorRender, ColoursAreCarriedOnBt2020) {
  auto source = makeSource(solidImage(16, 16, 255, 0, 0));
  ASSERT_NE(source, nullptr);
  PhOutputFeed layer;
  layer.texture = source.get();
  const PhRgbF got = compositeCentre(*_device, layer, kPq);
  expectSignal(got, phLinearToSignal({1, 0, 0}, kPq), "BT.709 red in PQ");
  EXPECT_GT(got.g, 0.2f) << "red went out on BT.709 primaries";
}

// An HDR canvas's highlights reach the signal: 1000 cd/m2 is PQ 0.75, where an
// SDR output would have rolled them off below white.
TEST_F(PhOutputCompositorRender, AnHdrCanvasKeepsItsHighlights) {
  const float light = 1000.0f / kPhReferenceWhiteNits;
  auto source = makeLinearSource(*_device, light);
  ASSERT_NE(source, nullptr);
  PhOutputFeed layer;
  layer.texture = source.get();
  const PhRgbF got = compositeCentre(*_device, layer, kPq);
  EXPECT_NEAR(got.g, 0.7518f, 0.003f);
  expectSignal(got, phLinearToSignal({light, light, light}, kPq), "1000 nits");
}

// An SDR output is as it was: the same layer and target, no HDR asked for,
// gives the SDR signal.
TEST_F(PhOutputCompositorRender, AnSdrOutputIsUnchanged) {
  auto source = makeSource(solidImage(16, 16, 128, 128, 128));
  ASSERT_NE(source, nullptr);
  PhOutputFeed layer;
  layer.texture = source.get();
  const PhRgbF got = compositeCentre(*_device, layer, {});
  EXPECT_NEAR(got.g, 128.0f / 255.0f, kTenBitTolerance);
}

// Two layers over each other on an HDR output give the light of both, as two
// projectors on one screen do: half and half is reference white. Added as
// signal instead, two PQ halves (0.51 each) would be past 1.0 -- white clipped.
TEST_F(PhOutputCompositorRender, OverlappingLayersAddAsLightOnHdr) {
  auto source = makeLinearSource(*_device, 0.5f);
  ASSERT_NE(source, nullptr);
  PhOutputFeed layer;
  layer.texture = source.get();
  for (const PhColorSpace &output : {kPq, kHlg}) {
    const PhRgbF got = compositeRow(*_device, {layer, layer}, output)[8];
    expectSignal(got, phLinearToSignal({1, 1, 1}, output),
                 output == kPq ? "PQ" : "HLG");
  }
}

// The soft edge on an HDR output: the two ramps meet at the light either
// projector gives alone, all along the overlap -- no bright or dark band.
TEST_F(PhOutputCompositorRender, PairedEdgeRampsMeetAtWhiteOnHdr) {
  auto source = makeSource(solidImage(64, 64, 255, 255, 255));
  ASSERT_NE(source, nullptr);
  PhOutputFeed left;
  left.texture = source.get();
  left.blend.widthL = 1.0f;
  PhOutputFeed right;
  right.texture = source.get();
  right.blend.widthR = 1.0f;
  const auto row = compositeRow(*_device, {left, right}, kPq, 64);
  const PhRgbF white = phLinearToSignal({1, 1, 1}, kPq);
  for (int x : {0, 8, 16, 32, 48, 56, 63})
    EXPECT_NEAR(row[x].g, white.g, kTenBitTolerance) << "seam at x=" << x;
}

// A key is how much covers, not light: it goes out as it is on an HDR output
// too, beside pictures that are encoded.
TEST_F(PhOutputCompositorRender, AKeyIsNotEncodedOnHdr) {
  auto source = makeSource(solidImage(16, 16, 255, 255, 255));
  ASSERT_NE(source, nullptr);
  PhOutputFeed key;
  key.texture = source.get();
  key.signal = PhOutputSignal::Key;
  const PhRgbF got = compositeCentre(*_device, key, kPq);
  expectSignal(got, {1, 1, 1}, "key");
}

// Different gammas on the two edges still sum to one -- the identity does not
// depend on the ramps being the same shape, which is what lets two projectors
// be calibrated independently.
TEST_F(PhOutputCompositorRender, PairedRampsSumWithMismatchedGamma) {
  auto source = makeSource(solidImage(64, 64, 255, 255, 255));
  ASSERT_NE(source, nullptr);

  PhOutputFeed left;
  left.texture = source.get();
  left.blend.widthL = 1.0f;
  left.blend.gammaL = 1.4f;

  PhOutputFeed right;
  right.texture = source.get();
  right.blend.widthR = 1.0f;
  right.blend.gammaR = 1.4f;

  auto pixels = composite({left, right}, 64, 64);
  ASSERT_EQ(pixels.size(), 64u * 64u * 4u);

  for (int x : {8, 32, 56})
    EXPECT_NEAR(channelAt(pixels, 64, x, 32, 1), 255, 3) << "seam at x=" << x;
}

// Light has steps between those of 8 bits. An output of those is as bright on
// the whole, whatever it carries of it, or a slow falloff would have bands.
TEST_F(PhOutputCompositorRender, ASlowFalloffOfLightHasNoBands) {
  const Lit lit = makeLight(*_device, [](int x, int) {
    const float along = static_cast<float>(x) / kLit;
    return std::pair(0.02f + 0.03f * along, 0.4f + 0.02f * along);
  });
  ASSERT_NE(lit.texture, nullptr);
  constexpr int kBlock = 16;
  std::vector<uint8_t> fill, key;
  for (const auto signal : {PhOutputSignal::Picture, PhOutputSignal::Fill,
                            PhOutputSignal::UnshapedFill, PhOutputSignal::Key})
    for (const bool isBlended : {false, true}) {
      SCOPED_TRACE(std::to_string(static_cast<int>(signal)) +
                   (isBlended ? " blended" : ""));
      PhOutputFeed layer;
      layer.texture = lit.texture.get();
      layer.signal = signal;
      if (isBlended)
        layer.blend.widthL = 1.0f;
      const auto pixels = composite({layer}, kLit, kLit);
      ASSERT_EQ(pixels.size(), size_t{4} * kLit * kLit);
      // The same in all the steps there are.
      auto fine = _device->newTexture();
      fine->setFormat(PhGpuTextureFormat::RGBA16F);
      fine->setSize(kLit, kLit);
      fine->setUsage(PhGpuTextureUsage::ColorTarget |
                     PhGpuTextureUsage::Sampler);
      ASSERT_TRUE(fine->create());
      PhOutputCompositor compositor;
      auto cb = _device->acquireCommandBuffer();
      ASSERT_TRUE(compositor.render(*cb, *fine, {layer}));
      std::vector<Eigen::half> halves(pixels.size());
      ASSERT_TRUE(fine->download(*cb, halves.data()));
      compositor.invalidate();
      double most = 0.0;
      for (int left = 0; left < kLit; left += kBlock) {
        double off = 0.0;
        for (int i = 0; i < kBlock * kBlock; ++i) {
          const size_t at =
              (size_t{kLit} * (64 + i / kBlock) + left + i % kBlock) * 4 + 1;
          off += pixels[at] - 255.0 * static_cast<float>(halves[at]);
        }
        most = std::max(most, std::abs(off) / (kBlock * kBlock));
      }
      EXPECT_LE(most, 0.12);
      // What has steps between has them as they are.
      EXPECT_EQ(halves[(size_t{kLit} * 64 + 100) * 4 + 1],
                halves[(size_t{kLit} * 65 + 100) * 4 + 1]);
      if (signal == PhOutputSignal::Fill)
        fill = pixels;
      if (signal == PhOutputSignal::Key) {
        key = pixels;
        for (size_t i = 1; i < key.size(); i += 4)
          ASSERT_LE(fill[i], key[i]) << "more light than its key lets through";
      }
    }
}

// A colour of 8 bits comes out of an HDR canvas as it was, in every pixel, and
// so does one that two projectors share.
TEST_F(PhOutputCompositorRender, AColourOf8BitsComesOutAsItWas) {
  constexpr int kTile = 16;
  const auto valueAt = [](int x, int y) {
    return y / kTile * (kLit / kTile) + x / kTile;
  };
  const Lit lit = makeLight(*_device, [&](int x, int y) {
    return std::pair(static_cast<float>(valueAt(x, y)) / 255.0f, 1.0f);
  });
  ASSERT_NE(lit.texture, nullptr);
  PhOutputFeed layer;
  layer.texture = lit.texture.get();
  PhOutputFeed left = layer, right = layer;
  left.blend.widthL = right.blend.widthR = 1.0f;
  for (const bool isShared : {false, true}) {
    SCOPED_TRACE(isShared);
    const auto pixels = isShared ? composite({left, right}, kLit, kLit)
                                 : composite({layer}, kLit, kLit);
    ASSERT_EQ(pixels.size(), size_t{4} * kLit * kLit);
    int others = 0, most = 0;
    for (int y = 0; y < kLit; ++y)
      for (int x = 0; x < kLit; ++x) {
        const int value = valueAt(x, y);
        if (value > 220) // toned down (toneMapToSdr)
          continue;
        const int off = std::abs(channelAt(pixels, kLit, x, y, 1) - value);
        others += off > 0;
        most = std::max(most, off);
      }
    EXPECT_LE(most, isShared ? 1 : 0);
    EXPECT_LE(others, isShared ? kLit * kLit / 20 : 0);
  }
}

// A canvas of 8 bits has values between its steps once it is drawn in another
// size, and what was dithered on it would have bands again.
TEST_F(PhOutputCompositorRender, ADitheredCanvasHasNoBandsAtHalfItsSize) {
  constexpr int kSize = 256, kBlock = 16;
  const auto signalAt = [](double x) { return 20.1 + 2.0 * x / kSize; };
  PhImage canvas(kSize * 2, kSize * 2, PhPixelFormat::RGBA8);
  for (int y = 0; y < kSize * 2; ++y)
    for (int x = 0; x < kSize * 2; ++x) {
      const double noise = std::fmod(
          52.9829189 * std::fmod(0.06711056 * x + 0.00583715 * y, 1.0), 1.0);
      auto *pixel = canvas.data() + (size_t{kSize} * 2 * y + x) * 4;
      std::fill_n(pixel, 3,
                  static_cast<uint8_t>(signalAt((x + 0.5) / 2.0) + noise));
      pixel[3] = 255;
    }
  auto source = makeSource(canvas);
  ASSERT_NE(source, nullptr);
  PhOutputFeed layer;
  layer.texture = source.get();
  const auto pixels = composite({layer}, kSize, kSize);
  ASSERT_EQ(pixels.size(), size_t{4} * kSize * kSize);
  for (int left = 0; left < kSize; left += kBlock) {
    double off = 0.0;
    for (int y = 64; y < 64 + kBlock; ++y)
      for (int x = left; x < left + kBlock; ++x)
        off += channelAt(pixels, kSize, x, y, 1) - signalAt(x + 0.5);
    EXPECT_NEAR(off / (kBlock * kBlock), 0.0, 0.15) << left;
  }
}

// In its own size it goes out as it is, to the bit, however rough it is.
TEST_F(PhOutputCompositorRender, ACanvasOf8BitsGoesOutToTheBit) {
  constexpr int kSize = 256;
  PhImage canvas(kSize, kSize, PhPixelFormat::RGBA8);
  uint32_t random = 1;
  for (int i = 0; i < kSize * kSize * 4; ++i) {
    random = random * 1664525u + 1013904223u;
    canvas.data()[i] = static_cast<uint8_t>(random >> 24);
  }
  auto source = makeSource(canvas);
  ASSERT_NE(source, nullptr);
  PhOutputFeed layer;
  layer.texture = source.get();
  layer.signal = PhOutputSignal::Fill;
  const auto fill = composite({layer}, kSize, kSize);
  layer.signal = PhOutputSignal::Key;
  const auto key = composite({layer}, kSize, kSize);
  ASSERT_EQ(fill.size(), size_t{4} * kSize * kSize);
  ASSERT_EQ(key.size(), fill.size());
  int others = 0;
  for (size_t i = 0; i < fill.size(); i += 4) {
    for (size_t channel = 0; channel < 3; ++channel)
      others += fill[i + channel] != canvas.data()[i + channel];
    others += key[i] != canvas.data()[i + 3];
  }
  EXPECT_EQ(others, 0);
}
