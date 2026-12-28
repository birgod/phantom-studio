#include "core/PhImage.hpp"

#include "core/PhByteArray.hpp"
#include "math/PhHalf.hpp"
#include "reflection/PhReflection.hpp"

#include <cstring>
#include <utility>

int phChannelCount(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::R8:
  case PhPixelFormat::R16:
  case PhPixelFormat::R16F:
  case PhPixelFormat::R32F:
    return 1;
  case PhPixelFormat::RG8:
  case PhPixelFormat::RG16:
  case PhPixelFormat::RG32F:
    return 2;
  case PhPixelFormat::RGB8:
  case PhPixelFormat::BGR8:
    return 3;
  case PhPixelFormat::RGBA8:
  case PhPixelFormat::BGRA8:
  case PhPixelFormat::RGBA16F:
  case PhPixelFormat::RGBA32F:
    return 4;
  default:
    return 0;
  }
}

int phBytesPerChannel(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::R16:
  case PhPixelFormat::RG16:
  case PhPixelFormat::R16F:
  case PhPixelFormat::RGBA16F:
    return 2;
  case PhPixelFormat::R32F:
  case PhPixelFormat::RG32F:
  case PhPixelFormat::RGBA32F:
    return 4;
  case PhPixelFormat::Unknown:
    return 0;
  default:
    return 1;
  }
}

int phBytesPerPixel(PhPixelFormat format) {
  return phChannelCount(format) * phBytesPerChannel(format);
}

bool phIsFloatFormat(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::R16F:
  case PhPixelFormat::RGBA16F:
  case PhPixelFormat::R32F:
  case PhPixelFormat::RG32F:
  case PhPixelFormat::RGBA32F:
    return true;
  default:
    return false; // R16 and RG16 are 16-bit, but unorm
  }
}

bool phHasAlpha(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::RGBA8:
  case PhPixelFormat::BGRA8:
  case PhPixelFormat::RGBA16F:
  case PhPixelFormat::RGBA32F:
  case PhPixelFormat::BC3_RGBA:
  case PhPixelFormat::BC3_YCoCg_BC4_A:
  case PhPixelFormat::BC7_RGBA:
    return true;
  default:
    return false;
  }
}

bool phIsBlockCompressed(PhPixelFormat format) {
  return phBlockBytes(format) > 0;
}

int phBlockBytes(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::BC1_RGB:
  case PhPixelFormat::BC4_R:
    return 8;
  case PhPixelFormat::BC3_RGBA:
  case PhPixelFormat::BC3_YCoCg:
  case PhPixelFormat::BC5_RG:
  case PhPixelFormat::BC6H_RGB:
  case PhPixelFormat::BC7_RGBA:
    return 16;
  case PhPixelFormat::BC3_YCoCg_BC4_A:
    // Both planes' share of one 4x4 block. Only the total is meaningful here;
    // the planes are laid out one after the other, not interleaved.
    return 16 + 8;
  default:
    return 0;
  }
}

bool phIsYuvFormat(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::NV12:
  case PhPixelFormat::UYVY:
  case PhPixelFormat::P010:
  case PhPixelFormat::V210:
    return true;
  default:
    return false;
  }
}

namespace {

// Luma, then chroma at half size each way.
bool isSemiPlanar420(PhPixelFormat format) {
  return format == PhPixelFormat::NV12 || format == PhPixelFormat::P010;
}

} // namespace

int phImagePlaneCount(PhPixelFormat format) {
  return format == PhPixelFormat::BC3_YCoCg_BC4_A || isSemiPlanar420(format)
             ? 2
             : 1;
}

PhPixelFormat phImagePlaneFormat(PhPixelFormat format, int plane) {
  if (format == PhPixelFormat::BC3_YCoCg_BC4_A)
    return plane == 0 ? PhPixelFormat::BC3_YCoCg : PhPixelFormat::BC4_R;
  if (format == PhPixelFormat::NV12)
    return plane == 0 ? PhPixelFormat::R8 : PhPixelFormat::RG8;
  if (format == PhPixelFormat::P010)
    return plane == 0 ? PhPixelFormat::R16 : PhPixelFormat::RG16;
  if (format == PhPixelFormat::UYVY) // Cb Y0 Cr Y1 as R G B A
    return plane == 0 ? PhPixelFormat::RGBA8 : PhPixelFormat::Unknown;
  // V210's groups have no pixel format of their own: 16 bytes of four
  // unsigned words, which only the GPU texture (two RGBA16 texels) names.
  if (format == PhPixelFormat::V210)
    return PhPixelFormat::Unknown;
  return plane == 0 ? format : PhPixelFormat::Unknown;
}

