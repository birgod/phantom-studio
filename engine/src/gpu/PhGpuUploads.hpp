#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <span>

class PhGpuBuffer;
struct SDL_GPUDevice;

// What many buffers are to hold, sent at once. Each PhGpuBuffer::update() is a
// submission of its own, which takes about a tenth of a millisecond however
// little it sends: a hundred texts that change were most of a frame.
//
// Made by PhGpuDevice::newUploads(), and kept for the next frame: so is the
// memory it sends from.
class PH_API PhGpuUploads {
  friend class PhGpuDevice;

public:
  PhGpuUploads();
  ~PhGpuUploads();
  PhGpuUploads(const PhGpuUploads &) = delete;
  PhGpuUploads &operator=(const PhGpuUploads &) = delete;

  // `data` is copied. The buffer holds it from its start on once it is sent,
  // and has to be there until then. False when it has no room for it.
  bool add(PhGpuBuffer &buffer, std::span<const uint8_t> data);
  // Before what draws from them is submitted. Does not wait for the GPU. True
  // when there was nothing to send.
  bool send();

private:
  void initInternal(const std::weak_ptr<SDL_GPUDevice> &device);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
