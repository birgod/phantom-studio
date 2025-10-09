#include "PhGpuContext.hpp"
#include "PhEngine.hpp"
#include "PhGpuGraphics.hpp"
#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"

struct PhGpuContext::Impl {
  PhGpuGraphics *graphics = nullptr;
  PhGpuHandle handle;
  bool isMainContext = false;

  int width = 0;
  int height = 0;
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
      width = gfx->getContextWidth(handle);
      height = gfx->getContextHeight(handle);
      nativeHandle = gfx->getContextNativeHandle(handle);
    }
  }
};

PhGpuContext::PhGpuContext() : PhObject(), _impl(std::make_unique<Impl>()) {
  auto *gfx = _impl->getGraphics();
  if (gfx) {
    _impl->isMainContext = true;
  }
}

PhGpuContext::PhGpuContext(int width, int height, bool offscreen)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  create(width, height, offscreen);
}

PhGpuContext::~PhGpuContext() { destroy(); }

PhGpuContext::PhGpuContext(PhGpuContext &&) noexcept = default;
PhGpuContext &PhGpuContext::operator=(PhGpuContext &&) noexcept = default;

void PhGpuContext::create(int width, int height, bool offscreen) {
  auto *graphics = _impl->getGraphics();
  if (!graphics) {
    return;
  }

  destroy();

  _impl->handle = graphics->createContext(width, height, offscreen);
  _impl->isMainContext = false;
}

void PhGpuContext::destroy() {
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->handle.isValid() && !_impl->isMainContext) {
    graphics->destroyContext(_impl->handle);
    _impl->handle = PhGpuHandle::Invalid();
  }
}

bool PhGpuContext::isValid() const { return _impl->handle.isValid(); }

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

int PhGpuContext::width() const { return _impl->width; }

int PhGpuContext::height() const { return _impl->height; }

void *PhGpuContext::getNativeHandle() const { return _impl->nativeHandle; }

PhGpuHandle PhGpuContext::getHandle() const { return _impl->handle; }

PhGpuContext *PhGpuContext::getMain() {
  auto *graphicsServer = PhEngine::getInstance().getServer<PhGraphicsServer>();
  if (graphicsServer) {
    return graphicsServer->getGraphics()->getContext();
  }
  return nullptr;
}

PH_REGISTRATION {
  PhType<PhGpuContext>("PhGpuContext")
      .constructor<>()
      .constructor<int, int>()
      .constructor<int, int, bool>()
      .base_class<PhObject>()
      .method("create", static_cast<void (PhGpuContext::*)(int, int, bool)>(
                            &PhGpuContext::create))
      .method("destroy", &PhGpuContext::destroy)
      .readonly_property("valid", &PhGpuContext::isValid)
      .readonly_property("ready", &PhGpuContext::isReady)
      .readonly_property("width", &PhGpuContext::width)
      .readonly_property("height", &PhGpuContext::height)
      .readonly_property("nativeHandle", &PhGpuContext::getNativeHandle)
      .method("waitUntilReady", &PhGpuContext::waitUntilReady)
      .method("getHandle", &PhGpuContext::getHandle)
      .static_method("getMain", &PhGpuContext::getMain);
}
