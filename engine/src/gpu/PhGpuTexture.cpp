#include "gpu/PhGpuTexture.hpp"

#include "core/PhImage.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuMemory.hpp"
#include "gpu/PhGpuMeter.hpp"
#include "gpu/PhGpuSdl.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string_view>
#include <vector>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

// The properties an external texture is described to SDL with come from the
// engine's patch to it (conan/recipes/sdl); an SDL without the patch has none
// of them, and would make an ordinary texture of a request for a shared one.
#if defined(SDL_PROP_GPU_TEXTURE_CREATE_DXGI_SHARED_HANDLE_POINTER)
#define PH_GPU_EXTERNAL_TEXTURES 1
#else
#define PH_GPU_EXTERNAL_TEXTURES 0
#endif

namespace {

#if PH_GPU_EXTERNAL_TEXTURES
// Vulkan memory, as its maker says it was allocated. False when it was
// allocated on another device than `device`: opening it would not fail, it
// would be undefined.
bool setVulkanMemoryProperties(SDL_GPUDevice *device, SDL_PropertiesID props,
                               const PhGpuExternalTexture &external) {
  if (!external.adapter.isValid() ||
      external.adapter != phGpuAdapterIdOf(device)) {
    SDL_SetError("the texture's memory was allocated on another GPU device");
    return false;
  }
  if (external.memorySize > 0) {
    SDL_SetNumberProperty(
        props, SDL_PROP_GPU_TEXTURE_CREATE_VULKAN_EXTERNAL_MEMORY_SIZE_NUMBER,
        static_cast<Sint64>(external.memorySize));
    SDL_SetNumberProperty(
        props, SDL_PROP_GPU_TEXTURE_CREATE_VULKAN_EXTERNAL_MEMORY_TYPE_NUMBER,
        external.memoryType);
  }
  return true;
}
#endif

// Describes `external` to the driver `device` runs on. False when that driver
// cannot open this kind of texture, with SDL's error saying why.
bool setExternalProperties(SDL_GPUDevice *device, SDL_PropertiesID props,
                           const PhGpuExternalTexture &external) {
  SDL_SetError("the GPU driver does not open this kind of shared texture");
#if PH_GPU_EXTERNAL_TEXTURES
  using Kind = PhGpuExternalTexture::Kind;
  const char *driverName = SDL_GetGPUDeviceDriver(device);
  const std::string_view driver = driverName ? driverName : "";
  void *pointer = reinterpret_cast<void *>(external.handle);

  switch (external.kind) {
  case Kind::D3D12Handle:
    if (driver == "direct3d12") {
      SDL_SetPointerProperty(
          props, SDL_PROP_GPU_TEXTURE_CREATE_DXGI_SHARED_HANDLE_POINTER,
          pointer);
      return true;
    }
    if (driver == "vulkan") {
      // VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT
      constexpr Sint64 d3d12Resource = 0x40;
      SDL_SetPointerProperty(
          props,
          SDL_PROP_GPU_TEXTURE_CREATE_VULKAN_EXTERNAL_MEMORY_WIN32_HANDLE_POINTER,
          pointer);
      SDL_SetNumberProperty(
          props,
          SDL_PROP_GPU_TEXTURE_CREATE_VULKAN_EXTERNAL_MEMORY_HANDLE_TYPE_NUMBER,
          d3d12Resource);
      return true;
    }
    return false;
  case Kind::D3D11KeyedMutexHandle:
    if (driver != "direct3d12")
      return false;
    SDL_SetPointerProperty(
        props, SDL_PROP_GPU_TEXTURE_CREATE_DXGI_SHARED_HANDLE_POINTER, pointer);
    SDL_SetBooleanProperty(
        props, SDL_PROP_GPU_TEXTURE_CREATE_DXGI_KEYED_MUTEX_BOOLEAN, true);
    return true;
  case Kind::VulkanWin32Handle:
    if (driver != "vulkan" ||
        !setVulkanMemoryProperties(device, props, external))
      return false;
    SDL_SetPointerProperty(
        props,
        SDL_PROP_GPU_TEXTURE_CREATE_VULKAN_EXTERNAL_MEMORY_WIN32_HANDLE_POINTER,
        pointer);
    return true;
  case Kind::VulkanFd:
    if (driver != "vulkan" ||
        !setVulkanMemoryProperties(device, props, external))
      return false;
    SDL_SetNumberProperty(
        props, SDL_PROP_GPU_TEXTURE_CREATE_VULKAN_EXTERNAL_MEMORY_FD_NUMBER,
        static_cast<Sint64>(external.handle));
    return true;
  case Kind::MetalPixelBuffer:
    if (driver != "metal")
      return false;
    SDL_SetPointerProperty(
        props, SDL_PROP_GPU_TEXTURE_CREATE_PIXELBUFFER_POINTER, pointer);
    return true;
  case Kind::None:
    break;
  }
#else
  (void)device;
  (void)props;
  (void)external;
#endif
  return false;
}

// What a texture takes with all its levels, layers and samples.
uint64_t bytesOf(const SDL_GPUTextureCreateInfo &info) {
  const bool isDeep = info.type == SDL_GPU_TEXTURETYPE_3D;
  uint64_t bytes = 0;
  for (Uint32 level = 0; level < info.num_levels; ++level) {
    const auto halved = [level](Uint32 size) {
      return std::max<Uint32>(1, size >> level);
    };
    bytes += SDL_CalculateGPUTextureFormatSize(
        info.format, halved(info.width), halved(info.height),
        isDeep ? halved(info.layer_count_or_depth) : info.layer_count_or_depth);
  }
  return bytes << static_cast<int>(info.sample_count); // 1, 2, 4 or 8
}

// Gives back a fence a query has found signalled, and forgets it.
//
// ⚠️ Through a wait, though it has signalled. On Direct3D 12, SDL cleans up a
// command buffer -- dropping its hold on every texture it used -- only when a
// submit or a wait finds that buffer's fence signalled. A fence given back is
// reset by the very next submit, before that submit looks: released straight
// after a query, the buffer behind it is never cleaned. Done every frame,
// none ever is, each keeps every texture it drew into, and a cycled one (a
// canvas's) takes a fresh backing every frame -- 6670x1200 ran 11 GB of video
// memory out in seconds and the device was lost. The wait returns at once,
// having cleaned it.
void releaseSignaledFence(SDL_GPUDevice *device, SDL_GPUFence *&fence) {
  SDL_WaitForGPUFences(device, true, &fence, 1);
  SDL_ReleaseGPUFence(device, fence);
  fence = nullptr;
}

} // namespace

