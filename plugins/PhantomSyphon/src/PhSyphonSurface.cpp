#include "PhSyphonSurface.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>

#include <CoreVideo/CoreVideo.h>

namespace {

PhGpuDevice *engineDevice() {
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  return gs ? gs->getDevice() : nullptr;
}

} // namespace

bool PhSyphonSurface::available() { return unavailableReason().empty(); }

std::string PhSyphonSurface::unavailableReason() {
  if (!PhGpuTexture::supportsExternal())
    return "this build's SDL cannot open shared textures";
  auto *device = engineDevice();
  if (!device)
    return "the GPU is not initialized";
  // An IOSurface is opened by the Metal driver alone: Vulkan through MoltenVK
  // would need it imported another way, which nothing here does.
  const std::string driver = device->getDriverName();
  if (driver != "metal")
    return "it needs the metal GPU driver, and the engine runs " + driver;
  return {};
}

std::unique_ptr<PhGpuTexture> PhSyphonSurface::open(IOSurfaceRef surface,
                                                    PhGpuTextureUsage usage) {
  auto *device = engineDevice();
  if (!device || !surface)
    return nullptr;
  const auto width = static_cast<uint32_t>(IOSurfaceGetWidth(surface));
  const auto height = static_cast<uint32_t>(IOSurfaceGetHeight(surface));
  if (width == 0 || height == 0)
    return nullptr;

  // The engine is handed a surface the way Core Video wraps one. The buffer is
  // not kept by it: the texture holds the surface from here on.
  CVPixelBufferRef buffer = nullptr;
  if (CVPixelBufferCreateWithIOSurface(kCFAllocatorDefault, surface, nullptr,
                                       &buffer) != kCVReturnSuccess ||
      !buffer) {
    PH_LOG_ERROR("PhantomSyphon: could not wrap a {}x{} surface", width,
                 height);
    return nullptr;
  }

  auto texture = device->newTexture();
  texture->setFormat(PhGpuTextureFormat::BGRA8);
  texture->setSize(width, height);
  texture->setUsage(usage);
  texture->setExternal({PhGpuExternalTexture::Kind::MetalPixelBuffer,
                        reinterpret_cast<uintptr_t>(buffer)});
  const bool opened = texture->create();
  CVPixelBufferRelease(buffer);
  if (!opened) {
    PH_LOG_ERROR("PhantomSyphon: the engine could not open a {}x{} surface",
                 width, height);
    return nullptr;
  }
  return texture;
}