int phImagePlaneWidth(int width, PhPixelFormat format, int plane) {
  if ((isSemiPlanar420(format) && plane == 1) || format == PhPixelFormat::UYVY)
    return (width + 1) / 2;
  if (format == PhPixelFormat::V210) // a group of six is two 8-byte texels
    return (width + 5) / 6 * 2;
  return width;
}

int phImagePlaneHeight(int height, PhPixelFormat format, int plane) {
  return isSemiPlanar420(format) && plane == 1 ? (height + 1) / 2 : height;
}

size_t phImagePlaneOffset(int width, int height, PhPixelFormat format,
                          int plane) {
  size_t offset = 0;
  for (int i = 0; i < plane; ++i)
    offset += phImageByteSize(phImagePlaneWidth(width, format, i),
                              phImagePlaneHeight(height, format, i),
                              phImagePlaneFormat(format, i));
  return offset;
}

size_t phImageRowBytes(int width, PhPixelFormat format) {
  if (width <= 0)
    return 0;
  if (const int blockBytes = phBlockBytes(format))
    return static_cast<size_t>((width + 3) / 4) * blockBytes;
  if (format == PhPixelFormat::UYVY) // two pixels share four bytes
    return static_cast<size_t>((width + 1) / 2) * 4;
  if (format == PhPixelFormat::V210) // six share sixteen
    return static_cast<size_t>((width + 5) / 6) * 16;
  return static_cast<size_t>(width) * phBytesPerPixel(format);
}

size_t phImageByteSize(int width, int height, PhPixelFormat format) {
  if (width <= 0 || height <= 0)
    return 0;

  if (phImagePlaneCount(format) > 1)
    return phImagePlaneOffset(width, height, format, phImagePlaneCount(format));

  const size_t rows = phIsBlockCompressed(format)
                          ? static_cast<size_t>((height + 3) / 4)
                          : static_cast<size_t>(height);
  return phImageRowBytes(width, format) * rows;
}

struct PhImage::Impl {
  PhByteArray pixelData;
  int width = 0;
  int height = 0;
  Format format = Format::Unknown;
  PhYuvEncoding yuv;
  PhColorSpace color;
  std::shared_ptr<const PhLightCurve> curve;
  std::vector<std::shared_ptr<const PhImage>> mipmaps;
  // Whose pixels these are, when not its own (reread).
  std::shared_ptr<const PhImage> lender;
};

PhImage::PhImage() : _impl(std::make_unique<Impl>()) {}

PhImage::PhImage(int width, int height, Format format)
    : _impl(std::make_unique<Impl>()) {
  if (width <= 0 || height <= 0 || format == Format::Unknown) {
    return;
  }

  _impl->width = width;
  _impl->height = height;
  _impl->format = format;

  _impl->pixelData.resize(phImageByteSize(width, height, format));
  _impl->pixelData.fill(0);
}

PhImage::PhImage(PhByteArray &&pixels, int width, int height, Format format)
    : _impl(std::make_unique<Impl>()) {
  const size_t size = phImageByteSize(width, height, format);
  if (size == 0 || pixels.size() < size)
    return;

  _impl->width = width;
  _impl->height = height;
  _impl->format = format;
  _impl->pixelData = std::move(pixels);
}

PhImage::~PhImage() = default;
PhImage::PhImage(PhImage &&) noexcept = default;
PhImage &PhImage::operator=(PhImage &&) noexcept = default;

int PhImage::width() const { return _impl->width; }
int PhImage::height() const { return _impl->height; }
PhImage::Format PhImage::format() const { return _impl->format; }
int PhImage::channels() const { return phChannelCount(_impl->format); }
int PhImage::bytesPerPixel() const { return phBytesPerPixel(_impl->format); }