bool phIsBlockCompressed(PhGpuTextureFormat format) {
  switch (format) {
  case PhGpuTextureFormat::BC1_RGBA:
  case PhGpuTextureFormat::BC3_RGBA:
  case PhGpuTextureFormat::BC4_R:
  case PhGpuTextureFormat::BC5_RG:
  case PhGpuTextureFormat::BC6H_RGB:
  case PhGpuTextureFormat::BC7_RGBA:
    return true;
  default:
    return false;
  }
}

bool phHoldsLinearLight(PhGpuTextureFormat format) {
  switch (format) {
  case PhGpuTextureFormat::R16F:
  case PhGpuTextureFormat::RG16F:
  case PhGpuTextureFormat::RGBA16F:
  case PhGpuTextureFormat::R32F:
  case PhGpuTextureFormat::RG32F:
  case PhGpuTextureFormat::RGBA32F:
  case PhGpuTextureFormat::BC6H_RGB:
    return true;
  default:
    return false;
  }
}

bool phIsFinerThan8Bits(PhGpuTextureFormat format) {
  switch (format) {
  case PhGpuTextureFormat::R16:
  case PhGpuTextureFormat::RG16:
  case PhGpuTextureFormat::RGBA16:
  case PhGpuTextureFormat::RGB10A2:
    return true;
  default:
    return phHoldsLinearLight(format);
  }
}

uint32_t phTexelBytes(PhGpuTextureFormat format) {
  switch (format) {
  case PhGpuTextureFormat::R8:
    return 1;
  case PhGpuTextureFormat::RG8:
  case PhGpuTextureFormat::R16:
  case PhGpuTextureFormat::R16F:
    return 2;
  case PhGpuTextureFormat::RG16:
  case PhGpuTextureFormat::RG16F:
  case PhGpuTextureFormat::R32F:
    return 4;
  case PhGpuTextureFormat::RGBA16:
  case PhGpuTextureFormat::RGBA16F:
  case PhGpuTextureFormat::RG32F:
    return 8;
  case PhGpuTextureFormat::RGBA32F:
    return 16;
  default:
    return 4;
  }
}

struct PhGpuTexture::Impl {
  std::weak_ptr<SDL_GPUDevice> device;
  SDL_GPUTexture *texture = nullptr;
  PhGpuTextureDesc desc;
  PhGpuMemoryShare memory{PhGpuMemoryShare::Of::Textures};
  // Slices of a level 0 that is copied whole; layers are not that.
  uint32_t depth() const {
    return desc.type == PhGpuTextureType::Texture3D ? desc.depthOrLayers : 1;
  }
  // What level 0 takes in a transfer buffer, or 0 if that is more than one
  // holds.
  uint32_t downloadBytes() const {
    const uint64_t bytes = uint64_t{desc.width} * desc.height * depth() *
                           phTexelBytes(desc.format);
    return bytes <= UINT32_MAX ? static_cast<uint32_t>(bytes) : 0;
  }
  // When true the texture is owned elsewhere (e.g. a swapchain image) and must
  // not be released by destroy().
  bool borrowed = false;
  // What create() opens instead of making a texture (setExternal).
  PhGpuExternalTexture external;
  // The copy that last wrote this texture (copyFrom), until it has run.
  SDL_GPUFence *writeFence = nullptr;

  // Cached readback transfer buffer, reused across download() calls and only
  // recreated when the required size changes.
  SDL_GPUTransferBuffer *downloadBuffer = nullptr;
  uint32_t downloadBufferSize = 0;

  // Upload staging kept for a texture that is uploaded into repeatedly (a video
  // frame, a camera). Creating one per upload is what Direct3D 12 makes
  // expensive: every SDL transfer buffer there is its own committed resource,
  // which cost ~3ms per 1080p frame on average and spiked past 10ms -- inside
  // the render lock, so the whole scene paid for it. A texture uploaded once
  // (a still image) never gets one, so it holds no memory it will not use.
  SDL_GPUTransferBuffer *uploadBuffer = nullptr;
  uint32_t uploadBufferSize = 0;
  bool uploadedBefore = false;

  // Pipelined (async) readback: a submitted-but-not-yet-waited download from
  // the previous frame. It is fetched at the start of the next download so the
  // CPU never stalls on the GPU within a frame -- the readback overlaps the
  // next frame's work, at the cost of one frame of latency.
  SDL_GPUFence *pendingFence = nullptr;
  void *pendingDest = nullptr;
  uint32_t pendingSize = 0;
  // The last pipelined download was dropped because the one before it had not
  // finished: whatever it would have read back will never arrive.
  bool downloadSkipped = false;

