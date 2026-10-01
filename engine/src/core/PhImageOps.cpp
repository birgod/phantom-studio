#include "PhImageOps.hpp"
#include "PhBlockCompression.hpp"
#include "PhColor.hpp"
#include "PhYuvConversion.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

bool is8bit(PhPixelFormat fmt) {
  return phBytesPerChannel(fmt) == 1 && phChannelCount(fmt) >= 1;
}

// Read a pixel as RGBA bytes for the supported 8-bit formats.
bool readRGBA(const PhImage &img, int x, int y, uint8_t out[4]) {
  const int bpp = img.bytesPerPixel();
  const uint8_t *p =
      img.data() + (static_cast<size_t>(y) * img.width() + x) * bpp;
  switch (img.format()) {
  case PhPixelFormat::R8:
    out[0] = out[1] = out[2] = p[0];
    out[3] = 255;
    return true;
  case PhPixelFormat::RGB8:
    out[0] = p[0];
    out[1] = p[1];
    out[2] = p[2];
    out[3] = 255;
    return true;
  case PhPixelFormat::RGBA8:
    out[0] = p[0];
    out[1] = p[1];
    out[2] = p[2];
    out[3] = p[3];
    return true;
  case PhPixelFormat::BGR8:
    out[0] = p[2];
    out[1] = p[1];
    out[2] = p[0];
    out[3] = 255;
    return true;
  case PhPixelFormat::BGRA8:
    out[0] = p[2];
    out[1] = p[1];
    out[2] = p[0];
    out[3] = p[3];
    return true;
  default:
    return false;
  }
}

void writeRGBA(PhImage &img, int x, int y, const uint8_t rgba[4]) {
  const int bpp = img.bytesPerPixel();
  uint8_t *p = img.data() + (static_cast<size_t>(y) * img.width() + x) * bpp;
  switch (img.format()) {
  case PhPixelFormat::R8:
    p[0] = static_cast<uint8_t>(
        (rgba[0] * 299 + rgba[1] * 587 + rgba[2] * 114) / 1000);
    break;
  case PhPixelFormat::RGB8:
    p[0] = rgba[0];
    p[1] = rgba[1];
    p[2] = rgba[2];
    break;
  case PhPixelFormat::RGBA8:
    p[0] = rgba[0];
    p[1] = rgba[1];
    p[2] = rgba[2];
    p[3] = rgba[3];
    break;
  case PhPixelFormat::BGR8:
    p[0] = rgba[2];
    p[1] = rgba[1];
    p[2] = rgba[0];
    break;
  case PhPixelFormat::BGRA8:
    p[0] = rgba[2];
    p[1] = rgba[1];
    p[2] = rgba[0];
    p[3] = rgba[3];
    break;
  default:
    break;
  }
}

float applyBlend(PhImageOps::BlendMode mode, float base, float over) {
  switch (mode) {
  case PhImageOps::BlendMode::Add:
    return std::min(1.0f, base + over);
  case PhImageOps::BlendMode::Multiply:
    return base * over;
  case PhImageOps::BlendMode::Screen:
    return 1.0f - (1.0f - base) * (1.0f - over);
  case PhImageOps::BlendMode::Normal:
  default:
    return over;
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

  const uint8_t *sp = src.data();
  uint8_t *dp = dst->data();

  const bool bilinear =
      filter == ResizeFilter::Bilinear && phBytesPerChannel(fmt) == 1;

  if (!bilinear) {
    for (int y = 0; y < height; ++y) {
      const int sy = std::min(srcH - 1, y * srcH / height);
      for (int x = 0; x < width; ++x) {
        const int sx = std::min(srcW - 1, x * srcW / width);
        std::memcpy(dp + (static_cast<size_t>(y) * width + x) * bpp,
                    sp + (static_cast<size_t>(sy) * srcW + sx) * bpp, bpp);
      }
    }
    return dst;
  }

  const float scaleX = srcW > 1 ? static_cast<float>(srcW - 1) / (width) : 0.0f;
  const float scaleY =
      srcH > 1 ? static_cast<float>(srcH - 1) / (height) : 0.0f;
  for (int y = 0; y < height; ++y) {
    const float fy = (y + 0.5f) * scaleY;
    const int y0 = static_cast<int>(fy);
    const int y1 = std::min(srcH - 1, y0 + 1);
    const float wy = fy - y0;
    for (int x = 0; x < width; ++x) {
      const float fx = (x + 0.5f) * scaleX;
      const int x0 = static_cast<int>(fx);
      const int x1 = std::min(srcW - 1, x0 + 1);
      const float wx = fx - x0;
      uint8_t *out = dp + (static_cast<size_t>(y) * width + x) * bpp;
      for (int c = 0; c < bpp; ++c) {
        const float p00 = sp[(static_cast<size_t>(y0) * srcW + x0) * bpp + c];
        const float p10 = sp[(static_cast<size_t>(y0) * srcW + x1) * bpp + c];
        const float p01 = sp[(static_cast<size_t>(y1) * srcW + x0) * bpp + c];
        const float p11 = sp[(static_cast<size_t>(y1) * srcW + x1) * bpp + c];
        const float top = p00 + (p10 - p00) * wx;
        const float bot = p01 + (p11 - p01) * wx;
        out[c] = static_cast<uint8_t>(std::lround(top + (bot - top) * wy));
      }
    }
  }
  return dst;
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
  if (src.isValid() && (phIsBlockCompressed(src.format()) ||
                        phIsYuvFormat(src.format()))) {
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

  uint8_t rgba[4];
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      if (!readRGBA(src, x, y, rgba))
        return nullptr;
      writeRGBA(*dst, x, y, rgba);
    }
  return dst;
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
  const int ow = o.width();
  const int oh = o.height();
  uint8_t bp[4];
  uint8_t op[4];
  for (int y = 0; y < std::min(h, oh); ++y)
    for (int x = 0; x < std::min(w, ow); ++x) {
      readRGBA(b, x, y, bp);
      readRGBA(o, x, y, op);
      const float a = PhColor::byteToFloat(op[3]) * opacity;
      uint8_t out[4];
      for (int c = 0; c < 3; ++c) {
        const float bc = PhColor::byteToFloat(bp[c]);
        const float oc = PhColor::byteToFloat(op[c]);
        const float blended = applyBlend(mode, bc, oc);
        out[c] = PhColor::floatToByte(blended * a + bc * (1.0f - a));
      }
      const float ba = PhColor::byteToFloat(bp[3]);
      out[3] = PhColor::floatToByte(a + ba * (1.0f - a));
      writeRGBA(*dst, x, y, out);
    }
  return dst;
}

} // namespace PhImageOps