size_t PhImage::totalBytes() const {
  return phImageByteSize(_impl->width, _impl->height, _impl->format);
}

uint8_t *PhImage::data() {
  return const_cast<uint8_t *>(std::as_const(*this).data());
}
const uint8_t *PhImage::data() const {
  return _impl->lender ? _impl->lender->data() : _impl->pixelData.data();
}

bool PhImage::isValid() const {
  return _impl->width > 0 && _impl->height > 0 &&
         _impl->format != Format::Unknown &&
         (_impl->lender || !_impl->pixelData.empty());
}

PhYuvEncoding PhImage::yuvEncoding() const { return _impl->yuv; }

void PhImage::setYuvEncoding(const PhYuvEncoding &encoding) {
  _impl->yuv = encoding;
}

PhColorSpace PhImage::colorSpace() const { return _impl->color; }

void PhImage::setColorSpace(const PhColorSpace &space) { _impl->color = space; }

const std::shared_ptr<const PhLightCurve> &PhImage::lightCurve() const {
  return _impl->curve;
}

void PhImage::setLightCurve(std::shared_ptr<const PhLightCurve> curve) {
  _impl->curve = std::move(curve);
}

const std::vector<std::shared_ptr<const PhImage>> &PhImage::mipmaps() const {
  return _impl->mipmaps;
}

void PhImage::setMipmaps(std::vector<std::shared_ptr<const PhImage>> mipmaps) {
  _impl->mipmaps = std::move(mipmaps);
}

std::shared_ptr<const PhImage>
PhImage::reread(std::shared_ptr<const PhImage> image,
                const PhYuvEncoding &encoding,
                std::shared_ptr<const PhLightCurve> curve) {
  if (!image || !image->isValid())
    return image;
  auto same = std::make_shared<PhImage>();
  same->_impl->width = image->width();
  same->_impl->height = image->height();
  same->_impl->format = image->format();
  same->_impl->yuv = encoding;
  // A curve is in place of a colour space.
  if (!curve)
    same->_impl->color = image->colorSpace();
  same->_impl->curve = std::move(curve);
  same->_impl->lender = std::move(image);
  return same;
}

std::shared_ptr<const PhImage>
PhImage::withMipmaps(std::shared_ptr<const PhImage> image,
                     std::vector<std::shared_ptr<const PhImage>> mipmaps) {
  if (!image || !image->isValid())
    return image;
  auto same = std::make_shared<PhImage>();
  same->_impl->width = image->width();
  same->_impl->height = image->height();
  same->_impl->format = image->format();
  same->_impl->yuv = image->yuvEncoding();
  same->_impl->color = image->colorSpace();
  same->_impl->curve = image->lightCurve();
  same->_impl->mipmaps = std::move(mipmaps);
  same->_impl->lender = std::move(image);
  return same;
}

void PhImage::resize(int width, int height, Format format) {
  if (width <= 0 || height <= 0 || format == Format::Unknown) {
    clear();
    return;
  }

  if (width == _impl->width && height == _impl->height &&
      format == _impl->format) {
    return;
  }

  _impl->lender.reset();
  _impl->mipmaps.clear();
  _impl->width = width;
  _impl->height = height;
  _impl->format = format;

  _impl->pixelData.resize(phImageByteSize(width, height, format));
  _impl->pixelData.fill(0);
}

void PhImage::fill(const PhColor &color) {
  if (!isValid()) {
    return;
  }

  switch (_impl->format) {
  case Format::R8: {
    uint8_t gray = PhColor::floatToByte(color.r);
    _impl->pixelData.fill(gray);
    break;
  }
  case Format::RGB8:
    fill(PhColor::floatToByte(color.r), PhColor::floatToByte(color.g),
         PhColor::floatToByte(color.b));
    break;
  case Format::RGBA8:
    fill(PhColor::floatToByte(color.r), PhColor::floatToByte(color.g),
         PhColor::floatToByte(color.b), PhColor::floatToByte(color.a));
    break;
  default:
    break;
  }
}