  // Borrowed read-back (downloadBorrowed): the same pipeline, except the pixels
  // are left where the GPU put them and a consumer reads them there.
  //
  // A ring, because a slot being read by a consumer cannot be read back into:
  // one is being written, one is waiting for its fence, and a consumer may hold
  // two (the frame it is sending and the newer one queued behind it).
  static constexpr uint32_t kReadbackSlots = 4;
  struct ReadbackSlot {
    SDL_GPUTransferBuffer *buffer = nullptr;
    uint32_t size = 0;
    SDL_GPUFence *fence = nullptr; // the GPU is writing into it
    void *mapped = nullptr;        // a consumer is reading it
  };
  ReadbackSlot readbackSlots[kReadbackSlots];

  // What the texture holds (see PhFrameStamp). Written by the thread that drew
  // into it, read by the one passing it on.
  mutable std::mutex stampMutex;
  PhFrameStamp stamp;
  // Slots with a fence, oldest first: read-backs complete in the order they
  // were encoded, so the oldest is always the next one ready.
  std::vector<uint32_t> readbackInFlight;

  void releaseReadbackSlots() {
    const auto gpu = device.lock();
    for (uint32_t i = 0; i < kReadbackSlots; ++i) {
      auto &slot = readbackSlots[i];
      if (slot.fence && gpu) {
        SDL_WaitForGPUFences(gpu.get(), true, &slot.fence, 1);
        SDL_ReleaseGPUFence(gpu.get(), slot.fence);
        slot.fence = nullptr;
      }
      if (slot.mapped && gpu && slot.buffer) {
        SDL_UnmapGPUTransferBuffer(gpu.get(), slot.buffer);
        slot.mapped = nullptr;
      }
      if (slot.buffer && gpu) {
        SDL_ReleaseGPUTransferBuffer(gpu.get(), slot.buffer);
        slot.buffer = nullptr;
        slot.size = 0;
      }
    }
    readbackInFlight.clear();
  }
};

PhGpuTexture::PhGpuTexture() : _impl(std::make_unique<Impl>()) {}

PhGpuTexture::~PhGpuTexture() { destroy(); }

PhGpuTexture::PhGpuTexture(PhGpuTexture &&) noexcept = default;
PhGpuTexture &PhGpuTexture::operator=(PhGpuTexture &&) noexcept = default;

void PhGpuTexture::destroy() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (_impl->pendingFence && gpu) {
    SDL_WaitForGPUFences(gpu.get(), true, &_impl->pendingFence, 1);
    SDL_ReleaseGPUFence(gpu.get(), _impl->pendingFence);
    _impl->pendingFence = nullptr;
  }
  _impl->releaseReadbackSlots();
  // ⚠️ Waited for, like the read-back's above, and not merely let go of. A
  // fence handed out by a submission is the only thing the command buffer has
  // to tell that it has run: released before it has signalled, it goes back to
  // SDL's pool, is given to the next submission, and from then on answers for
  // the wrong one -- a command buffer is taken to have finished while the GPU
  // is still on it, and its allocator is reset under it. Direct3D 12 removes
  // the device for that.
  waitForWrite();
  if (_impl->downloadBuffer && gpu) {
    SDL_ReleaseGPUTransferBuffer(gpu.get(), _impl->downloadBuffer);
    _impl->downloadBuffer = nullptr;
    _impl->downloadBufferSize = 0;
  }
  if (_impl->uploadBuffer && gpu) {
    SDL_ReleaseGPUTransferBuffer(gpu.get(), _impl->uploadBuffer);
    _impl->uploadBuffer = nullptr;
    _impl->uploadBufferSize = 0;
  }
  _impl->uploadedBefore = false;
  if (_impl->texture && gpu && !_impl->borrowed) {
    SDL_ReleaseGPUTexture(gpu.get(), _impl->texture);
  }
  _impl->texture = nullptr;
  _impl->borrowed = false;
  _impl->memory.set(0);
  _impl->device.reset();
}

bool PhGpuTexture::isValid() const { return _impl->texture != nullptr; }

PhGpuTextureType PhGpuTexture::type() const { return _impl->desc.type; }

PhGpuTextureFormat PhGpuTexture::format() const { return _impl->desc.format; }

PhGpuTextureUsage PhGpuTexture::usage() const { return _impl->desc.usage; }

uint32_t PhGpuTexture::width() const { return _impl->desc.width; }

uint32_t PhGpuTexture::height() const { return _impl->desc.height; }

uint32_t PhGpuTexture::depthOrLayers() const {
  return _impl->desc.depthOrLayers;
}

uint32_t PhGpuTexture::mipLevels() const { return _impl->desc.mipLevels; }

PhGpuSampleCount PhGpuTexture::sampleCount() const {
  return _impl->desc.sampleCount;
}

PhColor PhGpuTexture::clearColor() const { return _impl->desc.clearColor; }

void PhGpuTexture::setFormat(PhGpuTextureFormat format) {
  _impl->desc.format = format;
}

void PhGpuTexture::setSize(uint32_t width, uint32_t height,
                           uint32_t depthOrLayers) {
  _impl->desc.width = width;
  _impl->desc.height = height;
  _impl->desc.depthOrLayers = depthOrLayers;
}

