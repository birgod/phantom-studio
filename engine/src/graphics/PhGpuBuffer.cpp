#include "PhGpuBuffer.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <iostream>

struct PhGpuBuffer::Impl {
  SDL_GPUDevice *device = nullptr;
  SDL_GPUBuffer *buffer = nullptr;
  PhGpuBufferDesc desc;
};

PhGpuBuffer::PhGpuBuffer() : _impl(std::make_unique<Impl>()) {}

PhGpuBuffer::~PhGpuBuffer() { destroy(); }

PhGpuBuffer::PhGpuBuffer(PhGpuBuffer &&) noexcept = default;
PhGpuBuffer &PhGpuBuffer::operator=(PhGpuBuffer &&) noexcept = default;

void PhGpuBuffer::destroy() {
  if (_impl->buffer && _impl->device) {
    SDL_ReleaseGPUBuffer(_impl->device, _impl->buffer);
    _impl->buffer = nullptr;
  }
  _impl->device = nullptr;
}

bool PhGpuBuffer::isValid() const { return _impl->buffer != nullptr; }

PhGpuBufferType PhGpuBuffer::type() const { return _impl->desc.type; }

PhGpuBufferUsage PhGpuBuffer::usage() const { return _impl->desc.usage; }

uint32_t PhGpuBuffer::size() const { return _impl->desc.size; }

void PhGpuBuffer::initInternal(void *device, void *buffer,
                                const PhGpuBufferDesc &desc) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->buffer = static_cast<SDL_GPUBuffer *>(buffer);
  _impl->desc = desc;
}

void *PhGpuBuffer::nativeBuffer() const { return _impl->buffer; }

PH_REGISTRATION {
  PhType<PhGpuBuffer>("PhGpuBuffer")
      .constructor<>()
      .method("destroy", &PhGpuBuffer::destroy)
      .method("isValid", &PhGpuBuffer::isValid)
      .readonly_property("size", &PhGpuBuffer::size);
}
