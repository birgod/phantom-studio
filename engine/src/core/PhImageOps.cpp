#include "core/PhImageOps.hpp"

#include "core/PhBlockCompression.hpp"
#include "core/PhColorSpace.hpp"
#include "core/PhLightCurve.hpp"
#include "core/PhYuvConversion.hpp"
#include "math/PhHalf.hpp"
#include "simd/PhSimdBlend.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <type_traits>
#include <vector>

namespace {

bool is8bit(PhPixelFormat fmt) {
  return phBytesPerChannel(fmt) == 1 && phChannelCount(fmt) >= 1;
}

// Where an 8-bit format keeps red, green, blue and alpha (-1: none); grey
// formats keep one channel.
struct Layout {
  int channels, r, g, b, a;
  bool grey;
};

constexpr Layout layoutOf(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::R8:
    return {1, 0, 0, 0, -1, true};
  case PhPixelFormat::RGB8:
    return {3, 0, 1, 2, -1, false};
  case PhPixelFormat::RGBA8:
    return {4, 0, 1, 2, 3, false};
  case PhPixelFormat::BGR8:
    return {3, 2, 1, 0, -1, false};
  case PhPixelFormat::BGRA8:
    return {4, 2, 1, 0, 3, false};
  default:
    return {0, -1, -1, -1, -1, false};
  }
}

// Every pixel from one 8-bit format to another, the formats known while
// compiling rather than asked of each pixel (a 720p frame took 24 ms so).
template <PhPixelFormat From, PhPixelFormat To>
void convertPixels(const uint8_t *src, uint8_t *dst, size_t count) {
  constexpr Layout s = layoutOf(From), d = layoutOf(To);
  for (size_t i = 0; i < count; ++i, src += s.channels, dst += d.channels) {
    uint8_t r, g, b;
    if constexpr (s.grey) {
      r = g = b = src[0];
    } else {
      r = src[s.r];
      g = src[s.g];
      b = src[s.b];
    }
    if constexpr (d.grey) {
      dst[0] = static_cast<uint8_t>((r * 299 + g * 587 + b * 114) / 1000);
    } else {
      dst[d.r] = r;
      dst[d.g] = g;
      dst[d.b] = b;
      if constexpr (d.a >= 0) {
        if constexpr (s.a >= 0)
          dst[d.a] = src[s.a];
        else
          dst[d.a] = 255;
      }
    }
  }
}

// Calls `fn` with the format as a compile-time constant; false for one that
// is not 8-bit RGB or grey.
template <typename Fn> bool withFormat(PhPixelFormat format, Fn &&fn) {
  switch (format) {
  case PhPixelFormat::R8:
    fn(std::integral_constant<PhPixelFormat, PhPixelFormat::R8>{});
    return true;
  case PhPixelFormat::RGB8:
    fn(std::integral_constant<PhPixelFormat, PhPixelFormat::RGB8>{});
    return true;
  case PhPixelFormat::RGBA8:
    fn(std::integral_constant<PhPixelFormat, PhPixelFormat::RGBA8>{});
    return true;
  case PhPixelFormat::BGR8:
    fn(std::integral_constant<PhPixelFormat, PhPixelFormat::BGR8>{});
    return true;
  case PhPixelFormat::BGRA8:
    fn(std::integral_constant<PhPixelFormat, PhPixelFormat::BGRA8>{});
    return true;
  default:
    return false;
  }
}

// What std::lround gives for a value 0..256, without the library call that
// keeps a loop from being vectorised: the largest float below a half, added
// before truncating, is what GCC itself expands lround to (checked against
// lround for every float below 256).
inline uint8_t roundToByte(float value) {
  return static_cast<uint8_t>(value + 0x1.fffffep-2f);
}

// Bilinear rows of a BPP-byte format: each column's two source pixels and
// weight worked out once, not once a pixel and channel.
struct Column {
  size_t left, right;
  float weight;
};

