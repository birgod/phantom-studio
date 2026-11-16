#pragma once

#include "reflection/PhApi.hpp"

#include <memory>

struct SDL_GPUDevice;

// What a submission hands back to tell when it has run on the GPU
// (PhGpuCommandBuffer::submitAndAcquireFence).
//
// ⚠️ Only ever given back to SDL through a wait, even once it has signalled,
// and even when it goes unwaited for: see releaseSignaledFence and
// PhGpuTexture::destroy for what a fence released any other way does to the
// command buffer behind it.
class PH_API PhGpuFence {
public:
  PhGpuFence();
  // Waits for the submission first.
  ~PhGpuFence();

  PhGpuFence(const PhGpuFence &) = delete;
  PhGpuFence &operator=(const PhGpuFence &) = delete;

  bool isValid() const;
  // Whether the submission has run. Never waits.
  bool isSignaled() const;
  // Waits for the submission, then gives the fence back. A no-op after.
  void wait();

private:
  void initInternal(const std::weak_ptr<SDL_GPUDevice> &device, void *fence);
  friend class PhGpuCommandBuffer;

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
