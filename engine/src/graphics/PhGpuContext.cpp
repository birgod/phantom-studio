#include "PhGpuContext.hpp"
#include "PhReflection.hpp"

struct PhGpuContext::Impl {
  void *nativeHandle = nullptr; // Opaque pointer to SDL_GLContext or similar
  int width = 0;
  int height = 0;
};

PhGpuContext::PhGpuContext() : PhObject(), _impl(std::make_unique<Impl>()) {}

PhGpuContext::~PhGpuContext() = default;

PhGpuContext::PhGpuContext(PhGpuContext &&) noexcept = default;
PhGpuContext &PhGpuContext::operator=(PhGpuContext &&) noexcept = default;

bool PhGpuContext::isValid() const { return _impl->nativeHandle != nullptr; }

int PhGpuContext::width() const { return _impl->width; }

int PhGpuContext::height() const { return _impl->height; }

void *PhGpuContext::getNativeHandle() const { return _impl->nativeHandle; }

void PhGpuContext::setNativeHandle(void *handle) {
  _impl->nativeHandle = handle;
}

void PhGpuContext::setDimensions(int width, int height) {
  _impl->width = width;
  _impl->height = height;
}

PH_REGISTRATION {
  PhType<PhGpuContext>("PhGpuContext")
      .constructor<>()
      .base_class<PhObject>()
      .readonly_property("valid", &PhGpuContext::isValid)
      .readonly_property("width", &PhGpuContext::width)
      .readonly_property("height", &PhGpuContext::height)
      .readonly_property("nativeHandle", &PhGpuContext::getNativeHandle);
}
