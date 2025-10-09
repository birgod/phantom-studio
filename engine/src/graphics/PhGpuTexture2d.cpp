#include "PhGpuTexture2d.hpp"
#include "PhEngine.hpp"
#include "PhGpuGraphics.hpp"
#include "PhGraphicsServer.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"

struct PhGpuTexture2d::Impl {
  PhGpuGraphics *graphics = nullptr;
  PhGpuHandle handle;

  int width = 0;
  int height = 0;
  PhGpuTexture::Format format = PhGpuTexture::Format::Unknown;
  PhGpuTexture::Filter minFilter = PhGpuTexture::Filter::Linear;
  PhGpuTexture::Filter magFilter = PhGpuTexture::Filter::Linear;
  PhGpuTexture::Wrap wrapU = PhGpuTexture::Wrap::Repeat;
  PhGpuTexture::Wrap wrapV = PhGpuTexture::Wrap::Repeat;

  PhGpuGraphics *getGraphics() {
    if (!graphics) {
      auto *graphicsServer =
          PhEngine::getInstance().getServer<PhGraphicsServer>();
      if (graphicsServer) {
        graphics = graphicsServer->getGraphics();
      }
    }
    return graphics;
  }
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
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->handle.isValid()) {
    graphics->destroyTexture(_impl->handle);
    _impl->handle = PhGpuHandle::Invalid();
  }
}

int PhGpuTexture2d::width() const { return _impl->width; }
int PhGpuTexture2d::height() const { return _impl->height; }
PhGpuTexture2d::Format PhGpuTexture2d::format() const { return _impl->format; }

uint16_t PhGpuTexture2d::getNativeHandle() const {
  return static_cast<uint16_t>(_impl->handle.id());
}

bool PhGpuTexture2d::isValid() const { return _impl->handle.isValid(); }

bool PhGpuTexture2d::isReady() const {
  auto *graphics = _impl->getGraphics();
  if (!graphics || !_impl->handle.isValid()) {
    return false;
  }
  return graphics->isResourceReady(_impl->handle);
}

void PhGpuTexture2d::waitUntilReady() {
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->handle.isValid()) {
    graphics->waitForResource(_impl->handle).wait();
  }
}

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
  auto *graphics = _impl->getGraphics();
  if (!image.isValid() || !graphics) {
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

  _impl->handle = graphics->createTexture2d(
      image.width(), image.height(), format, image.data(), image.totalBytes());
}

void PhGpuTexture2d::create(int width, int height, Format format,
                            const void *data) {
  auto *graphics = _impl->getGraphics();
  if (!graphics) {
    return;
  }

  destroy();

  _impl->width = width;
  _impl->height = height;
  _impl->format = format;

  size_t dataSize = 0;
  if (data) {
    int bytesPerPixel = 0;
    switch (format) {
    case Format::R8:
      bytesPerPixel = 1;
      break;
    case Format::RGB8:
      bytesPerPixel = 3;
      break;
    case Format::RGBA8:
      bytesPerPixel = 4;
      break;
    case Format::R16F:
      bytesPerPixel = 2;
      break;
    case Format::RGBA16F:
      bytesPerPixel = 8;
      break;
    case Format::R32F:
      bytesPerPixel = 4;
      break;
    case Format::RGBA32F:
      bytesPerPixel = 16;
      break;
    default:
      break;
    }
    dataSize = static_cast<size_t>(width) * height * bytesPerPixel;
  }

  _impl->handle =
      graphics->createTexture2d(width, height, format, data, dataSize);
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
      .readonly_property("nativeHandle", &PhGpuTexture2d::getNativeHandle)
      .readonly_property("valid", &PhGpuTexture2d::isValid)
      .readonly_property("ready", &PhGpuTexture2d::isReady)
      .method("setFilterMode", &PhGpuTexture2d::setFilterMode)
      .method("setWrapMode", &PhGpuTexture2d::setWrapMode)
      .method("uploadFromImage", &PhGpuTexture2d::uploadFromImage)
      .method("create", static_cast<void (PhGpuTexture2d::*)(
                            int, int, PhGpuTexture::Format, const void *)>(
                            &PhGpuTexture2d::create))
      .method("loadFromFile", &PhGpuTexture2d::loadFromFile)
      .method("destroy", &PhGpuTexture2d::destroy)
      .method("waitUntilReady", &PhGpuTexture2d::waitUntilReady)
      .method("getHandle", &PhGpuTexture2d::getHandle);
}
