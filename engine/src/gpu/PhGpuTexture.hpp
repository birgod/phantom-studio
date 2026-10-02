#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhFrameStamp.hpp"
#include <cstdint>
#include <memory>

class PhGpuDevice;
class PhGpuCommandBuffer;
class PhImage;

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
  D32FS8,
  // Block-compressed, 4x4 blocks. Support is not universal -- ask
  // PhGpuDevice::supportsTextureFormat() before creating one.
  BC1_RGBA,
  BC3_RGBA,
  BC4_R,
  BC7_RGBA
};

PH_API bool phIsBlockCompressed(PhGpuTextureFormat format);
// Bytes one texel of an uncompressed colour format takes; what a download
// lays out per pixel.
PH_API uint32_t phTexelBytes(PhGpuTextureFormat format);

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

// Sample count for MSAA (maps to SDL_GPUSampleCount enum values)
enum class PhGpuSampleCount : uint8_t {
  Count1 = 0, // No multisampling (SDL_GPU_SAMPLECOUNT_1)
  Count2 = 1, // MSAA 2x (SDL_GPU_SAMPLECOUNT_2)
  Count4 = 2, // MSAA 4x (SDL_GPU_SAMPLECOUNT_4)
  Count8 = 3  // MSAA 8x (SDL_GPU_SAMPLECOUNT_8)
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
  PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1;
  // What a render pass clears this target to. Direct3D 12 bakes it into the
  // resource: clearing to anything else still works but is slower, and the
  // debug layer warns about it on every clear. The defaults are what a pass
  // clears to when it sets nothing (PhGpuColorTargetInfo and
  // PhGpuDepthStencilTargetInfo).
  PhColor clearColor;
  float clearDepth = 1.0f;
};

class PH_API PhGpuTexture {
  friend class PhGpuDevice;
  friend class PhGpuCommandBuffer;

public:
  PhGpuTexture();
  ~PhGpuTexture();

  PhGpuTexture(PhGpuTexture &&) noexcept;
  PhGpuTexture &operator=(PhGpuTexture &&) noexcept;

  // Configuration (call before create())
  void setFormat(PhGpuTextureFormat format);
  void setSize(uint32_t width, uint32_t height, uint32_t depthOrLayers = 1);
  void setUsage(PhGpuTextureUsage usage);
  void setType(PhGpuTextureType type);
  void setMipLevels(uint32_t levels);
  void setSampleCount(PhGpuSampleCount count);
  void setClearColor(const PhColor &color);

  // Create texture using the current configuration
  bool create();

  void destroy();

  bool isValid() const;

  PhGpuTextureType type() const;
  PhGpuTextureFormat format() const;
  PhGpuTextureUsage usage() const;
  uint32_t width() const;
  uint32_t height() const;
  uint32_t depthOrLayers() const;
  uint32_t mipLevels() const;
  PhGpuSampleCount sampleCount() const;
  PhColor clearColor() const;

  // Upload texture data from PhImage.
  // Note: This uses the command buffer to upload the data.
  // `cycle` requests a fresh backing so the write does not clobber an in-flight
  // read of this texture (needed when re-uploading without waiting for idle).
  // `plane` selects which plane of a multi-plane image to upload; the texture's
  // format must match that plane's, since a plane is a texture's worth of data
  // and the image is only where several of them happen to be stored together.
  bool uploadFromImage(PhGpuCommandBuffer &commandBuffer, const PhImage &image,
                       bool cycle = false, int plane = 0);

  // Download texture data to CPU memory. Submits the command buffer internally.
  // pipelined=false waits for completion, so `destination` holds this frame's
  // pixels on return (one-shot renders: thumbnails, previews). pipelined=true
  // instead fetches the previous call's result into `destination` and issues
  // this one without waiting -- the readback overlaps the next frame, so a
  // steady per-frame viewport never stalls on the GPU (at one frame of
  // latency). It returns false while the pipeline is priming and no previous
  // image is available yet.
  bool download(PhGpuCommandBuffer &commandBuffer, void *destination,
                bool pipelined = false);

  // The pipelined read-back's other half, without starting another: if the
  // last download(pipelined) has finished on the GPU, copy it into the
  // destination that call was given and return true. Never waits; false when
  // nothing is pending or it is not done yet. Lets a view that stopped
  // rendering still show the last frame it issued.
  bool collectPendingDownload();
  bool hasPendingDownload() const;
  // The last download(pipelined) was dropped -- the one before it was still
  // in flight -- so what it would have read back never arrives. A caller that
  // renders only on change has to render again to show it.
  bool lastDownloadSkipped() const;

  // The same pipelined read-back without the copy: the pixels stay in the
  // transfer buffer the GPU wrote them into, and the caller reads them there.
  //
  // Worth it because that copy is not small -- 8.3 MB at 1080p, measured at
  // 1.3-1.8 ms -- and it was being paid on the thread that also runs the UI.
  // Reading the mapped memory is no slower than reading ordinary heap
  // (measured: same GB/s), so whoever consumes the frame can just read it here
  // and the copy disappears from the pipeline rather than moving.
  //
  // ⚠️ **Release every borrow.** A slot still held cannot be read back into, so
  // holding them all stops new frames: an invalid return means exactly that,
  // and skipping the frame is the answer.
  //
  // ⚠️ **Both calls belong on the thread that owns the GPU.** The pixels may be
  // read from any thread, but the mapping is made and undone here.
  struct Borrowed {
    const uint8_t *pixels = nullptr;
    size_t bytes = 0;
    uint32_t slot = 0;
    bool isValid() const { return pixels != nullptr; }
  };
  Borrowed downloadBorrowed(PhGpuCommandBuffer &commandBuffer);
  void releaseBorrowed(uint32_t slot);
  // Whether a read-back could be started at all, so a caller that is behind can
  // skip compositing a frame it would not be able to take.
  bool canDownloadBorrowed() const;

  // Native handle access (for debugging/interop)
  void *nativeTexture() const;

  // When and where what this texture holds was drawn (see PhFrameStamp).
  // Set by whoever draws a picture into it; read by whoever passes the picture
  // on. Any thread.
  void setContentStamp(const PhFrameStamp &stamp);
  PhFrameStamp contentStamp() const;

private:
  // Internal initialization (called by PhGpuDevice)
  void initInternal(void *device, void *texture, const PhGpuTextureDesc &desc);
  // Wrap a texture owned elsewhere (e.g. a swapchain texture). destroy() will
  // not release it.
  void initBorrowed(void *device, void *texture, const PhGpuTextureDesc &desc);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
