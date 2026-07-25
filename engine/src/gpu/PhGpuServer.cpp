#include "PhGpuServer.hpp"
#include "PhGpuDevice.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <cstdlib>

struct PhGpuServer::Impl {
  std::unique_ptr<PhGpuDevice> device;
  PhGpuSampleCount msaaSampleCount = PhGpuSampleCount::Count1;
  bool initialized = false;
  std::vector<std::function<void()>> deviceTeardownHandlers;
};

namespace {
PhGpuSampleCount queryMsaaSampleCount(PhGpuDevice &device) {
  auto *native = static_cast<SDL_GPUDevice *>(device.nativeDevice());
  // Debug/measurement override: PH_MSAA=1 disables MSAA, =2/=4 requests it.
  if (const char *env = std::getenv("PH_MSAA")) {
    if (env[0] == '1')
      return PhGpuSampleCount::Count1;
  }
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

PhGpuServer::PhGpuServer() : _impl(std::make_unique<Impl>()) {}

PhGpuServer::~PhGpuServer() { finalize(); }

bool PhGpuServer::initialize() {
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

void PhGpuServer::finalize() {
  if (!_impl->initialized)
    return;

  // Let long-lived caches drop their pipelines and shaders while the device can
  // still destroy them.
  for (auto &handler : _impl->deviceTeardownHandlers)
    if (handler)
      handler();
  _impl->deviceTeardownHandlers.clear();

  if (_impl->device) {
    _impl->device->finalize();
    _impl->device.reset();
  }

  _impl->initialized = false;
}

void PhGpuServer::addDeviceTeardownHandler(std::function<void()> handler) {
  if (handler)
    _impl->deviceTeardownHandlers.push_back(std::move(handler));
}

bool PhGpuServer::isInitialized() const { return _impl->initialized; }

PhGpuDevice *PhGpuServer::getDevice() { return _impl->device.get(); }

const PhGpuDevice *PhGpuServer::getDevice() const {
  return _impl->device.get();
}

PhGpuSampleCount PhGpuServer::getMsaaSampleCount() const {
  return _impl->msaaSampleCount;
}

std::mutex &PhGpuServer::renderMutex() {
  static std::mutex mutex;
  return mutex;
}

PH_REGISTRATION {
  PhType<PhGpuServer>("PhGpuServer")
      .module("Phantom.Gpu")
      .constructor<>()
      .base_class<PhObject>()
      .base_class<PhSubsystem>()
      .method("initialize", &PhGpuServer::initialize)
      .method("finalize", &PhGpuServer::finalize)
      .method("isInitialized", &PhGpuServer::isInitialized)
      .method("getMsaaSampleCount", &PhGpuServer::getMsaaSampleCount);
}
