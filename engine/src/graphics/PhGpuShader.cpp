#include "PhGpuShader.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <iostream>

struct PhGpuShader::Impl {
  SDL_GPUDevice *device = nullptr;
  SDL_GPUShader *vertexShader = nullptr;
  SDL_GPUShader *fragmentShader = nullptr;
};

PhGpuShader::PhGpuShader() : _impl(std::make_unique<Impl>()) {}

PhGpuShader::~PhGpuShader() { destroy(); }

PhGpuShader::PhGpuShader(PhGpuShader &&) noexcept = default;
PhGpuShader &PhGpuShader::operator=(PhGpuShader &&) noexcept = default;

void PhGpuShader::destroy() {
  if (_impl->device) {
    if (_impl->vertexShader) {
      SDL_ReleaseGPUShader(_impl->device, _impl->vertexShader);
      _impl->vertexShader = nullptr;
    }
    if (_impl->fragmentShader) {
      SDL_ReleaseGPUShader(_impl->device, _impl->fragmentShader);
      _impl->fragmentShader = nullptr;
    }
  }
  _impl->device = nullptr;
}

bool PhGpuShader::isValid() const {
  return _impl->vertexShader != nullptr && _impl->fragmentShader != nullptr;
}

bool PhGpuShader::hasStage(PhGpuShaderStage stage) const {
  switch (stage) {
  case PhGpuShaderStage::Vertex:
    return _impl->vertexShader != nullptr;
  case PhGpuShaderStage::Fragment:
    return _impl->fragmentShader != nullptr;
  case PhGpuShaderStage::Compute:
    return false; // Not yet supported
  default:
    return false;
  }
}

void PhGpuShader::initInternal(void *device, void *vertexShader,
                                void *fragmentShader) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->vertexShader = static_cast<SDL_GPUShader *>(vertexShader);
  _impl->fragmentShader = static_cast<SDL_GPUShader *>(fragmentShader);
}

void *PhGpuShader::nativeVertexShader() const { return _impl->vertexShader; }

void *PhGpuShader::nativeFragmentShader() const {
  return _impl->fragmentShader;
}

PH_REGISTRATION {
  PhType<PhGpuShader>("PhGpuShader")
      .constructor<>()
      .method("destroy", &PhGpuShader::destroy)
      .method("isValid", &PhGpuShader::isValid);
}