template <int BPP>
void resizeBilinear(const uint8_t *src, int srcW, int srcH, uint8_t *dst,
                    int width, int height) {
  const float scaleX = srcW > 1 ? static_cast<float>(srcW - 1) / width : 0.0f;
  const float scaleY = srcH > 1 ? static_cast<float>(srcH - 1) / height : 0.0f;
  std::vector<Column> columns(width);
  for (int x = 0; x < width; ++x) {
    const float fx = (x + 0.5f) * scaleX;
    const int x0 = static_cast<int>(fx);
    const int x1 = std::min(srcW - 1, x0 + 1);
    columns[x] = {static_cast<size_t>(x0) * BPP, static_cast<size_t>(x1) * BPP,
                  fx - x0};
  }
  const size_t rowBytes = static_cast<size_t>(srcW) * BPP;
  for (int y = 0; y < height; ++y) {
    const float fy = (y + 0.5f) * scaleY;
    const int y0 = static_cast<int>(fy);
    const int y1 = std::min(srcH - 1, y0 + 1);
    const float wy = fy - y0;
    const uint8_t *top = src + y0 * rowBytes;
    const uint8_t *bottom = src + y1 * rowBytes;
    uint8_t *out = dst + static_cast<size_t>(y) * width * BPP;
    for (int x = 0; x < width; ++x, out += BPP) {
      const Column &column = columns[x];
      for (int c = 0; c < BPP; ++c) {
        const float p00 = top[column.left + c];
        const float p10 = top[column.right + c];
        const float p01 = bottom[column.left + c];
        const float p11 = bottom[column.right + c];
        const float upper = p00 + (p10 - p00) * column.weight;
        const float lower = p01 + (p11 - p01) * column.weight;
        out[c] = roundToByte(upper + (lower - upper) * wy);
      }
    }
  }
}

template <int BPP>
void resizeNearest(const uint8_t *src, int srcW, int srcH, uint8_t *dst,
                   int width, int height) {
  std::vector<size_t> columns(width);
  for (int x = 0; x < width; ++x)
    columns[x] =
        static_cast<size_t>(std::min(srcW - 1, x * srcW / width)) * BPP;
  for (int y = 0; y < height; ++y) {
    const int sy = std::min(srcH - 1, y * srcH / height);
    const uint8_t *row = src + static_cast<size_t>(sy) * srcW * BPP;
    uint8_t *out = dst + static_cast<size_t>(y) * width * BPP;
    for (int x = 0; x < width; ++x, out += BPP)
      std::memcpy(out, row + columns[x], BPP);
  }
}

// Calls `fn` with the bytes a pixel as a compile-time constant (1 to 16, every
// format's); false for anything else.
template <typename Fn> bool withPixelBytes(int bytes, Fn &&fn) {
  switch (bytes) {
  case 1:
    fn(std::integral_constant<int, 1>{});
    return true;
  case 2:
    fn(std::integral_constant<int, 2>{});
    return true;
  case 3:
    fn(std::integral_constant<int, 3>{});
    return true;
  case 4:
    fn(std::integral_constant<int, 4>{});
    return true;
  case 6:
    fn(std::integral_constant<int, 6>{});
    return true;
  case 8:
    fn(std::integral_constant<int, 8>{});
    return true;
  case 12:
    fn(std::integral_constant<int, 12>{});
    return true;
  case 16:
    fn(std::integral_constant<int, 16>{});
    return true;
  default:
    return false;
  }
}

// Linear light as the 8 bits an SDR display shows it for (phToneMapToSdr, then
// the 2.2 curve), looked up by the light's half, which is finer than the 8 bits
// everywhere: a large picture has no time for an exponential and three powers a
// pixel.
class LightToSdr {
public:
  LightToSdr() : _gains(kLargest + 1), _bytes(kWhite + 1) {
    for (size_t half = 1; half < _gains.size(); ++half) {
      const float peak = phHalfToFloat(static_cast<uint16_t>(half));
      _gains[half] = phToneMapToSdr({peak, peak, peak}).r / peak;
    }
    for (size_t half = 0; half < _bytes.size(); ++half)
      _bytes[half] = static_cast<uint8_t>(
          std::pow(phHalfToFloat(static_cast<uint16_t>(half)), 1.0f / 2.2f) *
              255.0f +
          0.5f);
  }

