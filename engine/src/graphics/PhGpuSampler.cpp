#include "PhGpuSampler.hpp"
#include "PhGpuDevice.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <iostream>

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
  SDL_GPUDevice *device = nullptr;
  SDL_GPUSampler *sampler = nullptr;

  // Configuration
  PhGpuSamplerFilter minFilter = PhGpuSamplerFilter::Linear;
  PhGpuSamplerFilter magFilter = PhGpuSamplerFilter::Linear;
  PhGpuSamplerAddressMode addressModeU = PhGpuSamplerAddressMode::Repeat;
  PhGpuSamplerAddressMode addressModeV = PhGpuSamplerAddressMode::Repeat;
  PhGpuSamplerAddressMode addressModeW = PhGpuSamplerAddressMode::Repeat;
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

bool PhGpuSampler::create() {
  if (_impl->sampler) {
    std::cerr << "Error: Sampler already created" << std::endl;
    return false;
  }

  if (!_impl->device) {
    std::cerr << "Error: Device not initialized" << std::endl;
    return false;
  }

  SDL_GPUSamplerCreateInfo createInfo{};
  createInfo.min_filter = convertFilter(_impl->minFilter);
  createInfo.mag_filter = convertFilter(_impl->magFilter);
  createInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
  createInfo.address_mode_u = convertAddressMode(_impl->addressModeU);
  createInfo.address_mode_v = convertAddressMode(_impl->addressModeV);
  createInfo.address_mode_w = convertAddressMode(_impl->addressModeW);
  createInfo.mip_lod_bias = 0.0f;
  createInfo.max_anisotropy = 1.0f;
  createInfo.compare_op = SDL_GPU_COMPAREOP_NEVER;
  createInfo.min_lod = 0.0f;
  createInfo.max_lod = 1000.0f;
  createInfo.enable_anisotropy = false;
  createInfo.enable_compare = false;

  _impl->sampler = SDL_CreateGPUSampler(_impl->device, &createInfo);

  if (!_impl->sampler) {
    std::cerr << "Error: Failed to create sampler: " << SDL_GetError()
              << std::endl;
    return false;
  }

  return true;
}

void PhGpuSampler::destroy() {
  if (_impl->sampler) {
    SDL_ReleaseGPUSampler(_impl->device, _impl->sampler);
    _impl->sampler = nullptr;
  }
}

bool PhGpuSampler::isValid() const { return _impl->sampler != nullptr; }

void *PhGpuSampler::nativeSampler() const { return _impl->sampler; }

void PhGpuSampler::initInternal(void *device, void *sampler) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->sampler = static_cast<SDL_GPUSampler *>(sampler);
}
