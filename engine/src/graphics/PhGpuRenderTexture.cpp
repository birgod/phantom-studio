#include "PhGpuRenderTexture.hpp"
#include "PhEngine.hpp"
#include "PhGpuGraphics.hpp"
#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"

struct PhGpuRenderTexture::Impl {
  PhGpuGraphics *graphics = nullptr;
  PhGpuHandle frameBufferHandle;

  std::unique_ptr<PhGpuTexture2d> colorTexture;
  std::unique_ptr<PhGpuTexture2d> depthTexture;

  int width = 0;
  int height = 0;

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
    : PhObject(), _impl(std::make_unique<Impl>()) {}

PhGpuRenderTexture::PhGpuRenderTexture(int width, int height,
                                       PhGpuTexture::Format format,
                                       bool useDepth)
    : PhObject(), _impl(std::make_unique<Impl>()) {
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

  _impl->colorTexture = std::make_unique<PhGpuTexture2d>();
  auto colorTexUsage =
      PhGpuTexture::Usage::RenderTarget | PhGpuTexture::Usage::Sampled;
  _impl->colorTexture->create(width, height, format, nullptr, colorTexUsage);

  if (!_impl->colorTexture->isValid()) {
    destroy();
    return;
  }

  PhGpuHandle depthHandle = PhGpuHandle::Invalid();
  if (useDepth) {
    _impl->depthTexture = std::make_unique<PhGpuTexture2d>();
    auto depthTexUsage =
        PhGpuTexture::Usage::RenderTarget | PhGpuTexture::Usage::DepthStencil;
    _impl->depthTexture->create(width, height, PhGpuTexture::Format::D24S8,
                                nullptr, depthTexUsage);
    if (_impl->depthTexture->isValid()) {
      depthHandle = _impl->depthTexture->getHandle();
    }
  }

  _impl->frameBufferHandle = graphics->createFrameBuffer(
      _impl->colorTexture->getHandle(), depthHandle);
}

void PhGpuRenderTexture::destroy() {
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->frameBufferHandle.isValid()) {
    graphics->destroyFrameBuffer(_impl->frameBufferHandle);
    _impl->frameBufferHandle = PhGpuHandle::Invalid();
  }

  _impl->colorTexture.reset();
  _impl->depthTexture.reset();
  _impl->width = 0;
  _impl->height = 0;
}

PhGpuTexture2d *PhGpuRenderTexture::getColorTexture() {
  return _impl->colorTexture.get();
}

const PhGpuTexture2d *PhGpuRenderTexture::getColorTexture() const {
  return _impl->colorTexture.get();
}

PhGpuTexture2d *PhGpuRenderTexture::getDepthTexture() {
  return _impl->depthTexture.get();
}

const PhGpuTexture2d *PhGpuRenderTexture::getDepthTexture() const {
  return _impl->depthTexture.get();
}

int PhGpuRenderTexture::width() const { return _impl->width; }

int PhGpuRenderTexture::height() const { return _impl->height; }

PhGpuHandle PhGpuRenderTexture::getFrameBufferHandle() const {
  return _impl->frameBufferHandle;
}

bool PhGpuRenderTexture::isValid() const {
  return _impl->frameBufferHandle.isValid() && _impl->colorTexture &&
         _impl->colorTexture->isValid();
}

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
      .method("getDepthTexture",
              static_cast<PhGpuTexture2d *(PhGpuRenderTexture::*)()>(
                  &PhGpuRenderTexture::getDepthTexture))
      .readonly_property("width", &PhGpuRenderTexture::width)
      .readonly_property("height", &PhGpuRenderTexture::height)
      .readonly_property("frameBufferHandle",
                         &PhGpuRenderTexture::getFrameBufferHandle)
      .readonly_property("valid", &PhGpuRenderTexture::isValid);
}
