#include "PhImage.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhImageCodecServer.hpp"
#include "PhReflection.hpp"
#include <cstring>
#include <fstream>
#include <iostream>

struct PhImage::Impl {
  PhByteArray pixelData;
  int width = 0;
  int height = 0;
  Format format = Format::Unknown;
};

PhImage::PhImage() : PhObject(), _impl(std::make_unique<Impl>()) {}

PhImage::PhImage(int width, int height, Format format)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  if (width <= 0 || height <= 0 || format == Format::Unknown) {
    return;
  }

  _impl->width = width;
  _impl->height = height;
  _impl->format = format;

  size_t size = width * height * static_cast<int>(format);
  _impl->pixelData.resize(size);
  _impl->pixelData.fill(0);
}

PhImage::PhImage(const char *filepath)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  load(filepath);
}

PhImage::PhImage(const uint8_t *data, size_t size)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  load(data, size);
}

PhImage::~PhImage() = default;
PhImage::PhImage(PhImage &&) noexcept = default;
PhImage &PhImage::operator=(PhImage &&) noexcept = default;

int PhImage::width() const { return _impl->width; }
int PhImage::height() const { return _impl->height; }
PhImage::Format PhImage::format() const { return _impl->format; }
int PhImage::channels() const { return static_cast<int>(_impl->format); }
int PhImage::bytesPerPixel() const { return channels(); }

size_t PhImage::totalBytes() const {
  return static_cast<size_t>(_impl->width) * _impl->height * bytesPerPixel();
}

uint8_t *PhImage::data() { return _impl->pixelData.data(); }
const uint8_t *PhImage::data() const { return _impl->pixelData.data(); }

bool PhImage::isValid() const {
  return _impl->width > 0 && _impl->height > 0 &&
         _impl->format != Format::Unknown && !_impl->pixelData.empty();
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

  std::ifstream file(filepath, std::ios::binary | std::ios::ate);
  if (!file) {
    std::cerr << "PhImage: failed to open file: " << filepath << std::endl;
    return false;
  }

  auto fileSize = static_cast<size_t>(file.tellg());
  file.seekg(0);
  PhByteArray fileData(fileSize);
  file.read(reinterpret_cast<char *>(fileData.data()), fileSize);
  if (!file) {
    std::cerr << "PhImage: failed to read file: " << filepath << std::endl;
    return false;
  }

  auto *codecServer = PhEngine::getInstance().getServer<PhImageCodecServer>();
  if (!codecServer) {
    std::cerr << "PhImage: PhImageCodecServer not available" << std::endl;
    return false;
  }

  std::string ext = extractExtension(filepath);
  constexpr size_t headerBytes = 16;
  auto *codec =
      codecServer->findCodec(fileData.data(),
                             std::min(fileSize, headerBytes),
                             ext.empty() ? nullptr : ext.c_str());
  if (!codec) {
    std::cerr << "PhImage: no codec found for: " << filepath << std::endl;
    return false;
  }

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

  auto *codecServer = PhEngine::getInstance().getServer<PhImageCodecServer>();
  if (!codecServer) {
    std::cerr << "PhImage: PhImageCodecServer not available" << std::endl;
    return false;
  }

  constexpr size_t headerBytes = 16;
  auto *codec =
      codecServer->findCodec(data, std::min(size, headerBytes), nullptr);
  if (!codec) {
    std::cerr << "PhImage: no codec found for in-memory data" << std::endl;
    return false;
  }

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
    std::cerr << "PhImage: unsupported channel count: " << result.channels
              << std::endl;
    return false;
  }
  _impl->pixelData = std::move(result.data);
  _impl->width = result.width;
  _impl->height = result.height;
  _impl->format = newFormat;
  return true;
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

  size_t size = static_cast<size_t>(width) * height * static_cast<int>(format);
  _impl->pixelData.resize(size);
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
  if (!isValid() || x < 0 || x >= _impl->width || y < 0 ||
      y >= _impl->height) {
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
  if (!isValid() || x < 0 || x >= _impl->width || y < 0 ||
      y >= _impl->height) {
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

// Registration
PH_REGISTRATION {
  PhType<PhImage>("PhImage")
      .constructor<>()
      .constructor<int, int, PhImage::Format>()
      .constructor<const char *>()
      .base_class<PhObject>()
      .begin_enum<PhImage::Format>("Format")
      .value("Unknown", PhImage::Format::Unknown)
      .value("R8", PhImage::Format::R8)
      .value("RGB8", PhImage::Format::RGB8)
      .value("RGBA8", PhImage::Format::RGBA8)
      .end_enum()
      .readonly_property("width", &PhImage::width)
      .readonly_property("height", &PhImage::height)
      .readonly_property("format", &PhImage::format)
      .readonly_property("channels", &PhImage::channels)
      .readonly_property("bytesPerPixel", &PhImage::bytesPerPixel)
      .readonly_property("totalBytes", &PhImage::totalBytes)
      .readonly_property("valid", &PhImage::isValid)
      .method("load", PhOverload<bool(const char *, const PhImageDecodeParams &)>::of(&PhImage::load))
      .method("resize", &PhImage::resize)
      .method("fill", PhOverload<void(const PhColor &)>::of(&PhImage::fill))
      .method("fill", PhOverload<void(uint8_t, uint8_t, uint8_t, uint8_t)>::of(
                          &PhImage::fill))
      .method("getPixel", &PhImage::getPixel)
      .method("setPixel", &PhImage::setPixel)
      .method("clear", &PhImage::clear)
      .static_method("createSolid", &PhImage::createSolid);
}
