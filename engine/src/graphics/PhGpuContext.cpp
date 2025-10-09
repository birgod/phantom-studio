#include "PhGpuContext.hpp"
#include "PhEngine.hpp"
#include "PhGpuGraphics.hpp"
#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"

struct PhGpuContext::Impl {
  PhGpuGraphics *graphics = nullptr;
  PhGpuHandle handle;
  void *nativeHandle = nullptr;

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

  void updateFromGraphics() {
    auto *gfx = getGraphics();
    if (gfx && handle.isValid()) {
      nativeHandle = gfx->getContextNativeHandle(handle);
    }
  }
};

PhGpuContext::PhGpuContext() : PhObject(), _impl(std::make_unique<Impl>()) {
  auto *gfx = _impl->getGraphics();
  if (gfx) {
    _impl->handle = gfx->getMainContextHandle();
    _impl->updateFromGraphics();
  }
}

PhGpuContext::~PhGpuContext() = default;

PhGpuContext::PhGpuContext(PhGpuContext &&) noexcept = default;
PhGpuContext &PhGpuContext::operator=(PhGpuContext &&) noexcept = default;

bool PhGpuContext::isValid() const {
  return _impl->handle.isValid() && _impl->nativeHandle != nullptr;
}

bool PhGpuContext::isReady() const {
  auto *graphics = _impl->getGraphics();
  if (!graphics || !_impl->handle.isValid()) {
    return false;
  }
  return graphics->isResourceReady(_impl->handle);
}

void PhGpuContext::waitUntilReady() {
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->handle.isValid()) {
    graphics->waitForResource(_impl->handle).wait();
    _impl->updateFromGraphics();
  }
}

void *PhGpuContext::getNativeHandle() const { return _impl->nativeHandle; }

PhGpuHandle PhGpuContext::getHandle() const { return _impl->handle; }

PhGpuContext *PhGpuContext::getMain() {
  static PhGpuContext mainContext;
  return &mainContext;
}

PH_REGISTRATION {
  PhType<PhGpuContext>("PhGpuContext")
      .constructor<>()
      .base_class<PhObject>()
      .readonly_property("valid", &PhGpuContext::isValid)
      .readonly_property("ready", &PhGpuContext::isReady)
      .readonly_property("nativeHandle", &PhGpuContext::getNativeHandle)
      .method("waitUntilReady", &PhGpuContext::waitUntilReady)
      .method("getHandle", &PhGpuContext::getHandle)
      .static_method("getMain", &PhGpuContext::getMain);
}