void PhGpuTexture::setUsage(PhGpuTextureUsage usage) {
  _impl->desc.usage = usage;
}

void PhGpuTexture::setType(PhGpuTextureType type) { _impl->desc.type = type; }

void PhGpuTexture::setMipLevels(uint32_t levels) {
  _impl->desc.mipLevels = levels;
}

void PhGpuTexture::setSampleCount(PhGpuSampleCount count) {
  _impl->desc.sampleCount = count;
}

void PhGpuTexture::setClearColor(const PhColor &color) {
  _impl->desc.clearColor = color;
}

void PhGpuTexture::setExternal(const PhGpuExternalTexture &external) {
  _impl->external = external;
}

bool PhGpuTexture::isExternal() const { return _impl->external.isValid(); }

bool PhGpuTexture::supportsExternal() { return PH_GPU_EXTERNAL_TEXTURES != 0; }

bool PhGpuTexture::create() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu)
    return false;

  if (_impl->texture)
    return false;

  SDL_GPUTextureCreateInfo createInfo{};
  createInfo.type = phToSdlTextureType(_impl->desc.type);
  createInfo.format = phToSdlTextureFormat(_impl->desc.format);
  createInfo.usage = phToSdlTextureUsage(_impl->desc.usage);
  createInfo.width = _impl->desc.width;
  createInfo.height = _impl->desc.height;
  createInfo.layer_count_or_depth = _impl->desc.depthOrLayers;
  createInfo.num_levels = _impl->desc.mipLevels;
  createInfo.sample_count = static_cast<SDL_GPUSampleCount>(
      static_cast<uint8_t>(_impl->desc.sampleCount));

  // Only Direct3D 12 reads these; SDL otherwise bakes in zero for every target.
  createInfo.props = SDL_CreateProperties();
  const PhColor &color = _impl->desc.clearColor;
  SDL_SetFloatProperty(createInfo.props,
                       SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_R_FLOAT,
                       color.r);
  SDL_SetFloatProperty(createInfo.props,
                       SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_G_FLOAT,
                       color.g);
  SDL_SetFloatProperty(createInfo.props,
                       SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_B_FLOAT,
                       color.b);
  SDL_SetFloatProperty(createInfo.props,
                       SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_A_FLOAT,
                       color.a);
  SDL_SetFloatProperty(createInfo.props,
                       SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_DEPTH_FLOAT,
                       _impl->desc.clearDepth);

  if (_impl->external.isValid() &&
      !setExternalProperties(gpu.get(), createInfo.props, _impl->external)) {
    SDL_DestroyProperties(createInfo.props);
    return false;
  }

  _impl->texture = SDL_CreateGPUTexture(gpu.get(), &createInfo);
  SDL_DestroyProperties(createInfo.props);

  // Someone else's memory is not counted as ours.
  if (_impl->texture && !_impl->external.isValid())
    _impl->memory.set(bytesOf(createInfo));
  return _impl->texture != nullptr;
}

void PhGpuTexture::initInternal(const std::weak_ptr<SDL_GPUDevice> &device,
                                void *texture, const PhGpuTextureDesc &desc) {
  _impl->device = device;
  _impl->texture = static_cast<SDL_GPUTexture *>(texture);
  _impl->desc = desc;
  _impl->borrowed = false;
}

void PhGpuTexture::initBorrowed(const std::weak_ptr<SDL_GPUDevice> &device,
                                void *texture, const PhGpuTextureDesc &desc) {
  destroy();
  _impl->device = device;
  _impl->texture = static_cast<SDL_GPUTexture *>(texture);
  _impl->desc = desc;
  _impl->borrowed = true;
}

