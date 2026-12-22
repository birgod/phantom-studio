#include "gpu/PhGpuServer.hpp"

#include "core/PhLog.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSettings.hpp"
#include "os/PhEnvironment.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsServer.hpp"

#include <mutex>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

struct PhGpuServer::Impl {
  std::unique_ptr<PhGpuDevice> device;
  PhGpuSampleCount msaaSampleCount = PhGpuSampleCount::Count1;
  bool initialized = false;
  PhEngineGpu requirement = PhEngineGpu::Optional;
  bool validation = false;
  // Added from any thread that makes the first of what a cache holds.
  std::mutex teardownMutex;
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
  if (PhEnvironment::get("PH_MSAA").value_or("").starts_with('1'))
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

} // namespace

PhGpuServer::PhGpuServer(const PhEngineConfig &config)
    : _impl(std::make_unique<Impl>()) {
  _impl->requirement = config.gpu;
  _impl->validation = config.gpuValidation;
}

PhGpuServer::~PhGpuServer() { finalize(); }

bool PhGpuServer::initialize() {
  if (_impl->initialized)
    return false;

  if (_impl->requirement == PhEngineGpu::Off) {
    PH_LOG_INFO("PhGpuServer: off; scenes step and nothing draws");
    _impl->initialized = true;
    return true;
  }

  // Off everywhere unless asked for: it checks every call on the CPU -- the Qt
  // side's too, since the layer is the process's. Every test executable asks
  // (PhTestDirectories.cpp).
  _impl->device = std::make_unique<PhGpuDevice>();
  if (!_impl->device->initialize(_impl->validation)) {
    _impl->device.reset();
    if (_impl->requirement == PhEngineGpu::Required)
      return false;
    PH_LOG_WARN("PhGpuServer: no GPU; scenes step and nothing draws");
    _impl->initialized = true;
    return true;
  }
  if (_impl->validation)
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
  // Not under the lock: a handler takes its cache's own, which a thread adding
  // one holds already.
  std::vector<std::function<void()>> handlers;
  {
    std::lock_guard lock(_impl->teardownMutex);
    handlers.swap(_impl->deviceTeardownHandlers);
  }
  for (auto &handler : handlers)
    handler();

  if (_impl->device) {
    _impl->device->finalize();
    _impl->device.reset();
  }

  _impl->initialized = false;
}

void PhGpuServer::addDeviceTeardownHandler(std::function<void()> handler) {
  if (!handler)
    return;
  std::lock_guard lock(_impl->teardownMutex);
  _impl->deviceTeardownHandlers.push_back(std::move(handler));
}

bool PhGpuServer::isInitialized() const { return _impl->initialized; }

PhGpuDevice *PhGpuServer::device() { return _impl->device.get(); }

const PhGpuDevice *PhGpuServer::device() const { return _impl->device.get(); }

PhGpuSampleCount PhGpuServer::msaaSampleCount() const {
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
      .base<PhSubsystem>()
      .method("initialize", &PhGpuServer::initialize)
      .method("finalize", &PhGpuServer::finalize)
      .method("isInitialized", &PhGpuServer::isInitialized)
      .method("msaaSampleCount", &PhGpuServer::msaaSampleCount);
}
