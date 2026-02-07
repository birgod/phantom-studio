#include "PhGpuDevice.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <iostream>

struct PhGpuDevice::Impl {
  SDL_GPUDevice *device = nullptr;
  bool initialized = false;
};

PhGpuDevice::PhGpuDevice() : _impl(std::make_unique<Impl>()) {}

PhGpuDevice::~PhGpuDevice() { finalize(); }

bool PhGpuDevice::initialize(bool enableValidation) {
  if (_impl->initialized) {
    std::cerr << "Error: PhGpuDevice already initialized." << std::endl;
    return false;
  }

  _impl->device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV,
                                      enableValidation, nullptr);

  if (!_impl->device) {
    std::cerr << "Error: Failed to create GPU device: " << SDL_GetError()
              << std::endl;
    return false;
  }

  _impl->initialized = true;

  return true;
}

void PhGpuDevice::finalize() {
  if (!_impl->initialized) {
    return;
  }

  if (_impl->device) {
    SDL_DestroyGPUDevice(_impl->device);
    _impl->device = nullptr;
  }

  _impl->initialized = false;
}

bool PhGpuDevice::isInitialized() const { return _impl->initialized; }

std::string PhGpuDevice::getDeviceName() const {
  if (!_impl->device) {
    return "";
  }
  const char *name = SDL_GetGPUDeviceDriver(_impl->device);
  return name ? name : "";
}

std::string PhGpuDevice::getDriverName() const {
  if (!_impl->device) {
    return "";
  }
  const char *driver = SDL_GetGPUDeviceDriver(_impl->device);
  return driver ? driver : "";
}

std::unique_ptr<PhGpuTexture> PhGpuDevice::newTexture() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }
  auto texture = std::make_unique<PhGpuTexture>();
  // Initialize with device but no texture handle
  texture->initInternal(_impl->device, nullptr, PhGpuTextureDesc{});
  return texture;
}

std::unique_ptr<PhGpuBuffer> PhGpuDevice::newBuffer() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }
  auto buffer = std::make_unique<PhGpuBuffer>();
  buffer->initInternal(_impl->device, nullptr, PhGpuBufferDesc{});
  return buffer;
}

std::unique_ptr<PhGpuShader> PhGpuDevice::newShader() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }
  auto shader = std::make_unique<PhGpuShader>();
  shader->initInternal(_impl->device, nullptr, nullptr);
  return shader;
}

std::unique_ptr<PhGpuPipeline> PhGpuDevice::newPipeline() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }
  auto pipeline = std::make_unique<PhGpuPipeline>();
  pipeline->initInternal(_impl->device, nullptr);
  return pipeline;
}

std::unique_ptr<PhGpuSampler> PhGpuDevice::newSampler() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }
  auto sampler = std::make_unique<PhGpuSampler>();
  sampler->initInternal(_impl->device, nullptr);
  return sampler;
}

std::unique_ptr<PhGpuCommandBuffer> PhGpuDevice::acquireCommandBuffer() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }

  SDL_GPUCommandBuffer *sdlCmdBuffer =
      SDL_AcquireGPUCommandBuffer(_impl->device);
  if (!sdlCmdBuffer) {
    std::cerr << "Error: Failed to acquire command buffer: " << SDL_GetError()
              << std::endl;
    return nullptr;
  }

  auto cmdBuffer = std::make_unique<PhGpuCommandBuffer>();
  cmdBuffer->initInternal(_impl->device, sdlCmdBuffer);

  return cmdBuffer;
}

void *PhGpuDevice::nativeDevice() const { return _impl->device; }

PH_REGISTRATION {
  PhType<PhGpuDevice>("PhGpuDevice")
      .constructor<>()
      .method("initialize", &PhGpuDevice::initialize)
      .method("finalize", &PhGpuDevice::finalize)
      .method("isInitialized", &PhGpuDevice::isInitialized)
      .method("getDeviceName", &PhGpuDevice::getDeviceName)
      .method("getDriverName", &PhGpuDevice::getDriverName);
}
