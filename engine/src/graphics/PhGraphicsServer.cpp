#include "PhGraphicsServer.hpp"
#include "PhGpuDevice.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

struct PhGraphicsServer::Impl {
  std::unique_ptr<PhGpuDevice> device;
  PhGpuSampleCount msaaSampleCount = PhGpuSampleCount::Count1;
  bool initialized = false;
};

namespace {
PhGpuSampleCount queryMsaaSampleCount(PhGpuDevice &device) {
  auto *native = static_cast<SDL_GPUDevice *>(device.nativeDevice());
  for (auto count : {SDL_GPU_SAMPLECOUNT_4, SDL_GPU_SAMPLECOUNT_2}) {
    if (SDL_GPUTextureSupportsSampleCount(
            native, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, count) &&
        SDL_GPUTextureSupportsSampleCount(
            native, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, count))
      return static_cast<PhGpuSampleCount>(count);
  }
  return PhGpuSampleCount::Count1;
}
} // namespace

PhGraphicsServer::PhGraphicsServer() : _impl(std::make_unique<Impl>()) {}

PhGraphicsServer::~PhGraphicsServer() { finalize(); }

bool PhGraphicsServer::initialize() {
  if (_impl->initialized)
    return false;

  _impl->device = std::make_unique<PhGpuDevice>();

  if (!_impl->device->initialize(true)) {
    _impl->device.reset();
    return false;
  }

  _impl->msaaSampleCount = queryMsaaSampleCount(*_impl->device);
  _impl->initialized = true;
  return true;
}

void PhGraphicsServer::finalize() {
  if (!_impl->initialized)
    return;

  if (_impl->device) {
    _impl->device->finalize();
    _impl->device.reset();
  }

  _impl->initialized = false;
}

bool PhGraphicsServer::isInitialized() const { return _impl->initialized; }

PhGpuDevice *PhGraphicsServer::getDevice() { return _impl->device.get(); }

const PhGpuDevice *PhGraphicsServer::getDevice() const {
  return _impl->device.get();
}

PhGpuSampleCount PhGraphicsServer::getMsaaSampleCount() const {
  return _impl->msaaSampleCount;
}

PH_REGISTRATION {
  PhType<PhGraphicsServer>("PhGraphicsServer")
      .constructor<>()
      .base_class<PhObject>()
      .base_class<PhSubsystem>()
      .method("initialize", &PhGraphicsServer::initialize)
      .method("finalize", &PhGraphicsServer::finalize)
      .method("isInitialized", &PhGraphicsServer::isInitialized)
      .method("getMsaaSampleCount", &PhGraphicsServer::getMsaaSampleCount);
}
