#include "PhGpuTexture2d.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include <bgfx/bgfx.h>

struct PhGpuTexture2d::Impl {
  bgfx::TextureHandle handle = BGFX_INVALID_HANDLE;
  int width = 0;
  int height = 0;
  PhGpuTexture::Format format = PhGpuTexture::Format::Unknown;
  PhGpuTexture::Filter minFilter = PhGpuTexture::Filter::Linear;
  PhGpuTexture::Filter magFilter = PhGpuTexture::Filter::Linear;
  PhGpuTexture::Wrap wrapU = PhGpuTexture::Wrap::Repeat;
  PhGpuTexture::Wrap wrapV = PhGpuTexture::Wrap::Repeat;
};

PhGpuTexture2d::PhGpuTexture2d()
    : PhGpuTexture(), _impl(std::make_unique<Impl>()) {}

PhGpuTexture2d::PhGpuTexture2d(int width, int height, Format format)
    : PhGpuTexture(), _impl(std::make_unique<Impl>()) {
  create(width, height, format, nullptr);
}

PhGpuTexture2d::~PhGpuTexture2d() { destroy(); }

PhGpuTexture2d::PhGpuTexture2d(PhGpuTexture2d &&) noexcept = default;
PhGpuTexture2d &PhGpuTexture2d::operator=(PhGpuTexture2d &&) noexcept = default;

void PhGpuTexture2d::destroy() {
  if (bgfx::isValid(_impl->handle)) {
    bgfx::destroy(_impl->handle);
    _impl->handle = BGFX_INVALID_HANDLE;
  }
}

int PhGpuTexture2d::width() const { return _impl->width; }
int PhGpuTexture2d::height() const { return _impl->height; }
PhGpuTexture2d::Format PhGpuTexture2d::format() const { return _impl->format; }
uint16_t PhGpuTexture2d::getNativeHandle() const { return _impl->handle.idx; }
bool PhGpuTexture2d::isValid() const { return bgfx::isValid(_impl->handle); }

void PhGpuTexture2d::setFilterMode(Filter min, Filter mag) {
  _impl->minFilter = min;
  _impl->magFilter = mag;

  if (bgfx::isValid(_impl->handle)) {
    uint32_t flags = buildSamplerFlags(min, mag, _impl->wrapU, _impl->wrapV);
    bgfx::setTexture(0, BGFX_INVALID_HANDLE, _impl->handle, flags);
  }
}

PhGpuTexture2d::Filter PhGpuTexture2d::getMinFilter() const {
  return _impl->minFilter;
}
PhGpuTexture2d::Filter PhGpuTexture2d::getMagFilter() const {
  return _impl->magFilter;
}

void PhGpuTexture2d::setWrapMode(Wrap u, Wrap v) {
  _impl->wrapU = u;
  _impl->wrapV = v;

  if (bgfx::isValid(_impl->handle)) {
    uint32_t flags =
        buildSamplerFlags(_impl->minFilter, _impl->magFilter, u, v);
    bgfx::setTexture(0, BGFX_INVALID_HANDLE, _impl->handle, flags);
  }
}

PhGpuTexture2d::Wrap PhGpuTexture2d::getWrapU() const { return _impl->wrapU; }
PhGpuTexture2d::Wrap PhGpuTexture2d::getWrapV() const { return _impl->wrapV; }

void PhGpuTexture2d::uploadFromImage(const PhImage &image) {
  if (!image.isValid()) {
    return;
  }

  Format format = convertFromImageFormat(static_cast<int>(image.format()));
  uploadToGPU(image.width(), image.height(), format, image.data(),
              image.totalBytes());
}

void PhGpuTexture2d::create(int width, int height, Format format,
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
}

bool PhGpuTexture2d::loadFromFile(const std::string &path) {
  PhImage image(path.c_str());
  if (!image.isValid()) {
    return false;
  }

  uploadFromImage(image);
  return true;
}

void PhGpuTexture2d::uploadToGPU(int width, int height, Format format,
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

bgfx::TextureFormat::Enum PhGpuTexture2d::convertFormat(Format format) {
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

PhGpuTexture2d::Format PhGpuTexture2d::convertFromImageFormat(int imageFormat) {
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

PH_REGISTRATION {
  PhType<PhGpuTexture2d>("PhGpuTexture2d")
      .constructor<>()
      .constructor<int, int, PhGpuTexture::Format>()
      .base_class<PhGpuTexture>()
      .readonly_property("width", &PhGpuTexture2d::width)
      .readonly_property("height", &PhGpuTexture2d::height)
      .readonly_property("format", &PhGpuTexture2d::format)
      .readonly_property("minFilter", &PhGpuTexture2d::getMinFilter)
      .readonly_property("magFilter", &PhGpuTexture2d::getMagFilter)
      .readonly_property("wrapU", &PhGpuTexture2d::getWrapU)
      .readonly_property("wrapV", &PhGpuTexture2d::getWrapV)
      .readonly_property("nativeHandle", &PhGpuTexture2d::getNativeHandle)
      .readonly_property("valid", &PhGpuTexture2d::isValid)
      .method("setFilterMode", &PhGpuTexture2d::setFilterMode)
      .method("setWrapMode", &PhGpuTexture2d::setWrapMode)
      .method("uploadFromImage", &PhGpuTexture2d::uploadFromImage)
      .method("loadFromFile", &PhGpuTexture2d::loadFromFile)
      .method("destroy", &PhGpuTexture2d::destroy);
}
