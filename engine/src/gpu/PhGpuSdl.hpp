#pragma once

// Internal to gpu/: the enum translation between the Ph* GPU vocabulary and
// SDL_GPU. Kept in one header because texture, pipeline and device all need the
// same mapping, and three copies of a switch is three chances to add a format
// to two of them.

#include "gpu/PhGpuTexture.hpp"

#include <cstring>

#include <SDL3/SDL_gpu.h>

// Which GPU `device` is on (PhGpuDevice::adapterId). Invalid on a driver that
// has no need to say, and with an SDL that lacks the engine's patch.
inline PhGpuAdapterId phGpuAdapterIdOf(SDL_GPUDevice *device) {
  PhGpuAdapterId id;
#if defined(SDL_PROP_GPU_DEVICE_VULKAN_DEVICE_UUID_POINTER)
  const SDL_PropertiesID props =
      device ? SDL_GetGPUDeviceProperties(device) : 0;
  const void *deviceUuid = SDL_GetPointerProperty(
      props, SDL_PROP_GPU_DEVICE_VULKAN_DEVICE_UUID_POINTER, nullptr);
  const void *driverUuid = SDL_GetPointerProperty(
      props, SDL_PROP_GPU_DEVICE_VULKAN_DRIVER_UUID_POINTER, nullptr);
  if (deviceUuid && driverUuid) {
    std::memcpy(id.device.data(), deviceUuid, id.device.size());
    std::memcpy(id.driver.data(), driverUuid, id.driver.size());
  }
#else
  (void)device;
#endif
  return id;
}

inline SDL_GPUTextureFormat phToSdlTextureFormat(PhGpuTextureFormat format) {
  switch (format) {
  case PhGpuTextureFormat::R8:
    return SDL_GPU_TEXTUREFORMAT_R8_UNORM;
  case PhGpuTextureFormat::RG8:
    return SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
  case PhGpuTextureFormat::RGBA8:
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  case PhGpuTextureFormat::BGRA8:
    return SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
  case PhGpuTextureFormat::R16:
    return SDL_GPU_TEXTUREFORMAT_R16_UNORM;
  case PhGpuTextureFormat::RG16:
    return SDL_GPU_TEXTUREFORMAT_R16G16_UNORM;
  case PhGpuTextureFormat::RGBA16:
    return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM;
  case PhGpuTextureFormat::R16F:
    return SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
  case PhGpuTextureFormat::RG16F:
    return SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
  case PhGpuTextureFormat::RGBA16F:
    return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
  case PhGpuTextureFormat::R32F:
    return SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
  case PhGpuTextureFormat::RG32F:
    return SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT;
  case PhGpuTextureFormat::RGBA32F:
    return SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
  case PhGpuTextureFormat::D16:
    return SDL_GPU_TEXTUREFORMAT_D16_UNORM;
  case PhGpuTextureFormat::D24S8:
    return SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;
  case PhGpuTextureFormat::D32F:
    return SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
  case PhGpuTextureFormat::D32FS8:
    return SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
  case PhGpuTextureFormat::BC1_RGBA:
    return SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM;
  case PhGpuTextureFormat::BC3_RGBA:
    return SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
  case PhGpuTextureFormat::BC4_R:
    return SDL_GPU_TEXTUREFORMAT_BC4_R_UNORM;
  case PhGpuTextureFormat::BC7_RGBA:
    return SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM;
  case PhGpuTextureFormat::RGB10A2:
    return SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM;
  case PhGpuTextureFormat::BC5_RG:
    return SDL_GPU_TEXTUREFORMAT_BC5_RG_UNORM;
  case PhGpuTextureFormat::BC6H_RGB:
    return SDL_GPU_TEXTUREFORMAT_BC6H_RGB_UFLOAT;
  default:
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  }
}

inline PhGpuTextureFormat phFromSdlTextureFormat(SDL_GPUTextureFormat format) {
  switch (format) {
  case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
    return PhGpuTextureFormat::RGBA8;
  case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM:
    return PhGpuTextureFormat::BGRA8;
  case SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM: // an HDR10 swapchain
    return PhGpuTextureFormat::RGB10A2;
  case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT:
    return PhGpuTextureFormat::RGBA16F;
  default:
    return PhGpuTextureFormat::BGRA8;
  }
}

inline SDL_GPUTextureType phToSdlTextureType(PhGpuTextureType type) {
  switch (type) {
  case PhGpuTextureType::Texture2D:
    return SDL_GPU_TEXTURETYPE_2D;
  case PhGpuTextureType::Texture2DArray:
    return SDL_GPU_TEXTURETYPE_2D_ARRAY;
  case PhGpuTextureType::Texture3D:
    return SDL_GPU_TEXTURETYPE_3D;
  case PhGpuTextureType::Cube:
    return SDL_GPU_TEXTURETYPE_CUBE;
  case PhGpuTextureType::CubeArray:
    return SDL_GPU_TEXTURETYPE_CUBE_ARRAY;
  default:
    return SDL_GPU_TEXTURETYPE_2D;
  }
}

inline SDL_GPUTextureUsageFlags phToSdlTextureUsage(PhGpuTextureUsage usage) {
  SDL_GPUTextureUsageFlags flags = 0;
  if (hasFlag(usage, PhGpuTextureUsage::Sampler)) {
    flags |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
  }
  if (hasFlag(usage, PhGpuTextureUsage::ColorTarget)) {
    flags |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
  }
  if (hasFlag(usage, PhGpuTextureUsage::DepthStencilTarget)) {
    flags |= SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
  }
  if (hasFlag(usage, PhGpuTextureUsage::GraphicsStorage)) {
    flags |= SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ;
  }
  if (hasFlag(usage, PhGpuTextureUsage::ComputeStorageRead)) {
    flags |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_READ;
  }
  if (hasFlag(usage, PhGpuTextureUsage::ComputeStorageWrite)) {
    flags |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
  }
  if (hasFlag(usage, PhGpuTextureUsage::ComputeStorageSimultaneousReadWrite)) {
    flags |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE;
  }
  return flags;
}
