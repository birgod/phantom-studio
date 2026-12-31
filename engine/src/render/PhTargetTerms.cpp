#include "render/PhTargetTerms.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"

#include <atomic>

PhGpuTextureFormat phSignalTargetFormat() {
  constexpr auto kFine = PhGpuTextureFormat::RGBA16;
  constexpr auto kCoarse = PhGpuTextureFormat::RGBA8;
  // Asked of the driver once: a process stays on its GPU.
  static std::atomic known{PhGpuTextureFormat::Unknown};
  if (const auto format = known.load(); format != PhGpuTextureFormat::Unknown)
    return format;
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  const PhGpuDevice *device = server ? server->device() : nullptr;
  if (!device)
    return kCoarse;
  const bool isDrawnInto =
      device->supportsTextureFormat(kFine, PhGpuTextureType::Texture2D,
                                    PhGpuTextureUsage::ColorTarget |
                                        PhGpuTextureUsage::Sampler) &&
      device->supportsSampleCount(kFine, server->msaaSampleCount());
  known = isDrawnInto ? kFine : kCoarse;
  return known;
}