bool PhGpuTexture::uploadFromImage(PhGpuCommandBuffer &commandBuffer,
                                   const PhImage &image, bool cycle,
                                   int plane) {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu || !_impl->texture)
    return false;

  if (!commandBuffer.isValid())
    return false;

  if (!image.isValid())
    return false;

  if (plane < 0 || plane >= phImagePlaneCount(image.format()))
    return false;
  const PhPixelFormat planeFormat = phImagePlaneFormat(image.format(), plane);
  // The plane's own size: a subsampled one (NV12's chroma) is smaller than
  // the image, and the texture it goes into is sized for the plane.
  const int planeWidth =
      phImagePlaneWidth(image.width(), image.format(), plane);
  const int planeHeight =
      phImagePlaneHeight(image.height(), image.format(), plane);

  if (static_cast<uint32_t>(planeWidth) != _impl->desc.width ||
      static_cast<uint32_t>(planeHeight) != _impl->desc.height)
    return false;

  // A block-compressed image is uploaded verbatim: the blocks are what the GPU
  // samples, so there is nothing to widen or convert here.
  const bool blockCompressed = phIsBlockCompressed(planeFormat);
  if (blockCompressed != phIsBlockCompressed(_impl->desc.format))
    return false;

  // A float image goes up as it is, into a texture of the same layout.
  const size_t gpuBytesPerPixel = phTexelBytes(_impl->desc.format);

  // The plane, and what of the image's mipmaps the texture has a level for.
  struct Level {
    const uint8_t *pixels;
    size_t available;
    int width, height;
    size_t offset, size; // in the transfer buffer
  };
  std::vector<Level> levels;
  size_t dataSize = 0;
  const auto addLevel = [&](const PhImage &from, size_t start, int width,
                            int height) {
    // Vulkan copies whole blocks from where a block may begin.
    const size_t offset = (dataSize + 15) / 16 * 16;
    const size_t size =
        blockCompressed
            ? phImageByteSize(width, height, planeFormat)
            : static_cast<size_t>(width) * height * gpuBytesPerPixel;
    levels.push_back({from.data() + start, from.totalBytes() - start, width,
                      height, offset, size});
    dataSize = offset + size;
  };
  addLevel(
      image,
      phImagePlaneOffset(image.width(), image.height(), image.format(), plane),
      planeWidth, planeHeight);
  for (const auto &smaller : image.mipmaps()) {
    if (plane != 0 || levels.size() >= _impl->desc.mipLevels)
      break;
    const Level &before = levels.back();
    if (smaller->format() != image.format() ||
        smaller->width() != std::max(1, before.width / 2) ||
        smaller->height() != std::max(1, before.height / 2))
      return false;
    addLevel(*smaller, 0, smaller->width(), smaller->height());
  }

  auto *sdlCmdBuffer =
      static_cast<SDL_GPUCommandBuffer *>(commandBuffer.nativeCommandBuffer());

  SDL_GPUTransferBufferCreateInfo transferInfo{};
  transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  transferInfo.size = static_cast<uint32_t>(dataSize);

  // A second upload means this texture is streamed into: keep the staging
  // buffer from now on (see Impl::uploadBuffer).
  const bool persistent = _impl->uploadedBefore;
  SDL_GPUTransferBuffer *transferBuffer = nullptr;
  if (persistent) {
    if (_impl->uploadBuffer && _impl->uploadBufferSize != transferInfo.size) {
      SDL_ReleaseGPUTransferBuffer(gpu.get(), _impl->uploadBuffer);
      _impl->uploadBuffer = nullptr;
      _impl->uploadBufferSize = 0;
    }
    if (!_impl->uploadBuffer) {
      _impl->uploadBuffer =
          SDL_CreateGPUTransferBuffer(gpu.get(), &transferInfo);
      _impl->uploadBufferSize = _impl->uploadBuffer ? transferInfo.size : 0;
    }
    transferBuffer = _impl->uploadBuffer;
  } else {
    transferBuffer = SDL_CreateGPUTransferBuffer(gpu.get(), &transferInfo);
  }

  if (!transferBuffer)
    return false;
  // Releases a one-off buffer; the kept one lives until destroy().
  auto releaseTransient = [&] {
    if (!persistent)
      SDL_ReleaseGPUTransferBuffer(gpu.get(), transferBuffer);
  };

  // Cycled when kept: the previous frame's copy may not have run yet, and
  // cycling hands this write a free backing instead of overwriting that one.
  void *mappedData =
      SDL_MapGPUTransferBuffer(gpu.get(), transferBuffer, persistent);
  if (!mappedData) {
    releaseTransient();
    return false;
  }

  for (const Level &level : levels) {
    const uint8_t *src = level.pixels;
    uint8_t *dst = static_cast<uint8_t *>(mappedData) + level.offset;
    if (image.format() == PhImage::Format::RGB8 &&
        _impl->desc.format == PhGpuTextureFormat::RGBA8) {
      for (int i = 0; i < level.width * level.height; ++i) {
        dst[i * 4 + 0] = src[i * 3 + 0];
        dst[i * 4 + 1] = src[i * 3 + 1];
        dst[i * 4 + 2] = src[i * 3 + 2];
        dst[i * 4 + 3] = 255;
      }
    } else if (planeFormat == PhPixelFormat::R8 &&
               _impl->desc.format == PhGpuTextureFormat::RGBA8) {
      for (int i = 0; i < level.width * level.height; ++i) {
        dst[i * 4 + 0] = dst[i * 4 + 1] = dst[i * 4 + 2] = src[i];
        dst[i * 4 + 3] = 255;
      }
    } else {
      std::memcpy(dst, src, std::min(level.size, level.available));
    }
  }
  SDL_UnmapGPUTransferBuffer(gpu.get(), transferBuffer);

  // Direct3D 12 takes whole blocks, also where the last one reaches past a
  // level that is no multiple of four; Vulkan and Metal take the level's size.
  const char *driver = SDL_GetGPUDeviceDriver(gpu.get());
  const bool wholeBlocks =
      blockCompressed && driver && std::string_view(driver) == "direct3d12";

  SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(sdlCmdBuffer);
  if (!copyPass) {
    releaseTransient();
    return false;
  }

  for (size_t i = 0; i < levels.size(); ++i) {
    const Level &level = levels[i];
    SDL_GPUTextureTransferInfo transferSrc{};
    transferSrc.transfer_buffer = transferBuffer;
    transferSrc.offset = static_cast<uint32_t>(level.offset);

    SDL_GPUTextureRegion textureRegion{};
    textureRegion.texture = _impl->texture;
    textureRegion.w = wholeBlocks ? (level.width + 3) / 4 * 4 : level.width;
    textureRegion.h = wholeBlocks ? (level.height + 3) / 4 * 4 : level.height;
    textureRegion.d = 1;
    textureRegion.mip_level = static_cast<uint32_t>(i);
    // One fresh backing for all of them.
    SDL_UploadToGPUTexture(copyPass, &transferSrc, &textureRegion,
                           cycle && i == 0);
  }

  SDL_EndGPUCopyPass(copyPass);

  releaseTransient();
  _impl->uploadedBefore = true;

  return true;
}

