#include "gpu/PhGpuDevice.hpp"

#include "core/PhLog.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuMeter.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuSdl.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "gpu/PhGpuUploads.hpp"
#include "reflection/PhReflection.hpp"

#include <SDL3/SDL_gpu.h>

#if defined(__APPLE__)
#include <mutex>
#include <string>
#include <string_view>

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_video.h>
#include <objc/runtime.h>

namespace {

// SDL's listener to the Mac's screens stays after its driver for them is gone,
// and takes the displays of the driver after it for the Mac's. They have
// nothing behind them, and reading that ends the process: in the editor, whose
// Qt hands out what the system tells, as soon as the Dock is there. So it
// hears of them only while the driver is the Mac's.
using ScreensChanged = void (*)(id, SEL, id);
ScreensChanged g_screensChanged = nullptr;

void screensChanged(id listener, SEL name, id notification) {
  const char *driver = SDL_GetCurrentVideoDriver();
  if (driver && std::string_view(driver) == "cocoa")
    g_screensChanged(listener, name, notification);
}

void hearOfScreensOnlyFromTheMacsDriver() {
  static std::once_flag once;
  std::call_once(once, [] {
    const Class listener = objc_getClass("SDL3AppDelegate");
    const Method method =
        listener ? class_getInstanceMethod(
                       listener, sel_registerName("screenParametersChanged:"))
                 : nullptr;
    if (!method) {
      PH_LOG_WARN("PhGpuDevice: SDL listens to the screens in another way");
      return;
    }
    g_screensChanged =
        reinterpret_cast<ScreensChanged>(method_getImplementation(method));
    method_setImplementation(method, reinterpret_cast<IMP>(screensChanged));
  });
}

// SDL opens Metal only while its video driver is the Mac's own, though it asks
// nothing of it after: drawing into textures needs no display. So without one
// (PhEngineDisplay::Off, a movie that is rendered) that driver is there for as
// long as the device is opened, and the one that shows nowhere after it again.
class VideoForMetal {
private:
  std::string _driver; // to put back; empty when it was the Mac's all along

  static void turnTo(const char *driver) {
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, driver, SDL_HINT_OVERRIDE);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
      PH_LOG_WARN("PhGpuDevice: SDL's {} driver did not open: {}", driver,
                  SDL_GetError());
  }

public:
  VideoForMetal() {
    const char *now = SDL_GetCurrentVideoDriver();
    if (!now || std::string_view(now) == "cocoa")
      return;
    _driver = now;
    // Whoever listens to events already goes on doing so.
    SDL_InitSubSystem(SDL_INIT_EVENTS);
    // Not in the Dock, and not in front of what is being worked in.
    SDL_SetHintWithPriority(SDL_HINT_MAC_BACKGROUND_APP, "1",
                            SDL_HINT_OVERRIDE);
    hearOfScreensOnlyFromTheMacsDriver();
    turnTo("cocoa");
  }
  ~VideoForMetal() {
    if (_driver.empty())
      return;
    turnTo(_driver.c_str());
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
  }
  VideoForMetal(const VideoForMetal &) = delete;
  VideoForMetal &operator=(const VideoForMetal &) = delete;
};

// Whether a window has something of Metal in it to draw into. Under any other
// driver SDL takes one all the same, hands out a picture with nothing behind
// it, and drawing into that ends the process.
bool windowsShowMetal() {
  const char *driver = SDL_GetCurrentVideoDriver();
  return driver && std::string_view(driver) == "cocoa";
}

} // namespace
#endif

struct PhGpuDevice::Impl {
  SDL_GPUDevice *device = nullptr;
  // The device, owned. Everything made on it holds it weakly (a buffer, a
  // texture can outlive the device: a resource still referred to at shutdown, a
  // cache let go of late, a static destroyed at exit). Each locks it while it
  // releases or creates, so the device cannot go in the middle; once it is
  // gone, the lock finds nothing and there is nothing left to release -- the
  // device took everything made on it.
  std::shared_ptr<SDL_GPUDevice> held;
  bool initialized = false;

  std::weak_ptr<SDL_GPUDevice> ref() const { return held; }
};

PhGpuDevice::PhGpuDevice() : _impl(std::make_unique<Impl>()) {}

PhGpuDevice::~PhGpuDevice() { finalize(); }

