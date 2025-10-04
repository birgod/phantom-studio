#include "PhImage.hpp"
#include "PhByteArray.hpp"
#include "PhReflection.hpp"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

struct PhImage::Impl {
  PhByteArray pixelData;
  int width = 0;
  int height = 0;
  Format format = Format::Unknown;
};

PhImage::PhImage() : PhResource(), _impl(std::make_unique<Impl>()) {}

PhImage::PhImage(int width, int height, Format format)
    : PhResource(), _impl(std::make_unique<Impl>()) {
  if (width <= 0 || height <= 0 || format == Format::Unknown) {
    return;
  }

  _impl->width = width;
  _impl->height = height;
  _impl->format = format;

  size_t size = width * height * static_cast<int>(format);
  _impl->pixelData.resize(size);
  _impl->pixelData.fill(0);

  updateResourceSize();
  markDirty();
}

PhImage::PhImage(const char *filepath)
    : PhResource(), _impl(std::make_unique<Impl>()) {
  load(filepath);
}

PhImage::PhImage(const uint8_t *data, size_t size)
    : PhResource(), _impl(std::make_unique<Impl>()) {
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

bool PhImage::load(const char *filepath) {
  if (!filepath)
    return false;

  int width, height, channels;
  stbi_set_flip_vertically_on_load(false);

  uint8_t *imageData = stbi_load(filepath, &width, &height, &channels, 0);
  if (!imageData)
    return false;

  Format newFormat = Format::Unknown;
  switch (channels) {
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
    stbi_image_free(imageData);
    return false;
  }

  size_t dataSize = static_cast<size_t>(width) * height * channels;
  _impl->pixelData = PhByteArray(imageData, dataSize);
  _impl->width = width;
  _impl->height = height;
  _impl->format = newFormat;

  stbi_image_free(imageData);

  updateResourceSize();
  markDirty();
  return true;
}

bool PhImage::load(const uint8_t *data, size_t size) {
  if (!data || size == 0)
    return false;

  int width, height, channels;
  stbi_set_flip_vertically_on_load(false);

  uint8_t *imageData = stbi_load_from_memory(data, static_cast<int>(size),
                                             &width, &height, &channels, 0);
  if (!imageData)
    return false;

  Format newFormat = Format::Unknown;
  switch (channels) {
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
    stbi_image_free(imageData);
    return false;
  }

  size_t dataSize = static_cast<size_t>(width) * height * channels;
  _impl->pixelData = PhByteArray(imageData, dataSize);
  _impl->width = width;
  _impl->height = height;
  _impl->format = newFormat;

  stbi_image_free(imageData);

  updateResourceSize();
  markDirty();
  return true;
}

void PhImage::fill(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  if (!isValid())
    return;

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

  markDirty();
}

void PhImage::clear() {
  _impl->pixelData.clear();
  _impl->width = 0;
  _impl->height = 0;
  _impl->format = Format::Unknown;
  updateResourceSize();
}

void PhImage::updateResourceSize() { setSize(_impl->pixelData.size()); }

// Registration
PH_REGISTRATION {
  PhType<PhImage>("PhImage")
      .constructor<>()
      .constructor<int, int, PhImage::Format>()
      .constructor<const char *>()
      .base_class<PhResource>()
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
      .method("load", PhOverload<bool(const char *)>::of(&PhImage::load))
      .method("fill", &PhImage::fill)
      .method("clear", &PhImage::clear);
}
