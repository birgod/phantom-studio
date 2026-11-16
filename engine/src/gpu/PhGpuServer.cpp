#include "gpu/PhGpuServer.hpp"

#include "core/PhLog.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSettings.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsServer.hpp"

#include <cstdlib>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

struct PhGpuServer::Impl {
  std::unique_ptr<PhGpuDevice> device;
  PhGpuSampleCount msaaSampleCount = PhGpuSampleCount::Count1;
  bool initialized = false;
  std::vector<std::function<void()>> deviceTeardownHandlers;
};

namespace {

bool deviceSupports(SDL_GPUDevice *native, SDL_GPUSampleCount count) {
  return SDL_GPUTextureSupportsSampleCount(
             native, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, count) &&
         SDL_GPUTextureSupportsSampleCount(
             native, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, count);
}

PhGpuSampleCount queryMsaaSampleCount(PhGpuDevice &device) {
  auto *native = static_cast<SDL_GPUDevice *>(device.nativeDevice());

  PhMsaaMode mode = PhMsaaMode::Auto;
  if (const auto *settings = PhSettingsServer::section<PhGpuSettings>())
    mode = settings->msaa;
  // Measurement override, deliberately above the setting: it exists to pin one
  // run without editing anyone's settings.
  if (const char *env = std::getenv("PH_MSAA"); env && env[0] == '1')
    mode = PhMsaaMode::Off;

  if (mode == PhMsaaMode::Off)
    return PhGpuSampleCount::Count1;

  if (mode != PhMsaaMode::Auto) {
    const SDL_GPUSampleCount wanted =
        mode == PhMsaaMode::X2   ? SDL_GPU_SAMPLECOUNT_2
        : mode == PhMsaaMode::X4 ? SDL_GPU_SAMPLECOUNT_4
                                 : SDL_GPU_SAMPLECOUNT_8;
    if (deviceSupports(native, wanted))
      return static_cast<PhGpuSampleCount>(wanted);
    // Asking for more than the device has is not an error worth failing over.
  }

  for (auto count : {SDL_GPU_SAMPLECOUNT_4, SDL_GPU_SAMPLECOUNT_2})
    if (deviceSupports(native, count))
      return static_cast<PhGpuSampleCount>(count);
  return PhGpuSampleCount::Count1;
}

// The graphics API's validation (the Direct3D 12 debug layer), asked for with
// PH_GPU_VALIDATION=1. Off otherwise: it checks every call on the CPU -- the
// Qt side's too, since the layer is the process's -- and it was on for every
// run, shipped builds included, wherever the machine had the layer installed
// (Windows' Graphics Tools). Elsewhere it was asked for and not there. Every
// test executable turns it on (PhTestDirectories.cpp).
bool validationRequested() {
  const char *env = std::getenv("PH_GPU_VALIDATION");
  return env && env[0] == '1';
}

} // namespace

PhGpuServer::PhGpuServer() : _impl(std::make_unique<Impl>()) {}

PhGpuServer::~PhGpuServer() { finalize(); }

bool PhGpuServer::initialize() {
  if (_impl->initialized)
    return false;

  _impl->device = std::make_unique<PhGpuDevice>();

  const bool validation = validationRequested();
  if (!_impl->device->initialize(validation)) {
    _impl->device.reset();
    return false;
  }
  if (validation)
    PH_LOG_INFO("GPU validation requested (PH_GPU_VALIDATION=1)");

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

std::timed_mutex &PhGpuServer::renderMutex() {
  // Immortal, like the object registry's (PhObjectRegistry.cpp). A static is
  // destroyed at exit in the reverse of the order it was first reached in,
  // which puts this one ahead of the engine -- and the engine, going after
  // it, still unloads its scenes under it. What is left of a destroyed mutex
  // can be locked with some C libraries; macOS's refuses, and the process
  // aborted on its way out.
  static auto *mutex = new std::timed_mutex();
  return *mutex;
}

PH_REGISTRATION {
  PhType<PhGpuServer>("GpuServer")
      .module("Gpu")
      .constructor<>()
      .base_class<PhObject>()
      .base_class<PhSubsystem>()
      .method("initialize", &PhGpuServer::initialize)
      .method("finalize", &PhGpuServer::finalize)
      .method("isInitialized", &PhGpuServer::isInitialized)
      .method("getMsaaSampleCount", &PhGpuServer::getMsaaSampleCount);
}