bool PhGpuDevice::initialize(bool enableValidation) {
  if (_impl->initialized)
    return false;

#if defined(__APPLE__)
  constexpr SDL_GPUShaderFormat shaderFormats = SDL_GPU_SHADERFORMAT_MSL;
  constexpr const char *driverName = "metal";
#elif defined(_WIN32)
  constexpr SDL_GPUShaderFormat shaderFormats = SDL_GPU_SHADERFORMAT_DXIL;
  constexpr const char *driverName = "direct3d12";
#else
  constexpr SDL_GPUShaderFormat shaderFormats = SDL_GPU_SHADERFORMAT_SPIRV;
  constexpr const char *driverName = nullptr;
#endif

  {
#if defined(__APPLE__)
    const VideoForMetal video;
#endif
    _impl->device =
        SDL_CreateGPUDevice(shaderFormats, enableValidation, driverName);
    if (!_impl->device) {
      PH_LOG_ERROR("SDL_CreateGPUDevice failed for '{}': {}",
                   driverName ? driverName : "default", SDL_GetError());
      return false;
    }
  }

  _impl->held =
      std::shared_ptr<SDL_GPUDevice>(_impl->device, SDL_DestroyGPUDevice);
  _impl->initialized = true;
  PH_LOG_INFO("GPU backend initialized: {} on {}", this->driverName(),
              deviceName());
  return true;
}

void PhGpuDevice::finalize() {
  if (!_impl->initialized)
    return;

  PhGpuMeter::drain();
  // Letting go destroys it, unless something made on it is releasing itself
  // at this very moment: then that finishes first and destroys it on its way
  // out. Either way nothing reaches for it after.
  _impl->device = nullptr;
  _impl->held.reset();

  _impl->initialized = false;
}

bool PhGpuDevice::isInitialized() const { return _impl->initialized; }

std::string PhGpuDevice::deviceName() const {
  if (!_impl->device)
    return "";
  return SDL_GetStringProperty(SDL_GetGPUDeviceProperties(_impl->device),
                               SDL_PROP_GPU_DEVICE_NAME_STRING, "");
}

PhGpuAdapterId PhGpuDevice::adapterId() const {
  return phGpuAdapterIdOf(_impl->device);
}

std::string PhGpuDevice::driverName() const {
  if (!_impl->device)
    return "";
  const char *driver = SDL_GetGPUDeviceDriver(_impl->device);
  return driver ? driver : "";
}

std::unique_ptr<PhGpuTexture> PhGpuDevice::newTexture() {
  if (!_impl->device)
    return nullptr;
  auto texture = std::make_unique<PhGpuTexture>();
  texture->initInternal(_impl->ref(), nullptr, PhGpuTextureDesc{});
  return texture;
}

std::unique_ptr<PhGpuBuffer> PhGpuDevice::newBuffer() {
  if (!_impl->device)
    return nullptr;
  auto buffer = std::make_unique<PhGpuBuffer>();
  buffer->initInternal(_impl->ref(), nullptr, PhGpuBufferDesc{});
  return buffer;
}

std::unique_ptr<PhGpuUploads> PhGpuDevice::newUploads() {
  if (!_impl->device)
    return nullptr;
  auto uploads = std::make_unique<PhGpuUploads>();
  uploads->initInternal(_impl->ref());
  return uploads;
}

std::unique_ptr<PhGpuShader> PhGpuDevice::newShader() {
  if (!_impl->device)
    return nullptr;
  auto shader = std::make_unique<PhGpuShader>();
  shader->initInternal(_impl->ref(), nullptr, nullptr);
  return shader;
}

std::unique_ptr<PhGpuPipeline> PhGpuDevice::newPipeline() {
  if (!_impl->device)
    return nullptr;
  auto pipeline = std::make_unique<PhGpuPipeline>();
  pipeline->initInternal(_impl->ref(), nullptr);
  return pipeline;
}

std::unique_ptr<PhGpuComputePipeline> PhGpuDevice::newComputePipeline() {
  if (!_impl->device)
    return nullptr;
  auto pipeline = std::make_unique<PhGpuComputePipeline>();
  pipeline->initInternal(_impl->ref());
  return pipeline;
}

std::unique_ptr<PhGpuSampler> PhGpuDevice::newSampler() {
  if (!_impl->device)
    return nullptr;
  auto sampler = std::make_unique<PhGpuSampler>();
  sampler->initInternal(_impl->ref(), nullptr);
  return sampler;
}

std::unique_ptr<PhGpuCommandBuffer> PhGpuDevice::acquireCommandBuffer() {
  if (!_impl->device)
    return nullptr;

  SDL_GPUCommandBuffer *sdlCmdBuffer =
      SDL_AcquireGPUCommandBuffer(_impl->device);
  if (!sdlCmdBuffer)
    return nullptr;

  auto cmdBuffer = std::make_unique<PhGpuCommandBuffer>();
  cmdBuffer->initInternal(_impl->ref(), sdlCmdBuffer);

  return cmdBuffer;
}

