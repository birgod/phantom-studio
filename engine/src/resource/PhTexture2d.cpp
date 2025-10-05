#include "PhTexture2d.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include <bgfx/bgfx.h>

struct PhTexture2d::Impl {
  bgfx::TextureHandle handle = BGFX_INVALID_HANDLE;
  int width = 0;
  int height = 0;
  PhTexture::Format format = PhTexture::Format::Unknown;
  PhTexture::Filter minFilter = PhTexture::Filter::Linear;
  PhTexture::Filter magFilter = PhTexture::Filter::Linear;
  PhTexture::Wrap wrapU = PhTexture::Wrap::Repeat;
  PhTexture::Wrap wrapV = PhTexture::Wrap::Repeat;
};

PhTexture2d::PhTexture2d() : PhTexture(), _impl(std::make_unique<Impl>()) {}

PhTexture2d::PhTexture2d(int width, int height, Format format)
    : PhTexture(), _impl(std::make_unique<Impl>()) {
  create(width, height, format, nullptr);
}

PhTexture2d::~PhTexture2d() { stop(); }

PhTexture2d::PhTexture2d(PhTexture2d &&) noexcept = default;
PhTexture2d &PhTexture2d::operator=(PhTexture2d &&) noexcept = default;

void PhTexture2d::start() { PhResource::start(); }

void PhTexture2d::stop() {
  if (bgfx::isValid(_impl->handle)) {
    bgfx::destroy(_impl->handle);
    _impl->handle = BGFX_INVALID_HANDLE;
  }
  PhResource::stop();
}

int PhTexture2d::width() const { return _impl->width; }

int PhTexture2d::height() const { return _impl->height; }

PhTexture2d::Format PhTexture2d::format() const { return _impl->format; }

uint16_t PhTexture2d::getNativeHandle() const { return _impl->handle.idx; }

bool PhTexture2d::isValid() const { return bgfx::isValid(_impl->handle); }

void PhTexture2d::setFilterMode(Filter min, Filter mag) {
  _impl->minFilter = min;
  _impl->magFilter = mag;

  if (bgfx::isValid(_impl->handle)) {
    uint32_t flags = buildSamplerFlags(min, mag, _impl->wrapU, _impl->wrapV);
    bgfx::setTexture(0, BGFX_INVALID_HANDLE, _impl->handle, flags);
  }
}

PhTexture2d::Filter PhTexture2d::getMinFilter() const {
  return _impl->minFilter;
}

PhTexture2d::Filter PhTexture2d::getMagFilter() const {
  return _impl->magFilter;
}

void PhTexture2d::setWrapMode(Wrap u, Wrap v) {
  _impl->wrapU = u;
  _impl->wrapV = v;

  if (bgfx::isValid(_impl->handle)) {
    uint32_t flags =
        buildSamplerFlags(_impl->minFilter, _impl->magFilter, u, v);
    bgfx::setTexture(0, BGFX_INVALID_HANDLE, _impl->handle, flags);
  }
}

PhTexture2d::Wrap PhTexture2d::getWrapU() const { return _impl->wrapU; }

PhTexture2d::Wrap PhTexture2d::getWrapV() const { return _impl->wrapV; }

void PhTexture2d::uploadFromImage(const PhImage &image) {
  if (!image.isValid()) {
    return;
  }

  Format format = convertFromImageFormat(static_cast<int>(image.format()));
  uploadToGPU(image.width(), image.height(), format, image.data(),
              image.totalBytes());

  setSize(image.totalBytes());
  markDirty();
}

void PhTexture2d::create(int width, int height, Format format,
                         const void *data) {
  size_t size = 0;
  if (data) {
    int channels = 0;
    switch (format) {
    case Format::R8:
      channels = 1;
      break;
    case Format::RGB8:
      channels = 3;
      break;
    case Format::RGBA8:
      channels = 4;
      break;
    case Format::R16F:
      channels = 2;
      break;
    case Format::RGBA16F:
      channels = 8;
      break;
    case Format::R32F:
      channels = 4;
      break;
    case Format::RGBA32F:
      channels = 16;
      break;
    default:
      break;
    }
    size = width * height * channels;
  }

  uploadToGPU(width, height, format, data, size);
  setSize(size);
  markDirty();
}

bool PhTexture2d::loadFromFile(const std::string &path) {
  PhImage image(path.c_str());
  if (!image.isValid()) {
    return false;
  }

  uploadFromImage(image);
  return true;
}

void PhTexture2d::uploadToGPU(int width, int height, Format format,
                              const void *data, size_t size) {
  if (bgfx::isValid(_impl->handle)) {
    bgfx::destroy(_impl->handle);
    _impl->handle = BGFX_INVALID_HANDLE;
  }

  _impl->width = width;
  _impl->height = height;
  _impl->format = format;

  bgfx::TextureFormat::Enum bgfxFormat = convertFormat(format);

  if (data && size > 0) {
    const bgfx::Memory *mem = bgfx::copy(data, static_cast<uint32_t>(size));
    _impl->handle = bgfx::createTexture2D(
        static_cast<uint16_t>(width), static_cast<uint16_t>(height), false, 1,
        bgfxFormat, BGFX_TEXTURE_NONE, mem);
  } else {
    _impl->handle = bgfx::createTexture2D(
        static_cast<uint16_t>(width), static_cast<uint16_t>(height), false, 1,
        bgfxFormat, BGFX_TEXTURE_NONE, nullptr);
  }
}

bgfx::TextureFormat::Enum PhTexture2d::convertFormat(Format format) {
  switch (format) {
  case Format::R8:
    return bgfx::TextureFormat::R8;
  case Format::RGB8:
    return bgfx::TextureFormat::RGB8;
  case Format::RGBA8:
    return bgfx::TextureFormat::RGBA8;
  case Format::R16F:
    return bgfx::TextureFormat::R16F;
  case Format::RGBA16F:
    return bgfx::TextureFormat::RGBA16F;
  case Format::R32F:
    return bgfx::TextureFormat::R32F;
  case Format::RGBA32F:
    return bgfx::TextureFormat::RGBA32F;
  default:
    return bgfx::TextureFormat::RGBA8;
  }
}

PhTexture2d::Format PhTexture2d::convertFromImageFormat(int imageFormat) {
  switch (imageFormat) {
  case 1:
    return Format::R8;
  case 3:
    return Format::RGB8;
  case 4:
    return Format::RGBA8;
  default:
    return Format::Unknown;
  }
}

// Registration
PH_REGISTRATION {
  PhType<PhTexture2d>("PhTexture2d")
      .constructor<>()
      .constructor<int, int, PhTexture::Format>()
      .base_class<PhTexture>()
      .readonly_property("width", &PhTexture2d::width)
      .readonly_property("height", &PhTexture2d::height)
      .readonly_property("format", &PhTexture2d::format)
      .readonly_property("minFilter", &PhTexture2d::getMinFilter)
      .readonly_property("magFilter", &PhTexture2d::getMagFilter)
      .readonly_property("wrapU", &PhTexture2d::getWrapU)
      .readonly_property("wrapV", &PhTexture2d::getWrapV)
      .readonly_property("nativeHandle", &PhTexture2d::getNativeHandle)
      .readonly_property("valid", &PhTexture2d::isValid)
      .method("setFilterMode", &PhTexture2d::setFilterMode)
      .method("setWrapMode", &PhTexture2d::setWrapMode)
      .method("uploadFromImage", &PhTexture2d::uploadFromImage)
      .method("loadFromFile", &PhTexture2d::loadFromFile)
      .method("start", &PhTexture2d::start)
      .method("stop", &PhTexture2d::stop);
}
