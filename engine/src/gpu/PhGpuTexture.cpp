#include "PhGpuTexture.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <cstring>

namespace {
SDL_GPUTextureType convertTextureType(PhGpuTextureType type) {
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

SDL_GPUTextureFormat convertTextureFormat(PhGpuTextureFormat format) {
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
  default:
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  }
}

SDL_GPUTextureUsageFlags convertTextureUsage(PhGpuTextureUsage usage) {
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
} // namespace

struct PhGpuTexture::Impl {
  SDL_GPUDevice *device = nullptr;
  SDL_GPUTexture *texture = nullptr;
  PhGpuTextureDesc desc;
  // When true the texture is owned elsewhere (e.g. a swapchain image) and must
  // not be released by destroy().
  bool borrowed = false;

  // Cached readback transfer buffer, reused across download() calls and only
  // recreated when the required size changes.
  SDL_GPUTransferBuffer *downloadBuffer = nullptr;
  uint32_t downloadBufferSize = 0;

  // Pipelined (async) readback: a submitted-but-not-yet-waited download from
  // the previous frame. It is fetched at the start of the next download so the
  // CPU never stalls on the GPU within a frame -- the readback overlaps the
  // next frame's work, at the cost of one frame of latency.
  SDL_GPUFence *pendingFence = nullptr;
  void *pendingDest = nullptr;
  uint32_t pendingSize = 0;
};

PhGpuTexture::PhGpuTexture() : _impl(std::make_unique<Impl>()) {}

PhGpuTexture::~PhGpuTexture() { destroy(); }

PhGpuTexture::PhGpuTexture(PhGpuTexture &&) noexcept = default;
PhGpuTexture &PhGpuTexture::operator=(PhGpuTexture &&) noexcept = default;

void PhGpuTexture::destroy() {
  if (_impl->pendingFence && _impl->device) {
    SDL_WaitForGPUFences(_impl->device, true, &_impl->pendingFence, 1);
    SDL_ReleaseGPUFence(_impl->device, _impl->pendingFence);
    _impl->pendingFence = nullptr;
  }
  if (_impl->downloadBuffer && _impl->device) {
    SDL_ReleaseGPUTransferBuffer(_impl->device, _impl->downloadBuffer);
    _impl->downloadBuffer = nullptr;
    _impl->downloadBufferSize = 0;
  }
  if (_impl->texture && _impl->device && !_impl->borrowed) {
    SDL_ReleaseGPUTexture(_impl->device, _impl->texture);
  }
  _impl->texture = nullptr;
  _impl->borrowed = false;
  _impl->device = nullptr;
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

bool PhGpuTexture::create() {
  if (!_impl->device)
    return false;

  if (_impl->texture)
    return false;

  SDL_GPUTextureCreateInfo createInfo{};
  createInfo.type = convertTextureType(_impl->desc.type);
  createInfo.format = convertTextureFormat(_impl->desc.format);
  createInfo.usage = convertTextureUsage(_impl->desc.usage);
  createInfo.width = _impl->desc.width;
  createInfo.height = _impl->desc.height;
  createInfo.layer_count_or_depth = _impl->desc.depthOrLayers;
  createInfo.num_levels = _impl->desc.mipLevels;
  createInfo.sample_count = static_cast<SDL_GPUSampleCount>(
      static_cast<uint8_t>(_impl->desc.sampleCount));

  _impl->texture = SDL_CreateGPUTexture(_impl->device, &createInfo);

  if (!_impl->texture)
    return false;

  return true;
}

void PhGpuTexture::initInternal(void *device, void *texture,
                                const PhGpuTextureDesc &desc) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->texture = static_cast<SDL_GPUTexture *>(texture);
  _impl->desc = desc;
  _impl->borrowed = false;
}

void PhGpuTexture::initBorrowed(void *device, void *texture,
                                const PhGpuTextureDesc &desc) {
  destroy();
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->texture = static_cast<SDL_GPUTexture *>(texture);
  _impl->desc = desc;
  _impl->borrowed = true;
}

bool PhGpuTexture::uploadFromImage(PhGpuCommandBuffer &commandBuffer,
                                   const PhImage &image, bool cycle) {
  if (!_impl->device || !_impl->texture)
    return false;

  if (!commandBuffer.isValid())
    return false;

  if (!image.isValid())
    return false;

  if (static_cast<uint32_t>(image.width()) != _impl->desc.width ||
      static_cast<uint32_t>(image.height()) != _impl->desc.height)
    return false;

  int gpuBytesPerPixel = 4;
  switch (_impl->desc.format) {
  case PhGpuTextureFormat::R8:
    gpuBytesPerPixel = 1;
    break;
  case PhGpuTextureFormat::RG8:
    gpuBytesPerPixel = 2;
    break;
  case PhGpuTextureFormat::RGBA8:
  case PhGpuTextureFormat::BGRA8:
    gpuBytesPerPixel = 4;
    break;
  default:
    break;
  }

  size_t dataSize = image.width() * image.height() * gpuBytesPerPixel;

  auto *sdlCmdBuffer =
      static_cast<SDL_GPUCommandBuffer *>(commandBuffer.nativeCommandBuffer());

  SDL_GPUTransferBufferCreateInfo transferInfo{};
  transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  transferInfo.size = dataSize;

  SDL_GPUTransferBuffer *transferBuffer =
      SDL_CreateGPUTransferBuffer(_impl->device, &transferInfo);

  if (!transferBuffer)
    return false;

  void *mappedData =
      SDL_MapGPUTransferBuffer(_impl->device, transferBuffer, false);
  if (!mappedData) {
    SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);
    return false;
  }