  void operator()(const PhRgbF &light, uint8_t *out) const {
    const float peak = std::max({light.r, light.g, light.b});
    // Up to the knee nothing is toned down.
    const float gain =
        peak > 0.75f ? _gains[std::min(phFloatToHalf(peak), kLargest)] : 1.0f;
    out[0] = byte(light.r * gain);
    out[1] = byte(light.g * gain);
    out[2] = byte(light.b * gain);
  }

private:
  static constexpr uint16_t kLargest = 0x7bff;
  static constexpr uint16_t kWhite = 0x3c00;

  uint8_t byte(float light) const {
    if (!(light > 0.0f))
      return 0;
    return light >= 1.0f ? 255 : _bytes[phFloatToHalf(light)];
  }

  std::vector<float> _gains; // by the brightest channel
  std::vector<uint8_t> _bytes;
};

const LightToSdr &lightToSdr() {
  static const LightToSdr table;
  return table;
}

// An RGBA16F or RGBA32F picture as an SDR one.
bool floatToRgba8(const PhImage &src, PhImage &dst) {
  const LightToSdr &toSdr = lightToSdr();
  const bool halves = src.format() == PhPixelFormat::RGBA16F;
  const PhColorSpace space = src.colorSpace();
  const bool sdr = space == PhColorSpace{};
  const bool linear =
      space == PhColorSpace{PhColorPrimaries::BT709, PhColorTransfer::Linear};
  dst.resize(src.width(), src.height(), PhPixelFormat::RGBA8);
  if (!dst.isValid())
    return false;
  const auto unit = [](float v) {
    return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
  };
  const size_t count = static_cast<size_t>(src.width()) * src.height();
  const uint8_t *from = src.data();
  uint8_t *out = dst.data();
  for (size_t i = 0; i < count; ++i, out += 4) {
    float rgba[4];
    if (halves) {
      uint16_t raw[4];
      std::memcpy(raw, from + i * sizeof(raw), sizeof(raw));
      for (int c = 0; c < 4; ++c)
        rgba[c] = phHalfToFloat(raw[c]);
    } else {
      std::memcpy(rgba, from + i * sizeof(rgba), sizeof(rgba));
    }
    for (float &value : rgba)
      value = std::isfinite(value) ? value : 0.0f;
    if (sdr) {
      for (int c = 0; c < 3; ++c)
        out[c] = unit(rgba[c]);
    } else {
      const PhRgbF light{rgba[0], rgba[1], rgba[2]};
      toSdr(linear ? light : phSignalToLinear(light, space), out);
    }
    out[3] = unit(rgba[3]);
  }
  return true;
}

} // namespace