void PhImage::fill(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  if (!isValid()) {
    return;
  }

  uint8_t *ptr = data();
  size_t pixelCount = _impl->width * _impl->height;

  switch (_impl->format) {
  case Format::R8:
    _impl->pixelData.fill(r);
    break;
  case Format::RGB8:
    for (size_t i = 0; i < pixelCount; ++i) {
      ptr[i * 3 + 0] = r;
      ptr[i * 3 + 1] = g;
      ptr[i * 3 + 2] = b;
    }
    break;
  case Format::RGBA8:
    for (size_t i = 0; i < pixelCount; ++i) {
      ptr[i * 4 + 0] = r;
      ptr[i * 4 + 1] = g;
      ptr[i * 4 + 2] = b;
      ptr[i * 4 + 3] = a;
    }
    break;
  default:
    break;
  }
}

PhColor PhImage::getPixel(int x, int y) const {
  if (!isValid() || x < 0 || x >= _impl->width || y < 0 || y >= _impl->height) {
    return PhColor::Transparent;
  }

  const uint8_t *ptr = data();
  size_t index = (y * _impl->width + x) * bytesPerPixel();

  switch (_impl->format) {
  case Format::R8: {
    float gray = PhColor::byteToFloat(ptr[index]);
    return PhColor(gray, gray, gray, 1.0f);
  }
  case Format::RGB8:
    return PhColor(PhColor::byteToFloat(ptr[index]),
                   PhColor::byteToFloat(ptr[index + 1]),
                   PhColor::byteToFloat(ptr[index + 2]), 1.0f);
  case Format::RGBA8:
    return PhColor(PhColor::byteToFloat(ptr[index]),
                   PhColor::byteToFloat(ptr[index + 1]),
                   PhColor::byteToFloat(ptr[index + 2]),
                   PhColor::byteToFloat(ptr[index + 3]));
  case Format::BGR8:
    return PhColor(PhColor::byteToFloat(ptr[index + 2]),
                   PhColor::byteToFloat(ptr[index + 1]),
                   PhColor::byteToFloat(ptr[index]), 1.0f);
  case Format::BGRA8:
    return PhColor(PhColor::byteToFloat(ptr[index + 2]),
                   PhColor::byteToFloat(ptr[index + 1]),
                   PhColor::byteToFloat(ptr[index]),
                   PhColor::byteToFloat(ptr[index + 3]));
  case Format::RGBA16F: {
    uint16_t half[4];
    std::memcpy(half, ptr + index, sizeof(half));
    return PhColor(phHalfToFloat(half[0]), phHalfToFloat(half[1]),
                   phHalfToFloat(half[2]), phHalfToFloat(half[3]));
  }
  case Format::RGBA32F: {
    float value[4];
    std::memcpy(value, ptr + index, sizeof(value));
    return PhColor(value[0], value[1], value[2], value[3]);
  }
  default:
    return PhColor::Transparent;
  }
}

void PhImage::setPixel(int x, int y, const PhColor &color) {
  if (!isValid() || x < 0 || x >= _impl->width || y < 0 || y >= _impl->height) {
    return;
  }

  uint8_t *ptr = data();
  size_t index = (y * _impl->width + x) * bytesPerPixel();

  switch (_impl->format) {
  case Format::R8:
    ptr[index] = PhColor::floatToByte(color.r);
    break;
  case Format::RGB8:
    ptr[index] = PhColor::floatToByte(color.r);
    ptr[index + 1] = PhColor::floatToByte(color.g);
    ptr[index + 2] = PhColor::floatToByte(color.b);
    break;
  case Format::RGBA8:
    ptr[index] = PhColor::floatToByte(color.r);
    ptr[index + 1] = PhColor::floatToByte(color.g);
    ptr[index + 2] = PhColor::floatToByte(color.b);
    ptr[index + 3] = PhColor::floatToByte(color.a);
    break;
  case Format::BGR8:
    ptr[index] = PhColor::floatToByte(color.b);
    ptr[index + 1] = PhColor::floatToByte(color.g);
    ptr[index + 2] = PhColor::floatToByte(color.r);
    break;
  case Format::BGRA8:
    ptr[index] = PhColor::floatToByte(color.b);
    ptr[index + 1] = PhColor::floatToByte(color.g);
    ptr[index + 2] = PhColor::floatToByte(color.r);
    ptr[index + 3] = PhColor::floatToByte(color.a);
    break;
  case Format::RGBA16F: {
    const uint16_t half[4] = {phFloatToHalf(color.r), phFloatToHalf(color.g),
                              phFloatToHalf(color.b), phFloatToHalf(color.a)};
    std::memcpy(ptr + index, half, sizeof(half));
    break;
  }
  case Format::RGBA32F: {
    const float value[4] = {color.r, color.g, color.b, color.a};
    std::memcpy(ptr + index, value, sizeof(value));
    break;
  }
  default:
    break;
  }
}

