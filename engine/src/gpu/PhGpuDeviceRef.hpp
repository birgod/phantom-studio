#pragma once

// Internal to gpu/: how the objects made on a GPU device hold it.

#include <SDL3/SDL_gpu.h>
#include <atomic>
#include <cstddef>
#include <memory>

// The device, as what is made on it holds it.
//
// A buffer or a texture can outlive its device: a resource someone still
// refers to when the engine shuts down, a cache let go of late, a static
// destroyed at exit. It has nothing left to release by then -- the device
// took everything made on it when it went -- but releasing is done through
// the device, and a pointer kept to it would be one to freed memory. That
// such memory usually still reads as a device is why this went unnoticed for
// as long as it did; where it does not, the process crashed on its way out.
//
// So what an object keeps is a link, which the device cuts as it goes. From
// then on the object sees no device, and every path that needs one already
// takes that for there being nothing to do -- its release first of all.
class PhGpuDeviceRef {
public:
  PhGpuDeviceRef() = default;
  PhGpuDeviceRef(std::nullptr_t) {}

  // The device's own end of the link: made once, when the device is, and cut
  // by it just before it is destroyed (PhGpuDevice).
  static PhGpuDeviceRef to(SDL_GPUDevice *device) {
    PhGpuDeviceRef ref;
    ref._device = std::make_shared<std::atomic<SDL_GPUDevice *>>(device);
    return ref;
  }
  void cut() {
    if (_device)
      _device->store(nullptr, std::memory_order_release);
  }

  // Null once the device is gone, and for a reference to none.
  SDL_GPUDevice *get() const {
    return _device ? _device->load(std::memory_order_acquire) : nullptr;
  }
  operator SDL_GPUDevice *() const { return get(); }

private:
  std::shared_ptr<std::atomic<SDL_GPUDevice *>> _device;
};
