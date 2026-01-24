#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <memory>

class PhGpuDevice;

// Texture type
enum class PhGpuTextureType : uint8_t {
  Texture2D,
  Texture2DArray,
  Texture3D,
  Cube,
  CubeArray
};

// Texture format
enum class PhGpuTextureFormat : uint8_t {
  Unknown = 0,
  // 8-bit
  R8,
  RG8,
  RGBA8,
  BGRA8,
  // 16-bit
  R16,
  RG16,
  RGBA16,
  // 16-bit float
  R16F,
  RG16F,
  RGBA16F,
  // 32-bit float
  R32F,
  RG32F,
  RGBA32F,
  // Depth/Stencil
  D16,
  D24S8,
  D32F,
  D32FS8
};

// Texture usage flags
enum class PhGpuTextureUsage : uint32_t {
  None = 0,
  Sampler = 1 << 0,
  ColorTarget = 1 << 1,
  DepthStencilTarget = 1 << 2,
  GraphicsStorage = 1 << 3,
  ComputeStorageRead = 1 << 4,
  ComputeStorageWrite = 1 << 5,
  ComputeStorageSimultaneousReadWrite = 1 << 6,
};

inline PhGpuTextureUsage operator|(PhGpuTextureUsage lhs,
                                   PhGpuTextureUsage rhs) {
  return static_cast<PhGpuTextureUsage>(static_cast<uint32_t>(lhs) |
                                        static_cast<uint32_t>(rhs));
}

inline PhGpuTextureUsage operator&(PhGpuTextureUsage lhs,
                                   PhGpuTextureUsage rhs) {
  return static_cast<PhGpuTextureUsage>(static_cast<uint32_t>(lhs) &
                                        static_cast<uint32_t>(rhs));
}

inline bool hasFlag(PhGpuTextureUsage usage, PhGpuTextureUsage flag) {
  return (static_cast<uint32_t>(usage) & static_cast<uint32_t>(flag)) != 0;
}

// Native texture handle type for interop (SDL_GPU supported backends)
enum class PhGpuNativeTextureType : uint8_t {
  Vulkan,
  D3D12,
  Metal
};

// Texture descriptor
struct PhGpuTextureDesc {
  PhGpuTextureType type = PhGpuTextureType::Texture2D;
  PhGpuTextureFormat format = PhGpuTextureFormat::RGBA8;
  PhGpuTextureUsage usage = PhGpuTextureUsage::Sampler;
  uint32_t width = 1;
  uint32_t height = 1;
  uint32_t depthOrLayers = 1;
  uint32_t mipLevels = 1;
  uint32_t sampleCount = 1;
};

class PH_API PhGpuTexture {
  friend class PhGpuDevice;
  friend class PhGpuCommandBuffer;

public:
  PhGpuTexture();
  ~PhGpuTexture();

  PhGpuTexture(PhGpuTexture &&) noexcept;
  PhGpuTexture &operator=(PhGpuTexture &&) noexcept;

  void destroy();

  bool isValid() const;

  PhGpuTextureType type() const;
  PhGpuTextureFormat format() const;
  PhGpuTextureUsage usage() const;
  uint32_t width() const;
  uint32_t height() const;
  uint32_t depthOrLayers() const;
  uint32_t mipLevels() const;
  uint32_t sampleCount() const;

  // Get native texture handle for external interop (Qt RHI, etc.)
  // Returns 0 if not available or not supported for this backend
  uint64_t getNativeHandle(PhGpuNativeTextureType type) const;

private:
  // Internal initialization (called by PhGpuDevice)
  void initInternal(void *device, void *texture, const PhGpuTextureDesc &desc);

  // Initialize from SDL_Texture wrapper (for external texture interop)
  void initFromSdlTexture(void *device, void *sdlTexture, void *gpuTexture,
                          const PhGpuTextureDesc &desc);

  // Native handle access (for internal use)
  void *nativeTexture() const;

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
