#include "PhGpuPipeline.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <iostream>

struct PhGpuPipeline::Impl {
  SDL_GPUDevice *device = nullptr;
  SDL_GPUGraphicsPipeline *pipeline = nullptr;
};

PhGpuPipeline::PhGpuPipeline() : _impl(std::make_unique<Impl>()) {}

PhGpuPipeline::~PhGpuPipeline() { destroy(); }

PhGpuPipeline::PhGpuPipeline(PhGpuPipeline &&) noexcept = default;
PhGpuPipeline &PhGpuPipeline::operator=(PhGpuPipeline &&) noexcept = default;

void PhGpuPipeline::destroy() {
  if (_impl->pipeline && _impl->device) {
    SDL_ReleaseGPUGraphicsPipeline(_impl->device, _impl->pipeline);
    _impl->pipeline = nullptr;
  }
  _impl->device = nullptr;
}

bool PhGpuPipeline::isValid() const { return _impl->pipeline != nullptr; }

void PhGpuPipeline::initInternal(void *device, void *pipeline) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->pipeline = static_cast<SDL_GPUGraphicsPipeline *>(pipeline);
}

void *PhGpuPipeline::nativePipeline() const { return _impl->pipeline; }

PH_REGISTRATION {
  PhType<PhGpuPipeline>("PhGpuPipeline")
      .constructor<>()
      .method("destroy", &PhGpuPipeline::destroy)
      .method("isValid", &PhGpuPipeline::isValid);
}