bool PhGpuDevice::claimWindow(void *nativeWindow) {
  if (!_impl->device || !nativeWindow)
    return false;
#if defined(__APPLE__)
  if (!windowsShowMetal()) {
    static std::once_flag told;
    std::call_once(told, [] {
      PH_LOG_WARN("PhGpuDevice: there is no display, so no window opens");
    });
    return false;
  }
#endif
  if (!SDL_ClaimWindowForGPUDevice(_impl->device,
                                   static_cast<SDL_Window *>(nativeWindow))) {
    PH_LOG_ERROR("SDL_ClaimWindowForGPUDevice failed: {}", SDL_GetError());
    return false;
  }
  return true;
}

void PhGpuDevice::releaseWindow(void *nativeWindow) {
  if (!_impl->device || !nativeWindow)
    return;
  SDL_ReleaseWindowFromGPUDevice(_impl->device,
                                 static_cast<SDL_Window *>(nativeWindow));
}

namespace {

SDL_GPUPresentMode sdlPresentMode(PhGpuDevice::PresentMode mode) {
  switch (mode) {
  case PhGpuDevice::PresentMode::Mailbox:
    return SDL_GPU_PRESENTMODE_MAILBOX;
  case PhGpuDevice::PresentMode::Immediate:
    return SDL_GPU_PRESENTMODE_IMMEDIATE;
  default:
    return SDL_GPU_PRESENTMODE_VSYNC;
  }
}

SDL_GPUSwapchainComposition
sdlSwapchainComposition(PhGpuDevice::SwapchainColor color) {
  return color == PhGpuDevice::SwapchainColor::Hdr10
             ? SDL_GPU_SWAPCHAINCOMPOSITION_HDR10_ST2084
             : SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
}

} // namespace

bool PhGpuDevice::setSwapchainPresentMode(void *nativeWindow,
                                          PresentMode mode) {
  return setSwapchainParameters(nativeWindow, SwapchainColor::Sdr, mode);
}

bool PhGpuDevice::supportsSwapchainColor(void *nativeWindow,
                                         SwapchainColor color) const {
  if (!_impl->device || !nativeWindow)
    return false;
  return SDL_WindowSupportsGPUSwapchainComposition(
      _impl->device, static_cast<SDL_Window *>(nativeWindow),
      sdlSwapchainComposition(color));
}

bool PhGpuDevice::setSwapchainParameters(void *nativeWindow,
                                         SwapchainColor color,
                                         PresentMode mode) {
  if (!_impl->device || !nativeWindow)
    return false;
  auto *window = static_cast<SDL_Window *>(nativeWindow);
  const SDL_GPUPresentMode sdlMode = sdlPresentMode(mode);
  const SDL_GPUSwapchainComposition composition =
      sdlSwapchainComposition(color);
  if (!SDL_WindowSupportsGPUPresentMode(_impl->device, window, sdlMode) ||
      !SDL_WindowSupportsGPUSwapchainComposition(_impl->device, window,
                                                 composition))
    return false;
  return SDL_SetGPUSwapchainParameters(_impl->device, window, composition,
                                       sdlMode);
}

PhGpuTextureFormat
PhGpuDevice::getSwapchainTextureFormat(void *nativeWindow) const {
  if (!_impl->device || !nativeWindow)
    return PhGpuTextureFormat::Unknown;
  return phFromSdlTextureFormat(SDL_GetGPUSwapchainTextureFormat(
      _impl->device, static_cast<SDL_Window *>(nativeWindow)));
}

bool PhGpuDevice::supportsTextureFormat(PhGpuTextureFormat format,
                                        PhGpuTextureType type,
                                        PhGpuTextureUsage usage) const {
  if (!_impl->device || format == PhGpuTextureFormat::Unknown)
    return false;
  return SDL_GPUTextureSupportsFormat(
      _impl->device, phToSdlTextureFormat(format), phToSdlTextureType(type),
      phToSdlTextureUsage(usage));
}

bool PhGpuDevice::supportsSampleCount(PhGpuTextureFormat format,
                                      PhGpuSampleCount count) const {
  if (count == PhGpuSampleCount::Count1)
    return true;
  if (!_impl->device || format == PhGpuTextureFormat::Unknown)
    return false;
  return SDL_GPUTextureSupportsSampleCount(
      _impl->device, phToSdlTextureFormat(format),
      static_cast<SDL_GPUSampleCount>(static_cast<uint8_t>(count)));
}

void *PhGpuDevice::nativeDevice() const { return _impl->device; }

PH_REGISTRATION {
  PhType<PhGpuDevice>("GpuDevice")
      .module("Gpu")
      .constructor<>()
      .method("initialize", &PhGpuDevice::initialize)
      .method("finalize", &PhGpuDevice::finalize)
      .method("isInitialized", &PhGpuDevice::isInitialized)
      .method("deviceName", &PhGpuDevice::deviceName)
      .method("driverName", &PhGpuDevice::driverName);
}
