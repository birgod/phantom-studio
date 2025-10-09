#include "PhGpuRenderTexture.hpp"
#include "PhEngine.hpp"
#include "PhGpuGraphics.hpp"
#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"

struct PhGpuRenderTexture::Impl {
  PhGpuGraphics *graphics = nullptr;
  PhGpuHandle handle;

  std::unique_ptr<PhGpuTexture2d> colorTexture;

  int width = 0;
  int height = 0;
  PhGpuTexture::Format format = PhGpuTexture::Format::RGBA8;
  bool useDepth = true;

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

PhGpuRenderTexture::PhGpuRenderTexture()
    : PhObject(), _impl(std::make_unique<Impl>()) {
  _impl->colorTexture = std::make_unique<PhGpuTexture2d>();
}

PhGpuRenderTexture::PhGpuRenderTexture(int width, int height,
                                       PhGpuTexture::Format format,
                                       bool useDepth)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  _impl->colorTexture = std::make_unique<PhGpuTexture2d>();
  create(width, height, format, useDepth);
}

PhGpuRenderTexture::~PhGpuRenderTexture() { destroy(); }

PhGpuRenderTexture::PhGpuRenderTexture(PhGpuRenderTexture &&) noexcept =
    default;
PhGpuRenderTexture &
PhGpuRenderTexture::operator=(PhGpuRenderTexture &&) noexcept = default;

void PhGpuRenderTexture::create(int width, int height,
                                PhGpuTexture::Format format, bool useDepth) {
  auto *graphics = _impl->getGraphics();
  if (!graphics) {
    return;
  }

  destroy();

  _impl->width = width;
  _impl->height = height;
  _impl->format = format;
  _impl->useDepth = useDepth;

  _impl->handle =
      graphics->createRenderTexture(width, height, format, useDepth);
}

void PhGpuRenderTexture::destroy() {
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->handle.isValid()) {
    graphics->destroyTexture(_impl->handle);
    _impl->handle = PhGpuHandle::Invalid();
  }
}

PhGpuTexture2d *PhGpuRenderTexture::getColorTexture() {
  return _impl->colorTexture.get();
}

const PhGpuTexture2d *PhGpuRenderTexture::getColorTexture() const {
  return _impl->colorTexture.get();
}

uint16_t PhGpuRenderTexture::getFrameBufferHandle() const {
  return static_cast<uint16_t>(_impl->handle.id());
}

bool PhGpuRenderTexture::isValid() const { return _impl->handle.isValid(); }

bool PhGpuRenderTexture::isReady() const {
  auto *graphics = _impl->getGraphics();
  if (!graphics || !_impl->handle.isValid()) {
    return false;
  }
  return graphics->isResourceReady(_impl->handle);
}

void PhGpuRenderTexture::waitUntilReady() {
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->handle.isValid()) {
    graphics->waitForResource(_impl->handle).wait();
  }
}

int PhGpuRenderTexture::width() const { return _impl->width; }
int PhGpuRenderTexture::height() const { return _impl->height; }
PhGpuTexture::Format PhGpuRenderTexture::format() const {
  return _impl->format;
}

PhGpuHandle PhGpuRenderTexture::getHandle() const { return _impl->handle; }

PH_REGISTRATION {
  PhType<PhGpuRenderTexture>("PhGpuRenderTexture")
      .constructor<>()
      .constructor<int, int>()
      .constructor<int, int, PhGpuTexture::Format>()
      .constructor<int, int, PhGpuTexture::Format, bool>()
      .base_class<PhObject>()
      .method("create", static_cast<void (PhGpuRenderTexture::*)(
                            int, int, PhGpuTexture::Format, bool)>(
                            &PhGpuRenderTexture::create))
      .method("destroy", &PhGpuRenderTexture::destroy)
      .method("getColorTexture",
              static_cast<PhGpuTexture2d *(PhGpuRenderTexture::*)()>(
                  &PhGpuRenderTexture::getColorTexture))
      .readonly_property("frameBufferHandle",
                         &PhGpuRenderTexture::getFrameBufferHandle)
      .readonly_property("valid", &PhGpuRenderTexture::isValid)
      .readonly_property("ready", &PhGpuRenderTexture::isReady)
      .readonly_property("width", &PhGpuRenderTexture::width)
      .readonly_property("height", &PhGpuRenderTexture::height)
      .readonly_property("format", &PhGpuRenderTexture::format)
      .method("waitUntilReady", &PhGpuRenderTexture::waitUntilReady)
      .method("getHandle", &PhGpuRenderTexture::getHandle);
}
