#include "gpu/PhGpuSampler.hpp"

#include "gpu/PhGpuDevice.hpp"

#include <algorithm>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

namespace {
SDL_GPUFilter convertFilter(PhGpuSamplerFilter filter) {
  switch (filter) {
  case PhGpuSamplerFilter::Nearest:
    return SDL_GPU_FILTER_NEAREST;
  case PhGpuSamplerFilter::Linear:
    return SDL_GPU_FILTER_LINEAR;
  default:
    return SDL_GPU_FILTER_LINEAR;
  }
}

SDL_GPUSamplerAddressMode convertAddressMode(PhGpuSamplerAddressMode mode) {
  switch (mode) {
  case PhGpuSamplerAddressMode::Repeat:
    return SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
  case PhGpuSamplerAddressMode::ClampToEdge:
    return SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  case PhGpuSamplerAddressMode::MirrorRepeat:
    return SDL_GPU_SAMPLERADDRESSMODE_MIRRORED_REPEAT;
  default:
    return SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
  }
}
} // namespace

struct PhGpuSampler::Impl {
  std::weak_ptr<SDL_GPUDevice> device;
  SDL_GPUSampler *sampler = nullptr;

  PhGpuSamplerFilter minFilter = PhGpuSamplerFilter::Linear;
  PhGpuSamplerFilter magFilter = PhGpuSamplerFilter::Linear;
  PhGpuSamplerAddressMode addressModeU = PhGpuSamplerAddressMode::Repeat;
  PhGpuSamplerAddressMode addressModeV = PhGpuSamplerAddressMode::Repeat;
  PhGpuSamplerAddressMode addressModeW = PhGpuSamplerAddressMode::Repeat;
  float maxAnisotropy = 1.0f;
};

PhGpuSampler::PhGpuSampler() : _impl(std::make_unique<Impl>()) {}

PhGpuSampler::~PhGpuSampler() { destroy(); }

void PhGpuSampler::setMinFilter(PhGpuSamplerFilter filter) {
  _impl->minFilter = filter;
}

void PhGpuSampler::setMagFilter(PhGpuSamplerFilter filter) {
  _impl->magFilter = filter;
}

void PhGpuSampler::setAddressModeU(PhGpuSamplerAddressMode mode) {
  _impl->addressModeU = mode;
}

void PhGpuSampler::setAddressModeV(PhGpuSamplerAddressMode mode) {
  _impl->addressModeV = mode;
}

void PhGpuSampler::setAddressModeW(PhGpuSamplerAddressMode mode) {
  _impl->addressModeW = mode;
}

void PhGpuSampler::setMaxAnisotropy(float maxAnisotropy) {
  _impl->maxAnisotropy = maxAnisotropy;
}

bool PhGpuSampler::create() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (_impl->sampler)
    return false;

  if (!gpu)
    return false;

  SDL_GPUSamplerCreateInfo createInfo{};
  createInfo.min_filter = convertFilter(_impl->minFilter);
  createInfo.mag_filter = convertFilter(_impl->magFilter);
  createInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
  createInfo.address_mode_u = convertAddressMode(_impl->addressModeU);
  createInfo.address_mode_v = convertAddressMode(_impl->addressModeV);
  createInfo.address_mode_w = convertAddressMode(_impl->addressModeW);
  createInfo.mip_lod_bias = 0.0f;
  // Direct3D 12 encodes anisotropy as a bit on top of the basic filter, and
  // with a point filter under it the result is no filter at all.
  const bool anisotropic = _impl->maxAnisotropy > 1.0f &&
                           _impl->minFilter == PhGpuSamplerFilter::Linear &&
                           _impl->magFilter == PhGpuSamplerFilter::Linear;
  createInfo.max_anisotropy =
      anisotropic ? std::min(_impl->maxAnisotropy, 16.0f) : 1.0f;
  createInfo.compare_op = SDL_GPU_COMPAREOP_NEVER;
  createInfo.min_lod = 0.0f;
  createInfo.max_lod = 1000.0f;
  createInfo.enable_anisotropy = anisotropic;
  createInfo.enable_compare = false;

  _impl->sampler = SDL_CreateGPUSampler(gpu.get(), &createInfo);

  if (!_impl->sampler)
    return false;

  return true;
}

void PhGpuSampler::destroy() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (_impl->sampler && gpu)
    SDL_ReleaseGPUSampler(gpu.get(), _impl->sampler);
  _impl->sampler = nullptr;
}

bool PhGpuSampler::isValid() const { return _impl->sampler != nullptr; }

void *PhGpuSampler::nativeSampler() const { return _impl->sampler; }

void PhGpuSampler::initInternal(const std::weak_ptr<SDL_GPUDevice> &device,
                                void *sampler) {
  _impl->device = device;
  _impl->sampler = static_cast<SDL_GPUSampler *>(sampler);
}
