#include "core/PhImage.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhByteArray.hpp"
#include "os/PhFile.hpp"
#include "reflection/PhReflection.hpp"

#include <cstring>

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

PhImage::PhImage(const char *filepath) : _impl(std::make_unique<Impl>()) {
  load(filepath);
}

PhImage::PhImage(const uint8_t *data, size_t size)
    : _impl(std::make_unique<Impl>()) {
  load(data, size);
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

uint8_t *PhImage::data() { return _impl->pixelData.data(); }
const uint8_t *PhImage::data() const { return _impl->pixelData.data(); }

bool PhImage::isValid() const {
  return _impl->width > 0 && _impl->height > 0 &&
         _impl->format != Format::Unknown && !_impl->pixelData.empty();
}

PhYuvEncoding PhImage::yuvEncoding() const { return _impl->yuv; }

void PhImage::setYuvEncoding(const PhYuvEncoding &encoding) {
  _impl->yuv = encoding;
}

PhColorSpace PhImage::colorSpace() const { return _impl->color; }

void PhImage::setColorSpace(const PhColorSpace &space) {
  _impl->color = space;
}

namespace {

std::string extractExtension(const char *filepath) {
  if (!filepath) {
    return {};
  }
  const char *dot = strrchr(filepath, '.');
  if (!dot) {
    return {};
  }
  std::string ext = dot + 1;
  for (char &c : ext) {
    c = static_cast<char>(tolower(c));
  }
  return ext;
}

} // namespace

bool PhImage::load(const char *filepath, const PhImageDecodeParams &params) {
  if (!filepath) {
    return false;
  }

  PhFile file(filepath);
  if (!file.open(PhFile::ReadOnly))
    return false;

  auto bytes = file.readAllBytes();
  if (bytes.empty())
    return false;
  PhByteArray fileData(bytes.data(), bytes.size());
  const size_t fileSize = fileData.size();

  const std::string ext = extractExtension(filepath);
  constexpr size_t headerBytes = 16;
  const char *extArg = ext.empty() ? nullptr : ext.c_str();
  auto *codec = PhImageCodecs().findIf([&](const PhImageCodecInterface &c) {
    return c.canDecode(fileData.data(), std::min(fileSize, headerBytes),
                       extArg);
  });
  if (!codec)
    return false;

  PhImageDecodeResult result;
  if (!codec->decode(fileData.data(), fileSize, result, params)) {
    return false;
  }

  return applyResult(std::move(result));
}

bool PhImage::load(const uint8_t *data, size_t size,
                   const PhImageDecodeParams &params) {
  if (!data || size == 0) {
    return false;
  }

  constexpr size_t headerBytes = 16;
  auto *codec = PhImageCodecs().findIf([&](const PhImageCodecInterface &c) {
    return c.canDecode(data, std::min(size, headerBytes), nullptr);
  });
  if (!codec)
    return false;

  PhImageDecodeResult result;
  if (!codec->decode(data, size, result, params)) {
    return false;
  }

  return applyResult(std::move(result));
}

bool PhImage::applyResult(PhImageDecodeResult &&result) {
  Format newFormat = Format::Unknown;
  switch (result.channels) {
  case 1:
    newFormat = Format::R8;
    break;
  case 3:
    newFormat = Format::RGB8;
    break;
  case 4:
    newFormat = Format::RGBA8;
    break;
  default:
    return false;
  }
  _impl->pixelData = std::move(result.data);
  _impl->width = result.width;
  _impl->height = result.height;
  _impl->format = newFormat;
  return true;
}

bool PhImage::encode(const char *ext, PhByteArray &out,
                     const PhImageEncodeParams &params) const {
  if (!ext || !isValid()) {
    return false;
  }

  // Encoders consume 8-bit RGB-ordered channels; reject float/swapped formats.
  const int channels = phChannelCount(_impl->format);
  if (phBytesPerChannel(_impl->format) != 1 ||
      (channels != 1 && channels != 3 && channels != 4)) {
    return false;
  }

  std::string lower = ext;
  for (char &c : lower) {
    c = static_cast<char>(tolower(c));
  }

  auto *codec = PhImageCodecs().findIf([&](const PhImageCodecInterface &c) {
    return c.canEncode(lower.c_str());
  });
  if (!codec) {
    return false;
  }

  PhImageEncodeInput in;
  in.data = _impl->pixelData.data();
  in.width = _impl->width;
  in.height = _impl->height;
  in.channels = channels;
  return codec->encode(in, out, params);
}

bool PhImage::save(const char *filepath,
                   const PhImageEncodeParams &params) const {
  if (!filepath) {
    return false;
  }

  PhByteArray encoded;
  if (!encode(extractExtension(filepath).c_str(), encoded, params)) {
    return false;
  }

  PhFile file(filepath);
  if (!file.open(PhFile::WriteOnly)) {
    return false;
  }
  return file.write(encoded.data(), encoded.size());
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

  uint8_t *ptr = _impl->pixelData.data();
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

  const uint8_t *ptr = _impl->pixelData.data();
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
  default:
    return PhColor::Transparent;
  }
}

void PhImage::setPixel(int x, int y, const PhColor &color) {
  if (!isValid() || x < 0 || x >= _impl->width || y < 0 || y >= _impl->height) {
    return;
  }

  uint8_t *ptr = _impl->pixelData.data();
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
      .constructor<const char *>()
      .begin_enum<PhImage::Format>("PixelFormat")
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
      .end_enum()
      .readonly_property("width", &PhImage::width)
      .readonly_property("height", &PhImage::height)
      .readonly_property("format", &PhImage::format)
      .readonly_property("channels", &PhImage::channels)
      .readonly_property("bytesPerPixel", &PhImage::bytesPerPixel)
      .readonly_property("totalBytes", &PhImage::totalBytes)
      .readonly_property("valid", &PhImage::isValid)
      .method("load",
              PhOverload<bool(const char *, const PhImageDecodeParams &)>::of(
                  &PhImage::load))
      .method("resize", &PhImage::resize)
      .method("fill", PhOverload<void(const PhColor &)>::of(&PhImage::fill))
      .method("fill", PhOverload<void(uint8_t, uint8_t, uint8_t, uint8_t)>::of(
                          &PhImage::fill))
      .method("getPixel", &PhImage::getPixel)
      .method("setPixel", &PhImage::setPixel)
      .method("save", &PhImage::save)
      .method("clear", &PhImage::clear)
      .static_method("createSolid", &PhImage::createSolid);
}