bool PhGpuTexture::download(PhGpuCommandBuffer &commandBuffer,
                            void *destination, bool pipelined) {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu || !_impl->texture)
    return false;

  if (!commandBuffer.isValid())
    return false;

  auto *sdlCmdBuffer =
      static_cast<SDL_GPUCommandBuffer *>(commandBuffer.nativeCommandBuffer());

  const uint32_t size = _impl->downloadBytes();
  if (size == 0)
    return false;

  // Pipelined path: first drain the previous frame's readback when it is ready,
  // then reuse the transfer buffer for this frame's copy below. Never wait for
  // it here: a busy GPU must make a preview drop a frame, not stall the scene
  // and every hardware output fed by it.
  bool previousReadbackReady = false;
  _impl->downloadSkipped = false;
  if (_impl->pendingFence) {
    if (pipelined && !SDL_QueryGPUFence(gpu.get(), _impl->pendingFence)) {
      PhGpuMeter::submit(gpu, sdlCmdBuffer);
      commandBuffer.invalidate();
      _impl->downloadSkipped = true;
      return false;
    }
    // Signalled when pipelined (queried above); waited for otherwise.
    releaseSignaledFence(gpu.get(), _impl->pendingFence);
    if (_impl->pendingDest && _impl->downloadBuffer) {
      void *mapped =
          SDL_MapGPUTransferBuffer(gpu.get(), _impl->downloadBuffer, false);
      if (mapped) {
        std::memcpy(_impl->pendingDest, mapped, _impl->pendingSize);
        SDL_UnmapGPUTransferBuffer(gpu.get(), _impl->downloadBuffer);
        previousReadbackReady = true;
      }
    }
    _impl->pendingDest = nullptr;
  }

  // Reuse the cached download buffer; recreate it only when the size changes.
  if (_impl->downloadBuffer && _impl->downloadBufferSize != size) {
    SDL_ReleaseGPUTransferBuffer(gpu.get(), _impl->downloadBuffer);
    _impl->downloadBuffer = nullptr;
    _impl->downloadBufferSize = 0;
  }
  if (!_impl->downloadBuffer) {
    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transferInfo.size = size;
    _impl->downloadBuffer =
        SDL_CreateGPUTransferBuffer(gpu.get(), &transferInfo);
    if (!_impl->downloadBuffer)
      return false;
    _impl->downloadBufferSize = size;
  }
  SDL_GPUTransferBuffer *transferBuffer = _impl->downloadBuffer;

  SDL_GPUTextureTransferInfo transferDst{};
  transferDst.transfer_buffer = transferBuffer;
  transferDst.offset = 0;

  SDL_GPUTextureRegion textureRegion{};
  textureRegion.texture = _impl->texture;
  textureRegion.x = 0;
  textureRegion.y = 0;
  textureRegion.z = 0;
  textureRegion.w = _impl->desc.width;
  textureRegion.h = _impl->desc.height;
  textureRegion.d = _impl->depth();
  textureRegion.mip_level = 0;
  textureRegion.layer = 0;

  SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(sdlCmdBuffer);
  if (!copyPass)
    return false;
  SDL_DownloadFromGPUTexture(copyPass, &textureRegion, &transferDst);
  SDL_EndGPUCopyPass(copyPass);

  SDL_GPUFence *fence = PhGpuMeter::submitWithFence(gpu, sdlCmdBuffer);
  // Submitted either way: it is SDL's again, not this wrapper's to release.
  commandBuffer.invalidate();
  if (!fence)
    return false;

  if (pipelined) {
    // Don't wait: hand the fence forward. The next call drains it (above). The
    // caller's `destination` receives the previous frame's pixels this call.
    // Until the pipeline has a previous result, report that no image is ready
    // so callers do not publish the uninitialized destination.
    _impl->pendingFence = fence;
    _impl->pendingDest = destination;
    _impl->pendingSize = size;
    return previousReadbackReady;
  }

  // Synchronous: wait for just this submission (instead of stalling the whole
  // device) and release it the same call, so SDL can recycle the command
  // buffer.
  SDL_WaitForGPUFences(gpu.get(), true, &fence, 1);
  SDL_ReleaseGPUFence(gpu.get(), fence);

  void *mapped = SDL_MapGPUTransferBuffer(gpu.get(), transferBuffer, false);
  if (!mapped)
    return false;
  std::memcpy(destination, mapped, size);
  SDL_UnmapGPUTransferBuffer(gpu.get(), transferBuffer);

  return true;
}

bool PhGpuTexture::collectPendingDownload() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!_impl->pendingFence || !gpu)
    return false;
  if (!SDL_QueryGPUFence(gpu.get(), _impl->pendingFence))
    return false;
  releaseSignaledFence(gpu.get(), _impl->pendingFence);
  bool copied = false;
  if (_impl->pendingDest && _impl->downloadBuffer) {
    void *mapped =
        SDL_MapGPUTransferBuffer(gpu.get(), _impl->downloadBuffer, false);
    if (mapped) {
      std::memcpy(_impl->pendingDest, mapped, _impl->pendingSize);
      SDL_UnmapGPUTransferBuffer(gpu.get(), _impl->downloadBuffer);
      copied = true;
    }
  }
  _impl->pendingDest = nullptr;
  return copied;
}

bool PhGpuTexture::hasPendingDownload() const {
  return _impl->pendingFence != nullptr;
}

bool PhGpuTexture::lastDownloadSkipped() const {
  return _impl->downloadSkipped;
}

