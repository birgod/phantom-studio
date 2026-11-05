#pragma once

// Internal to gpu/: how the objects made on a GPU device hold it.

#include "PhLink.hpp"
#include <SDL3/SDL_gpu.h>
#include <cstddef>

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
// So what an object keeps is a link (PhLink), which the device cuts as it
// goes: PhGpuDevice owns the PhLinkSource and cuts it just before it destroys
// the SDL device. From then on the object sees no device, and every path that
// needs one already takes that for there being nothing to do -- its release
// first of all.
class PhGpuDeviceRef {
public:
  PhGpuDeviceRef() = default;
  PhGpuDeviceRef(std::nullptr_t) {}
  explicit PhGpuDeviceRef(PhLink<SDL_GPUDevice> link)
      : _device(std::move(link)) {}

  // Null once the device is gone, and for a reference to none.
  SDL_GPUDevice *get() const { return _device.get(); }
  operator SDL_GPUDevice *() const { return get(); }

private:
  PhLink<SDL_GPUDevice> _device;
};