  if (image.format() == PhImage::Format::RGB8 &&
      _impl->desc.format == PhGpuTextureFormat::RGBA8) {
    const uint8_t *src = image.data();
    uint8_t *dst = static_cast<uint8_t *>(mappedData);
    for (int i = 0; i < image.width() * image.height(); ++i) {
      dst[i * 4 + 0] = src[i * 3 + 0];
      dst[i * 4 + 1] = src[i * 3 + 1];
      dst[i * 4 + 2] = src[i * 3 + 2];
      dst[i * 4 + 3] = 255;
    }
  } else {
    std::memcpy(mappedData, image.data(),
                std::min(dataSize, image.totalBytes()));
  }
  SDL_UnmapGPUTransferBuffer(_impl->device, transferBuffer);

  SDL_GPUTextureTransferInfo transferSrc{};
  transferSrc.transfer_buffer = transferBuffer;
  transferSrc.offset = 0;

  SDL_GPUTextureRegion textureRegion{};
  textureRegion.texture = _impl->texture;
  textureRegion.x = 0;
  textureRegion.y = 0;
  textureRegion.z = 0;
  textureRegion.w = _impl->desc.width;
  textureRegion.h = _impl->desc.height;
  textureRegion.d = 1;
  textureRegion.mip_level = 0;
  textureRegion.layer = 0;

  SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(sdlCmdBuffer);
  if (!copyPass) {
    SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);
    return false;
  }

  SDL_UploadToGPUTexture(copyPass, &transferSrc, &textureRegion, cycle);

  SDL_EndGPUCopyPass(copyPass);

  SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);

  return true;
}

