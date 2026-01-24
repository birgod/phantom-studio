#include "PhGpuTexture2d.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"

// TODO: Reimplement with SDL_GPU

struct PhGpuTexture2d::Impl {
  PhGpuHandle handle;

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
  if (_impl->handle.isValid()) {
    // TODO: Destroy via PhGpuDevice
    _impl->handle = PhGpuHandle::Invalid();
  }
}

int PhGpuTexture2d::width() const { return _impl->width; }
int PhGpuTexture2d::height() const { return _impl->height; }
PhGpuTexture2d::Format PhGpuTexture2d::format() const { return _impl->format; }

bool PhGpuTexture2d::isValid() const { return _impl->handle.isValid(); }

PhGpuHandle PhGpuTexture2d::getHandle() const { return _impl->handle; }

void PhGpuTexture2d::setFilterMode(Filter min, Filter mag) {
  _impl->minFilter = min;
  _impl->magFilter = mag;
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
}

PhGpuTexture2d::Wrap PhGpuTexture2d::getWrapU() const { return _impl->wrapU; }
PhGpuTexture2d::Wrap PhGpuTexture2d::getWrapV() const { return _impl->wrapV; }

void PhGpuTexture2d::uploadFromImage(const PhImage &image) {
  if (!image.isValid()) {
    return;
  }

  Format format = Format::Unknown;
  switch (static_cast<int>(image.format())) {
  case 1:
    format = Format::R8;
    break;
  case 3:
    format = Format::RGB8;
    break;
  case 4:
    format = Format::RGBA8;
    break;
  default:
    return;
  }

  destroy();

  _impl->width = image.width();
  _impl->height = image.height();
  _impl->format = format;

  // TODO: Create texture via PhGpuDevice
}

void PhGpuTexture2d::create(int width, int height, Format format,
                            const void *data, Usage usage) {
  destroy();

  _impl->width = width;
  _impl->height = height;
  _impl->format = format;

  // TODO: Create texture via PhGpuDevice
  (void)data;
  (void)usage;
}

bool PhGpuTexture2d::loadFromFile(const std::string &path) {
  PhImage image(path.c_str());
  if (!image.isValid()) {
    return false;
  }

  uploadFromImage(image);
  return true;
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
      .readonly_property("valid", &PhGpuTexture2d::isValid)
      .method("setFilterMode", &PhGpuTexture2d::setFilterMode)
      .method("setWrapMode", &PhGpuTexture2d::setWrapMode)
      .method("uploadFromImage", &PhGpuTexture2d::uploadFromImage)
      .method("create", static_cast<void (PhGpuTexture2d::*)(
                            int, int, PhGpuTexture::Format, const void *,
                            PhGpuTexture::Usage)>(&PhGpuTexture2d::create))
      .method("loadFromFile", &PhGpuTexture2d::loadFromFile)
      .method("destroy", &PhGpuTexture2d::destroy)
      .method("getHandle", &PhGpuTexture2d::getHandle);
}