PhGpuTexture::Borrowed
PhGpuTexture::downloadBorrowed(PhGpuCommandBuffer &commandBuffer) {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  Borrowed borrowed;
  if (!gpu || !_impl->texture || !commandBuffer.isValid())
    return borrowed;
  auto *sdlCmdBuffer =
      static_cast<SDL_GPUCommandBuffer *>(commandBuffer.nativeCommandBuffer());
  const uint32_t size = _impl->downloadBytes();
  if (size == 0)
    return borrowed;

  // Take the oldest finished read-back. Do not wait for it: up to three copies
  // can remain in flight, and a slow GPU should shed intermediate frames
  // instead of blocking the main/output thread.
  if (!_impl->readbackInFlight.empty()) {
    const uint32_t ready = _impl->readbackInFlight.front();
    auto &slot = _impl->readbackSlots[ready];
    if (!slot.fence || SDL_QueryGPUFence(gpu.get(), slot.fence)) {
      if (slot.fence)
        releaseSignaledFence(gpu.get(), slot.fence);
      _impl->readbackInFlight.erase(_impl->readbackInFlight.begin());
      slot.mapped = SDL_MapGPUTransferBuffer(gpu.get(), slot.buffer, false);
      if (slot.mapped) {
        borrowed.pixels = static_cast<const uint8_t *>(slot.mapped);
        borrowed.bytes = slot.size;
        borrowed.slot = ready;
      }
    }
  }

  // A slot to write this frame into: not being written, not being read.
  uint32_t free = PhGpuTexture::Impl::kReadbackSlots;
  for (uint32_t i = 0; i < PhGpuTexture::Impl::kReadbackSlots; ++i) {
    const auto &slot = _impl->readbackSlots[i];
    if (!slot.fence && !slot.mapped) {
      free = i;
      break;
    }
  }

  if (free == PhGpuTexture::Impl::kReadbackSlots) {
    // Every slot is spoken for, so nothing new can be read back this frame.
    // The command buffer still carries the caller's rendering, so it is
    // submitted regardless -- dropping it would drop the frame that was drawn.
    PhGpuMeter::submit(gpu, sdlCmdBuffer);
    commandBuffer.invalidate();
    return borrowed;
  }

  auto &slot = _impl->readbackSlots[free];
  if (slot.buffer && slot.size != size) {
    SDL_ReleaseGPUTransferBuffer(gpu.get(), slot.buffer);
    slot.buffer = nullptr;
    slot.size = 0;
  }
  if (!slot.buffer) {
    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transferInfo.size = size;
    slot.buffer = SDL_CreateGPUTransferBuffer(gpu.get(), &transferInfo);
    if (!slot.buffer) {
      PhGpuMeter::submit(gpu, sdlCmdBuffer);
      commandBuffer.invalidate();
      return borrowed;
    }
    slot.size = size;
  }

  SDL_GPUTextureTransferInfo transferDst{};
  transferDst.transfer_buffer = slot.buffer;
  transferDst.offset = 0;

  SDL_GPUTextureRegion textureRegion{};
  textureRegion.texture = _impl->texture;
  textureRegion.w = _impl->desc.width;
  textureRegion.h = _impl->desc.height;
  textureRegion.d = _impl->depth();

  SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(sdlCmdBuffer);
  if (!copyPass) {
    PhGpuMeter::submit(gpu, sdlCmdBuffer);
    commandBuffer.invalidate();
    return borrowed;
  }
  SDL_DownloadFromGPUTexture(copyPass, &textureRegion, &transferDst);
  SDL_EndGPUCopyPass(copyPass);

  SDL_GPUFence *fence = PhGpuMeter::submitWithFence(gpu, sdlCmdBuffer);
  commandBuffer.invalidate();
  if (!fence)
    return borrowed;
  slot.fence = fence;
  _impl->readbackInFlight.push_back(free);
  return borrowed;
}

bool PhGpuTexture::canDownloadBorrowed() const {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu)
    return false;
  for (uint32_t i = 0; i < PhGpuTexture::Impl::kReadbackSlots; ++i) {
    const auto &slot = _impl->readbackSlots[i];
    if ((!slot.fence && !slot.mapped) ||
        (slot.fence && SDL_QueryGPUFence(gpu.get(), slot.fence)))
      return true;
  }
  return false;
}

void PhGpuTexture::releaseBorrowed(uint32_t slot) {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu || slot >= PhGpuTexture::Impl::kReadbackSlots)
    return;
  auto &entry = _impl->readbackSlots[slot];
  if (!entry.mapped || !entry.buffer)
    return;
  // Undone here rather than where the pixels were read: SDL wants the mapping
  // gone before the buffer is used in a copy again, and that copy is encoded on
  // this thread.
  SDL_UnmapGPUTransferBuffer(gpu.get(), entry.buffer);
  entry.mapped = nullptr;
}

bool PhGpuTexture::copyFrom(PhGpuCommandBuffer &commandBuffer,
                            PhGpuTexture &source) {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu || !_impl->texture || !commandBuffer.isValid())
    return false;
  auto *sdlCmdBuffer =
      static_cast<SDL_GPUCommandBuffer *>(commandBuffer.nativeCommandBuffer());

  // The command buffer carries the caller's rendering, so it is submitted
  // whatever becomes of the copy.
  const auto submitWithoutCopy = [&] {
    PhGpuMeter::submit(gpu, sdlCmdBuffer);
    commandBuffer.invalidate();
    return false;
  };

  if (!source.isValid() || source.width() != _impl->desc.width ||
      source.height() != _impl->desc.height ||
      source._impl->depth() != _impl->depth() ||
      source.format() != _impl->desc.format)
    return submitWithoutCopy();

  SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(sdlCmdBuffer);
  if (!copyPass)
    return submitWithoutCopy();

  SDL_GPUTextureLocation from{};
  from.texture = static_cast<SDL_GPUTexture *>(source.nativeTexture());
  SDL_GPUTextureLocation to{};
  to.texture = _impl->texture;
  // Never cycled: an external texture cannot be, and for one of ours the
  // fence is what says the write is done, not a fresh backing.
  SDL_CopyGPUTextureToTexture(copyPass, &from, &to, _impl->desc.width,
                              _impl->desc.height, _impl->depth(), false);
  SDL_EndGPUCopyPass(copyPass);

  return submitWrite(commandBuffer);
}