bool PhGpuTexture::download(PhGpuCommandBuffer &commandBuffer,
                            void *destination, bool pipelined) {
  if (!_impl->device || !_impl->texture)
    return false;

  if (!commandBuffer.isValid())
    return false;

  auto *sdlCmdBuffer =
      static_cast<SDL_GPUCommandBuffer *>(commandBuffer.nativeCommandBuffer());

  const uint32_t size = _impl->desc.width * _impl->desc.height * 4;

  // Pipelined path: first drain the previous frame's readback (it has had a
  // full frame to finish, so this rarely blocks) into its destination, then
  // reuse the transfer buffer for this frame's copy below.
  bool previousReadbackReady = false;
  if (_impl->pendingFence) {
    SDL_WaitForGPUFences(_impl->device, true, &_impl->pendingFence, 1);
    SDL_ReleaseGPUFence(_impl->device, _impl->pendingFence);
    _impl->pendingFence = nullptr;
    if (_impl->pendingDest && _impl->downloadBuffer) {
      void *mapped =
          SDL_MapGPUTransferBuffer(_impl->device, _impl->downloadBuffer, false);
      if (mapped) {
        std::memcpy(_impl->pendingDest, mapped, _impl->pendingSize);
        SDL_UnmapGPUTransferBuffer(_impl->device, _impl->downloadBuffer);
        previousReadbackReady = true;
      }
    }
    _impl->pendingDest = nullptr;
  }

  // Reuse the cached download buffer; recreate it only when the size changes.
  if (_impl->downloadBuffer && _impl->downloadBufferSize != size) {
    SDL_ReleaseGPUTransferBuffer(_impl->device, _impl->downloadBuffer);
    _impl->downloadBuffer = nullptr;
    _impl->downloadBufferSize = 0;
  }
  if (!_impl->downloadBuffer) {
    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transferInfo.size = size;
    _impl->downloadBuffer =
        SDL_CreateGPUTransferBuffer(_impl->device, &transferInfo);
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
  textureRegion.d = 1;
  textureRegion.mip_level = 0;
  textureRegion.layer = 0;

  SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(sdlCmdBuffer);
  if (!copyPass)
    return false;
  SDL_DownloadFromGPUTexture(copyPass, &textureRegion, &transferDst);
  SDL_EndGPUCopyPass(copyPass);

  SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(sdlCmdBuffer);
  if (!fence)
    return false;
  commandBuffer.invalidate();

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
  SDL_WaitForGPUFences(_impl->device, true, &fence, 1);
  SDL_ReleaseGPUFence(_impl->device, fence);

  void *mapped = SDL_MapGPUTransferBuffer(_impl->device, transferBuffer, false);
  if (!mapped)
    return false;
  std::memcpy(destination, mapped, size);
  SDL_UnmapGPUTransferBuffer(_impl->device, transferBuffer);

  return true;
}

void *PhGpuTexture::nativeTexture() const { return _impl->texture; }

PH_REGISTRATION {
  PhEnum<PhGpuTextureType>("PhGpuTextureType")
      .module("Phantom.Gpu")
      .value("Texture2D", PhGpuTextureType::Texture2D)
      .value("Texture2DArray", PhGpuTextureType::Texture2DArray)
      .value("Texture3D", PhGpuTextureType::Texture3D)
      .value("Cube", PhGpuTextureType::Cube)
      .value("CubeArray", PhGpuTextureType::CubeArray);

  PhEnum<PhGpuTextureFormat>("PhGpuTextureFormat")
      .module("Phantom.Gpu")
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

  PhEnum<PhGpuTextureUsage>("PhGpuTextureUsage")
      .module("Phantom.Gpu")
      .value("None", PhGpuTextureUsage::None)
      .value("Sampler", PhGpuTextureUsage::Sampler)
      .value("ColorTarget", PhGpuTextureUsage::ColorTarget)
      .value("DepthStencilTarget", PhGpuTextureUsage::DepthStencilTarget)
      .value("GraphicsStorage", PhGpuTextureUsage::GraphicsStorage)
      .value("ComputeStorageRead", PhGpuTextureUsage::ComputeStorageRead)
      .value("ComputeStorageWrite", PhGpuTextureUsage::ComputeStorageWrite);

  PhType<PhGpuTexture>("PhGpuTexture")
      .module("Phantom.Gpu")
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
