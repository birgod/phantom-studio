#include "core/PhImageOps.hpp"

#include "core/PhBlockCompression.hpp"
#include "core/PhYuvConversion.hpp"

#include <algorithm>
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

inline float unitOf(uint8_t value) {
  return static_cast<float>(value) / 255.0f;
}
inline uint8_t byteOf(float value) {
  return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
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

template <PhImageOps::BlendMode Mode>
float blendChannel(float base, float over) {
  if constexpr (Mode == PhImageOps::BlendMode::Add)
    return std::min(1.0f, base + over);
  else if constexpr (Mode == PhImageOps::BlendMode::Multiply)
    return base * over;
  else if constexpr (Mode == PhImageOps::BlendMode::Screen)
    return 1.0f - (1.0f - base) * (1.0f - over);
  else
    return over;
}

// `over` onto the RGBA8 rows of `dst` (which hold base already), where the two
// overlap: the mode chosen once, not once a channel.
template <PhImageOps::BlendMode Mode>
void blendRows(uint8_t *dst, int dstW, const uint8_t *over, int overW,
               int width, int height, float opacity) {
  for (int y = 0; y < height; ++y) {
    uint8_t *d = dst + static_cast<size_t>(y) * dstW * 4;
    const uint8_t *o = over + static_cast<size_t>(y) * overW * 4;
    for (int x = 0; x < width; ++x, d += 4, o += 4) {
      const float a = unitOf(o[3]) * opacity;
      for (int c = 0; c < 3; ++c) {
        const float bc = unitOf(d[c]);
        d[c] =
            byteOf(blendChannel<Mode>(bc, unitOf(o[c])) * a + bc * (1.0f - a));
      }
      d[3] = byteOf(a + unitOf(d[3]) * (1.0f - a));
    }
  }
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

std::shared_ptr<PhImage> convert(const PhImage &src, PhPixelFormat target) {
  // Formats meant for the GPU (decoder output) are expanded to RGBA8 first,
  // the same way the GPU would read them.
  if (src.isValid() &&
      (phIsBlockCompressed(src.format()) || phIsYuvFormat(src.format()))) {
    auto rgba = std::make_shared<PhImage>();
    const bool expanded = phIsYuvFormat(src.format())
                              ? phConvertYuvImage(src, *rgba)
                              : phDecompressBlockImage(src, *rgba);
    if (!expanded)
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

  opacity = std::clamp(opacity, 0.0f, 1.0f);
  const int width = std::min(w, o.width());
  const int height = std::min(h, o.height());
  auto run = [&](auto rows) {
    rows(dst->data(), w, o.data(), o.width(), width, height, opacity);
  };
  switch (mode) {
  case BlendMode::Add:
    run(blendRows<BlendMode::Add>);
    break;
  case BlendMode::Multiply:
    run(blendRows<BlendMode::Multiply>);
    break;
  case BlendMode::Screen:
    run(blendRows<BlendMode::Screen>);
    break;
  case BlendMode::Normal:
  default:
    run(blendRows<BlendMode::Normal>);
    break;
  }
  return dst;
}

} // namespace PhImageOps