namespace PhImageOps {

std::shared_ptr<PhImage> resize(const PhImage &src, int width, int height,
                                ResizeFilter filter) {
  if (!src.isValid() || width <= 0 || height <= 0)
    return nullptr;

  const PhPixelFormat fmt = src.format();
  const int bpp = src.bytesPerPixel();
  const int srcW = src.width();
  const int srcH = src.height();
  auto dst = std::make_shared<PhImage>(width, height, fmt);
  if (!dst->isValid())
    return nullptr;

  const bool bilinear =
      filter == ResizeFilter::Bilinear && phBytesPerChannel(fmt) == 1;
  const bool resized = withPixelBytes(bpp, [&](auto bytes) {
    constexpr int BPP = decltype(bytes)::value;
    if (bilinear)
      resizeBilinear<BPP>(src.data(), srcW, srcH, dst->data(), width, height);
    else
      resizeNearest<BPP>(src.data(), srcW, srcH, dst->data(), width, height);
  });
  return resized ? dst : nullptr;
}

std::shared_ptr<PhImage> crop(const PhImage &src, int x, int y, int width,
                              int height) {
  if (!src.isValid() || width <= 0 || height <= 0)
    return nullptr;

  const PhPixelFormat fmt = src.format();
  const int bpp = src.bytesPerPixel();
  const int srcW = src.width();
  const int srcH = src.height();
  auto dst = std::make_shared<PhImage>(width, height, fmt);
  if (!dst->isValid())
    return nullptr;

  const uint8_t *sp = src.data();
  uint8_t *dp = dst->data();
  for (int row = 0; row < height; ++row) {
    const int sy = y + row;
    if (sy < 0 || sy >= srcH)
      continue;
    for (int col = 0; col < width; ++col) {
      const int sx = x + col;
      if (sx < 0 || sx >= srcW)
        continue;
      std::memcpy(dp + (static_cast<size_t>(row) * width + col) * bpp,
                  sp + (static_cast<size_t>(sy) * srcW + sx) * bpp, bpp);
    }
  }
  return dst;
}

bool lightCurveToSdr(PhImage &picture, const PhLightCurve &curve, int firstRow,
                     int lastRow) {
  if (!picture.isValid() || picture.format() != PhPixelFormat::RGBA8 ||
      curve.entries.size() < 2)
    return false;
  // What each of a channel's 256 values adds to the light: the matrix is
  // worked into them, and a pixel is three sums.
  const PhRgbF none = curve({});
  std::array<std::array<PhRgbF, 256>, 3> adds;
  for (size_t code = 0; code < 256; ++code) {
    const float value = static_cast<float>(code) / 255.0f;
    const std::array<PhRgbF, 3> signals = {
        PhRgbF{value, 0, 0}, PhRgbF{0, value, 0}, PhRgbF{0, 0, value}};
    for (size_t c = 0; c < 3; ++c) {
      const PhRgbF light = curve(signals[c]);
      adds[c][code] = {light.r - none.r, light.g - none.g, light.b - none.b};
    }
  }
  const LightToSdr &toSdr = lightToSdr();
  firstRow = std::max(firstRow, 0);
  lastRow = std::min(lastRow, picture.height());
  if (firstRow >= lastRow)
    return true;
  const size_t width = static_cast<size_t>(picture.width());
  const size_t count = width * (lastRow - firstRow);
  uint8_t *p = picture.data() + width * firstRow * 4;
  for (size_t i = 0; i < count; ++i, p += 4) {
    const PhRgbF &r = adds[0][p[0]], &g = adds[1][p[1]], &b = adds[2][p[2]];
    toSdr({none.r + r.r + g.r + b.r, none.g + r.g + g.g + b.g,
           none.b + r.b + g.b + b.b},
          p);
  }
  return true;
}

std::shared_ptr<PhImage> convert(const PhImage &src, PhPixelFormat target) {
  if (src.isValid() && src.lightCurve() && !phIsYuvFormat(src.format())) {
    // Its signal first, as if it had none.
    const auto curve = src.lightCurve();
    const auto rgba =
        convert(*PhImage::reread({std::shared_ptr<void>(), &src}, {}, nullptr),
                PhPixelFormat::RGBA8);
    if (!rgba || !lightCurveToSdr(*rgba, *curve))
      return nullptr;
    return target == PhPixelFormat::RGBA8 ? rgba : convert(*rgba, target);
  }

  // Formats meant for the GPU (decoder output) are expanded first, to RGBA8 or
  // to light, the same way the GPU would read them.
  if (src.isValid() &&
      (phIsBlockCompressed(src.format()) || phIsYuvFormat(src.format()))) {
    auto rgba = std::make_shared<PhImage>();
    const bool expanded = phIsYuvFormat(src.format())
                              ? phConvertYuvImage(src, *rgba)
                              : phDecompressBlockImage(src, *rgba);
    if (!expanded)
      return nullptr;
    return target == rgba->format() ? rgba : convert(*rgba, target);
  }

  if (src.isValid() && (src.format() == PhPixelFormat::RGBA16F ||
                        src.format() == PhPixelFormat::RGBA32F)) {
    auto rgba = std::make_shared<PhImage>();
    if (!floatToRgba8(src, *rgba))
      return nullptr;
    return target == PhPixelFormat::RGBA8 ? rgba : convert(*rgba, target);
  }

  if (!src.isValid() || !is8bit(src.format()) || !is8bit(target))
    return nullptr;
  // RG8 has no meaningful RGBA mapping here.
  if (src.format() == PhPixelFormat::RG8 || target == PhPixelFormat::RG8)
    return nullptr;

  const int w = src.width();
  const int h = src.height();
  auto dst = std::make_shared<PhImage>(w, h, target);
  if (!dst->isValid())
    return nullptr;

  const size_t count = static_cast<size_t>(w) * h;
  bool converted = false;
  withFormat(src.format(), [&](auto from) {
    withFormat(target, [&](auto to) {
      convertPixels<decltype(from)::value, decltype(to)::value>(
          src.data(), dst->data(), count);
      converted = true;
    });
  });
  return converted ? dst : nullptr;
}

std::shared_ptr<PhImage> blend(const PhImage &base, const PhImage &over,
                               BlendMode mode, float opacity) {
  if (!base.isValid() || !over.isValid())
    return nullptr;

  auto baseRgba = base.format() == PhPixelFormat::RGBA8
                      ? nullptr
                      : convert(base, PhPixelFormat::RGBA8);
  auto overRgba = over.format() == PhPixelFormat::RGBA8
                      ? nullptr
                      : convert(over, PhPixelFormat::RGBA8);
  const PhImage &b = baseRgba ? *baseRgba : base;
  const PhImage &o = overRgba ? *overRgba : over;
  if (b.format() != PhPixelFormat::RGBA8 || o.format() != PhPixelFormat::RGBA8)
    return nullptr;

  const int w = b.width();
  const int h = b.height();
  auto dst = std::make_shared<PhImage>(w, h, PhPixelFormat::RGBA8);
  if (!dst->isValid())
    return nullptr;
  std::memcpy(dst->data(), b.data(), b.totalBytes());

  static_assert(static_cast<int>(BlendMode::Normal) ==
                    static_cast<int>(PhSimdBlendMode::Normal) &&
                static_cast<int>(BlendMode::Add) ==
                    static_cast<int>(PhSimdBlendMode::Add) &&
                static_cast<int>(BlendMode::Multiply) ==
                    static_cast<int>(PhSimdBlendMode::Multiply) &&
                static_cast<int>(BlendMode::Screen) ==
                    static_cast<int>(PhSimdBlendMode::Screen));
  opacity = std::clamp(opacity, 0.0f, 1.0f);
  const int width = std::min(w, o.width());
  const int height = std::min(h, o.height());
  for (int y = 0; y < height; ++y)
    phSimdBlendRgba8(dst->data() + static_cast<size_t>(y) * w * 4,
                     o.data() + static_cast<size_t>(y) * o.width() * 4,
                     static_cast<size_t>(width),
                     static_cast<PhSimdBlendMode>(mode), opacity);
  return dst;
}

void unpremultiply(PhImage &picture) {
  if (picture.format() != PhPixelFormat::RGBA8 || !picture.isValid())
    return;
  uint8_t *texel = picture.data();
  for (size_t i = 0; i < picture.totalBytes(); i += 4, texel += 4)
    if (const int alpha = texel[3]; alpha > 0 && alpha < 255)
      for (int c = 0; c < 3; ++c)
        texel[c] = static_cast<uint8_t>(
            std::min(255, (texel[c] * 255 + alpha / 2) / alpha));
}

} // namespace PhImageOps