std::shared_ptr<PhImage> PhImage::createSolid(int width, int height,
                                              const PhColor &color) {
  auto image = std::make_shared<PhImage>(width, height, Format::RGBA8);
  image->fill(color);
  return image;
}

void PhImage::clear() {
  _impl->lender.reset();
  _impl->mipmaps.clear();
  _impl->pixelData.clear();
  _impl->width = 0;
  _impl->height = 0;
  _impl->format = Format::Unknown;
}

PH_REGISTRATION {
  PhType<PhImage>("Image")
      .module("Core")
      .constructor<>()
      .constructor<int, int, PhImage::Format>()
      .beginEnum<PhImage::Format>("PixelFormat")
      .value("Unknown", PhPixelFormat::Unknown)
      .value("R8", PhPixelFormat::R8)
      .value("RG8", PhPixelFormat::RG8)
      .value("RGB8", PhPixelFormat::RGB8)
      .value("RGBA8", PhPixelFormat::RGBA8)
      .value("BGR8", PhPixelFormat::BGR8)
      .value("BGRA8", PhPixelFormat::BGRA8)
      .value("R16F", PhPixelFormat::R16F)
      .value("RGBA16F", PhPixelFormat::RGBA16F)
      .value("R32F", PhPixelFormat::R32F)
      .value("RG32F", PhPixelFormat::RG32F)
      .value("RGBA32F", PhPixelFormat::RGBA32F)
      .value("BC1_RGB", PhPixelFormat::BC1_RGB)
      .value("BC3_RGBA", PhPixelFormat::BC3_RGBA)
      .value("BC3_YCoCg", PhPixelFormat::BC3_YCoCg)
      .value("BC4_R", PhPixelFormat::BC4_R)
      .value("BC3_YCoCg_BC4_A", PhPixelFormat::BC3_YCoCg_BC4_A)
      .value("NV12", PhPixelFormat::NV12)
      .value("UYVY", PhPixelFormat::UYVY)
      .value("P010", PhPixelFormat::P010)
      .value("V210", PhPixelFormat::V210)
      .value("R16", PhPixelFormat::R16)
      .value("RG16", PhPixelFormat::RG16)
      .value("BC5_RG", PhPixelFormat::BC5_RG)
      .value("BC6H_RGB", PhPixelFormat::BC6H_RGB)
      .value("BC7_RGBA", PhPixelFormat::BC7_RGBA)
      .endEnum()
      .readOnlyProperty("width", &PhImage::width)
      .readOnlyProperty("height", &PhImage::height)
      .readOnlyProperty("format", &PhImage::format)
      .readOnlyProperty("channels", &PhImage::channels)
      .readOnlyProperty("bytesPerPixel", &PhImage::bytesPerPixel)
      .readOnlyProperty("totalBytes", &PhImage::totalBytes)
      .readOnlyProperty("valid", &PhImage::isValid)
      .method("resize", &PhImage::resize)
      .method<void(const PhColor &)>("fill", &PhImage::fill)
      .method<void(uint8_t, uint8_t, uint8_t, uint8_t)>("fill", &PhImage::fill)
      .method("getPixel", &PhImage::getPixel)
      .method("setPixel", &PhImage::setPixel)
      .method("clear", &PhImage::clear)
      .staticMethod("createSolid", &PhImage::createSolid);
}
