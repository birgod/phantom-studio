#include "gpu/PhGpuFence.hpp"

#include <SDL3/SDL_gpu.h>

struct PhGpuFence::Impl {
  std::weak_ptr<SDL_GPUDevice> device;
  SDL_GPUFence *fence = nullptr;
};

PhGpuFence::PhGpuFence() : _impl(std::make_unique<Impl>()) {}

PhGpuFence::~PhGpuFence() { wait(); }

bool PhGpuFence::isValid() const { return _impl->fence != nullptr; }

bool PhGpuFence::isSignaled() const {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  // Gone with its device, which waited for everything on its way out.
  if (!_impl->fence || !gpu)
    return true;
  return SDL_QueryGPUFence(gpu.get(), _impl->fence);
}

void PhGpuFence::wait() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!_impl->fence)
    return;
  // Waited for even when a query has found it signalled: on Direct3D 12 the
  // wait is what cleans up the command buffer behind it (releaseSignaledFence
  // in PhGpuTexture.cpp).
  if (gpu.get()) {
    SDL_WaitForGPUFences(gpu.get(), true, &_impl->fence, 1);
    SDL_ReleaseGPUFence(gpu.get(), _impl->fence);
  }
  _impl->fence = nullptr;
}

void PhGpuFence::initInternal(const std::weak_ptr<SDL_GPUDevice> &device,
                              void *fence) {
  wait();
  _impl->device = device;
  _impl->fence = static_cast<SDL_GPUFence *>(fence);
}
