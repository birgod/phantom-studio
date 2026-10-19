#include "PhGpuFence.hpp"
#include "PhGpuDeviceRef.hpp"
#include <SDL3/SDL_gpu.h>

struct PhGpuFence::Impl {
  PhGpuDeviceRef device;
  SDL_GPUFence *fence = nullptr;
};

PhGpuFence::PhGpuFence() : _impl(std::make_unique<Impl>()) {}

PhGpuFence::~PhGpuFence() { wait(); }

bool PhGpuFence::isValid() const { return _impl->fence != nullptr; }

bool PhGpuFence::isSignaled() const {
  // Gone with its device, which waited for everything on its way out.
  if (!_impl->fence || !_impl->device)
    return true;
  return SDL_QueryGPUFence(_impl->device, _impl->fence);
}

void PhGpuFence::wait() {
  if (!_impl->fence)
    return;
  // Waited for even when a query has found it signalled: on Direct3D 12 the
  // wait is what cleans up the command buffer behind it (releaseSignaledFence
  // in PhGpuTexture.cpp).
  if (_impl->device) {
    SDL_WaitForGPUFences(_impl->device, true, &_impl->fence, 1);
    SDL_ReleaseGPUFence(_impl->device, _impl->fence);
  }
  _impl->fence = nullptr;
}

void PhGpuFence::initInternal(const PhGpuDeviceRef &device, void *fence) {
  wait();
  _impl->device = device;
  _impl->fence = static_cast<SDL_GPUFence *>(fence);
}