bool PhGpuTexture::submitWrite(PhGpuCommandBuffer &commandBuffer) {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu || !_impl->texture || !commandBuffer.isValid())
    return false;
  // One write at a time: the fence says when this texture's picture is whole,
  // and there is one of it.
  waitForWrite();

  auto *sdlCmdBuffer =
      static_cast<SDL_GPUCommandBuffer *>(commandBuffer.nativeCommandBuffer());
  _impl->writeFence = PhGpuMeter::submitWithFence(gpu, sdlCmdBuffer);
  commandBuffer.invalidate();
  return _impl->writeFence != nullptr;
}

bool PhGpuTexture::writeFinished() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!_impl->writeFence)
    return true;
  if (!gpu || !SDL_QueryGPUFence(gpu.get(), _impl->writeFence))
    return false;
  releaseSignaledFence(gpu.get(), _impl->writeFence);
  return true;
}

void PhGpuTexture::waitForWrite() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!_impl->writeFence || !gpu)
    return;
  SDL_WaitForGPUFences(gpu.get(), true, &_impl->writeFence, 1);
  SDL_ReleaseGPUFence(gpu.get(), _impl->writeFence);
  _impl->writeFence = nullptr;
}

void *PhGpuTexture::nativeTexture() const { return _impl->texture; }

void PhGpuTexture::setContentStamp(const PhFrameStamp &stamp) {
  std::lock_guard lock(_impl->stampMutex);
  _impl->stamp = stamp;
}

PhFrameStamp PhGpuTexture::contentStamp() const {
  std::lock_guard lock(_impl->stampMutex);
  return _impl->stamp;
}

PH_REGISTRATION {
  PhEnum<PhGpuTextureType>("GpuTextureType")
      .module("Gpu")
      .value("Texture2D", PhGpuTextureType::Texture2D)
      .value("Texture2DArray", PhGpuTextureType::Texture2DArray)
      .value("Texture3D", PhGpuTextureType::Texture3D)
      .value("Cube", PhGpuTextureType::Cube)
      .value("CubeArray", PhGpuTextureType::CubeArray);

  PhEnum<PhGpuSampleCount>("GpuSampleCount")
      .module("Gpu")
      .value("Count1", PhGpuSampleCount::Count1)
      .value("Count2", PhGpuSampleCount::Count2)
      .value("Count4", PhGpuSampleCount::Count4)
      .value("Count8", PhGpuSampleCount::Count8);

  PhEnum<PhGpuTextureFormat>("GpuTextureFormat")
      .module("Gpu")
      .value("Unknown", PhGpuTextureFormat::Unknown)
      .value("R8", PhGpuTextureFormat::R8)
      .value("RG8", PhGpuTextureFormat::RG8)
      .value("RGBA8", PhGpuTextureFormat::RGBA8)
      .value("BGRA8", PhGpuTextureFormat::BGRA8)
      .value("R16F", PhGpuTextureFormat::R16F)
      .value("RG16F", PhGpuTextureFormat::RG16F)
      .value("RGBA16F", PhGpuTextureFormat::RGBA16F)
      .value("R32F", PhGpuTextureFormat::R32F)
      .value("RG32F", PhGpuTextureFormat::RG32F)
      .value("RGBA32F", PhGpuTextureFormat::RGBA32F)
      .value("D16", PhGpuTextureFormat::D16)
      .value("D24S8", PhGpuTextureFormat::D24S8)
      .value("D32F", PhGpuTextureFormat::D32F)
      .value("D32FS8", PhGpuTextureFormat::D32FS8);

  PhEnum<PhGpuTextureUsage>("GpuTextureUsage")
      .module("Gpu")
      .value("None", PhGpuTextureUsage::None)
      .value("Sampler", PhGpuTextureUsage::Sampler)
      .value("ColorTarget", PhGpuTextureUsage::ColorTarget)
      .value("DepthStencilTarget", PhGpuTextureUsage::DepthStencilTarget)
      .value("GraphicsStorage", PhGpuTextureUsage::GraphicsStorage)
      .value("ComputeStorageRead", PhGpuTextureUsage::ComputeStorageRead)
      .value("ComputeStorageWrite", PhGpuTextureUsage::ComputeStorageWrite);

  PhType<PhGpuTexture>("GpuTexture")
      .module("Gpu")
      .constructor<>()
      .method("destroy", &PhGpuTexture::destroy)
      .method("isValid", &PhGpuTexture::isValid)
      .method("type", &PhGpuTexture::type)
      .method("format", &PhGpuTexture::format)
      .method("usage", &PhGpuTexture::usage)
      .method("width", &PhGpuTexture::width)
      .method("height", &PhGpuTexture::height)
      .method("depthOrLayers", &PhGpuTexture::depthOrLayers)
      .method("mipLevels", &PhGpuTexture::mipLevels)
      .method("sampleCount", &PhGpuTexture::sampleCount);
}
