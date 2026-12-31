#pragma once

#include "core/PhColor.hpp"
#include "core/PhFrameStamp.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <memory>

class PhGpuDevice;
struct SDL_GPUDevice;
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
  BC7_RGBA,
  // 10 bits a colour channel, 2 of alpha, in one 32-bit word (R in bits 0-9).
  // An HDR signal's surface: a PQ or HLG output and an HDR10 swapchain, at
  // the bandwidth of RGBA8.
  RGB10A2,
  // More blocks: two channels, and light (none below 0). New formats go last,
  // so the others keep their numbers.
  BC5_RG,
  BC6H_RGB
};

PH_API bool phIsBlockCompressed(PhGpuTextureFormat format);
// Whether a colour texture of this format holds linear light rather than an
// SDR picture's signal. The engine's rule: a float colour texture is linear
// light (BT.709 primaries, 1.0 reference white, see PhColorSpace), every other
// one is a picture as SDR shows it, 2.2-encoded. A shader reading one picks
// its conversion by this.
PH_API bool phHoldsLinearLight(PhGpuTextureFormat format);
// Whether it has steps between those of 8 bits: what is shown of it there has
// to be dithered (dither.hlsli).
PH_API bool phIsFinerThan8Bits(PhGpuTextureFormat format);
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

// Which GPU a device is on, the same however it is reached: by another device,
// by another instance of the graphics API (see PhGpuDevice::adapterId).
//
// It is what says whether memory one device allocated can be opened by
// another. Direct3D refuses a handle from another adapter by itself. Vulkan
// does not -- opening the memory of another physical device is undefined, not
// an error -- so there whoever shares memory says where it is from
// (PhGpuExternalTexture::adapter), and it is refused here instead.
struct PhGpuAdapterId {
  // Vulkan's deviceUUID and driverUUID. All zero when the device cannot say.
  std::array<uint8_t, 16> device{};
  std::array<uint8_t, 16> driver{};

  bool isValid() const { return *this != PhGpuAdapterId{}; }
  bool operator==(const PhGpuAdapterId &) const = default;
};

// A texture that already exists outside this device -- made by another
// graphics API, or by another device of the same one -- named the way whoever
// made it hands it over (see PhGpuTexture::setExternal).
struct PhGpuExternalTexture {
  enum class Kind : uint8_t {
    None,
    // An NT handle of a texture Direct3D 12 shares
    // (ID3D12Device::CreateSharedHandle). Opened by the Direct3D 12 driver,
    // and by the Vulkan one on Windows.
    D3D12Handle,
    // An NT handle of a texture Direct3D 11 made with
    // D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX. The mutex is taken around every
    // submission that uses the texture, which is all the ordering it needs.
    D3D11KeyedMutexHandle,
    // A file descriptor of the memory a Vulkan image is bound to
    // (vkGetMemoryFdKHR), or the same as a Windows handle
    // (vkGetMemoryWin32HandleKHR). The image has to be made the way SDL makes
    // one for the texture's usage -- see SDL_CreateGPUTexture -- and `adapter`
    // has to say which device allocated the memory.
    VulkanFd,
    VulkanWin32Handle,
    // A CVPixelBufferRef backed by an IOSurface, which is what Metal shares:
    // the memory under a texture, in which each device makes one of its own.
    // Opened by the Metal driver, with the channels this texture's format
    // says -- not the pixel buffer's, which Metal does not look at. Core
    // Video makes no surface of red-first pixels, so an RGBA8 texture is
    // shared in a 32BGRA one, by everyone calling it RGBA8.
    MetalPixelBuffer,
  };
  Kind kind = Kind::None;
  // The handle, descriptor or pointer. Never taken over: it stays the caller's
  // to close, and can be closed as soon as the texture exists.
  uintptr_t handle = 0;

  // Vulkan memory only, which names none of this itself: a handle of it is
  // opened by repeating how the memory was allocated, and repeating it wrong
  // is undefined rather than refused. So its maker says.
  //
  // The device it was allocated on. Required: a texture whose adapter is not
  // the opening device's is not opened.
  PhGpuAdapterId adapter;
  // The size it was allocated with and the index of the memory type it came
  // from, given together. With a size of zero both are taken to be what SDL
  // would have chosen for the image, which holds when the maker chose the same
  // way: what the image requires, from the first device-local type it allows.
  uint64_t memorySize = 0;
  uint32_t memoryType = 0;

  bool isValid() const { return kind != Kind::None; }
  bool operator==(const PhGpuExternalTexture &) const = default;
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
  // Stand for a texture that exists elsewhere instead of making one: create()
  // then opens `external`, and the rest of the configuration describes what
  // it is -- its size, its format, the usage it was made to allow -- rather
  // than what to make. Both sides then use the same memory, with no copy
  // between them.
  //
  // ⚠️ Nothing orders this device's work against the other side's (a keyed
  // mutex apart). Hand the texture over only once the work that drew it has
  // run: copyFrom() and writeFinished() are for exactly that, and
  // PhGpuSharedSwapchain is the protocol built on them.
  void setExternal(const PhGpuExternalTexture &external);
  bool isExternal() const;
  // Whether this build can open external textures at all. It takes an SDL
  // carrying the engine's patch: a system SDL does not.
  static bool supportsExternal();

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

  // Upload texture data from PhImage, and its mipmaps into as many of the
  // levels below as there are of both.
  // Note: This uses the command buffer to upload the data.
  // `cycle` requests a fresh backing so the write does not clobber an in-flight
  // read of this texture (needed when re-uploading without waiting for idle).
  // `plane` selects which plane of a multi-plane image to upload; the texture's
  // format must match that plane's, since a plane is a texture's worth of data
  // and the image is only where several of them happen to be stored together.
  bool uploadFromImage(PhGpuCommandBuffer &commandBuffer, const PhImage &image,
                       bool cycle = false, int plane = 0);

  // Download texture data to CPU memory: level 0, of a 3D texture slice after
  // slice. Submits the command buffer internally.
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

  // Copy `source` -- the same size and format -- into this texture on the GPU,
  // and submit the command buffer. Returns at once: the copy has run when
  // writeFinished() says so.
  //
  // What a texture someone else looks at is drawn with. Rendering into it
  // directly would do, but then every pass of the frame would have to be told
  // it is the target; a copy at the end leaves the renderer as it is, and
  // costs less than a millisecond where a read-back cost several.
  bool copyFrom(PhGpuCommandBuffer &commandBuffer, PhGpuTexture &source);
  // The same for a picture drawn some other way: submit `commandBuffer`, whose
  // commands drew this texture, and keep track of when they have run.
  bool submitWrite(PhGpuCommandBuffer &commandBuffer);
  // Whether the last copyFrom() or submitWrite() has run on the GPU; true when
  // there was none. Never waits.
  bool writeFinished();
  // The same, waiting for it.
  void waitForWrite();

  // Native handle access (for debugging/interop)
  void *nativeTexture() const;

  // When and where what this texture holds was drawn (see PhFrameStamp).
  // Set by whoever draws a picture into it; read by whoever passes the picture
  // on. Any thread.
  void setContentStamp(const PhFrameStamp &stamp);
  PhFrameStamp contentStamp() const;

private:
  // Internal initialization (called by PhGpuDevice)
  void initInternal(const std::weak_ptr<SDL_GPUDevice> &device, void *texture,
                    const PhGpuTextureDesc &desc);
  // Wrap a texture owned elsewhere (e.g. a swapchain texture). destroy() will
  // not release it.
  void initBorrowed(const std::weak_ptr<SDL_GPUDevice> &device, void *texture,
                    const PhGpuTextureDesc &desc);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
