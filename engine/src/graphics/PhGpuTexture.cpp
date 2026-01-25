#include "PhGpuTexture.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_render.h>

struct PhGpuTexture::Impl {
  SDL_GPUDevice *device = nullptr;
  SDL_GPUTexture *texture = nullptr;
  SDL_Texture *sdlTexture = nullptr; // For external texture interop
  PhGpuTextureDesc desc;
  bool ownsTexture = true; // false if wrapping external texture
};

PhGpuTexture::PhGpuTexture() : _impl(std::make_unique<Impl>()) {}

PhGpuTexture::~PhGpuTexture() { destroy(); }

PhGpuTexture::PhGpuTexture(PhGpuTexture &&) noexcept = default;
PhGpuTexture &PhGpuTexture::operator=(PhGpuTexture &&) noexcept = default;

void PhGpuTexture::destroy() {
  // If we have an SDL_Texture wrapper, destroy it (this releases the GPU texture)
  if (_impl->sdlTexture) {
    SDL_DestroyTexture(_impl->sdlTexture);
    _impl->sdlTexture = nullptr;
    _impl->texture = nullptr; // GPU texture is owned by SDL_Texture
  } else if (_impl->texture && _impl->device && _impl->ownsTexture) {
    SDL_ReleaseGPUTexture(_impl->device, _impl->texture);
    _impl->texture = nullptr;
  }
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

uint32_t PhGpuTexture::sampleCount() const { return _impl->desc.sampleCount; }

uint64_t PhGpuTexture::getNativeHandle(PhGpuNativeTextureType type) const {
  if (!_impl->sdlTexture) {
    // Native handle extraction requires SDL_Texture wrapper
    std::cerr << "Error: getNativeHandle called but sdlTexture is null" << std::endl;
    return 0;
  }

  SDL_PropertiesID props = SDL_GetTextureProperties(_impl->sdlTexture);
  if (!props) {
    std::cerr << "Error: Failed to get texture properties" << std::endl;
    return 0;
  }

  uint64_t handle = 0;
  switch (type) {
  case PhGpuNativeTextureType::Vulkan:
    handle = static_cast<uint64_t>(
        SDL_GetNumberProperty(props, SDL_PROP_TEXTURE_VULKAN_TEXTURE_NUMBER, 0));
    std::cout << "Vulkan VkImage handle: 0x" << std::hex << handle << std::dec << std::endl;
    return handle;
  case PhGpuNativeTextureType::D3D12:
    handle = reinterpret_cast<uint64_t>(SDL_GetPointerProperty(
        props, SDL_PROP_TEXTURE_D3D12_TEXTURE_POINTER, nullptr));
    std::cout << "D3D12 texture handle: 0x" << std::hex << handle << std::dec << std::endl;
    return handle;
  case PhGpuNativeTextureType::Metal:
    // Metal texture handle extraction is not supported in SDL3
    std::cerr << "Error: Metal texture handle extraction not supported" << std::endl;
    return 0;
  }

  return 0;
}

void PhGpuTexture::initInternal(void *device, void *texture,
                                const PhGpuTextureDesc &desc) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->texture = static_cast<SDL_GPUTexture *>(texture);
  _impl->desc = desc;
  _impl->ownsTexture = true;
}

void PhGpuTexture::initFromSdlTexture(void *device, void *sdlTexture,
                                      void *gpuTexture,
                                      const PhGpuTextureDesc &desc) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->sdlTexture = static_cast<SDL_Texture *>(sdlTexture);
  _impl->texture = static_cast<SDL_GPUTexture *>(gpuTexture);
  _impl->desc = desc;
  _impl->ownsTexture = false; // SDL_Texture owns the GPU texture
}

void *PhGpuTexture::nativeTexture() const { return _impl->texture; }

PH_REGISTRATION {
  PhEnum<PhGpuTextureType>("PhGpuTextureType")
      .value("Texture2D", PhGpuTextureType::Texture2D)
      .value("Texture2DArray", PhGpuTextureType::Texture2DArray)
      .value("Texture3D", PhGpuTextureType::Texture3D)
      .value("Cube", PhGpuTextureType::Cube)
      .value("CubeArray", PhGpuTextureType::CubeArray);

  PhEnum<PhGpuTextureFormat>("PhGpuTextureFormat")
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
      .value("None", PhGpuTextureUsage::None)
      .value("Sampler", PhGpuTextureUsage::Sampler)
      .value("ColorTarget", PhGpuTextureUsage::ColorTarget)
      .value("DepthStencilTarget", PhGpuTextureUsage::DepthStencilTarget)
      .value("GraphicsStorage", PhGpuTextureUsage::GraphicsStorage)
      .value("ComputeStorageRead", PhGpuTextureUsage::ComputeStorageRead)
      .value("ComputeStorageWrite", PhGpuTextureUsage::ComputeStorageWrite);

  PhType<PhGpuTexture>("PhGpuTexture")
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
