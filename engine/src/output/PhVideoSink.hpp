#pragma once

#include "PhApi.hpp"
#include <string>

class PhImage;

struct PhVideoSinkCaps {
  // The sink consumes a CPU RGBA frame (PhGpuTexture readback boundary). GPU
  // texture sharing is a future optimization.
  bool acceptsCpuFrame = true;
};

// A video output target for a canvas frame: an SDL window now, NDI / DeckLink
// later (as plugin sinks). Lifecycle and presentation run on the main thread.
class PH_API PhVideoSink {
public:
  virtual ~PhVideoSink() = default;

  virtual PhVideoSinkCaps caps() const = 0;

  // Acquire resources (window, swapchain, ...). Called on the main thread.
  virtual bool open() = 0;
  virtual void close() = 0;

  // Present one canvas frame (RGBA8). Called on the main thread.
  virtual void presentCpu(const PhImage &frame) {}

  // True once the sink wants to be torn down (e.g. its window was closed).
  virtual bool closeRequested() const { return false; }

  // Short human-readable description of the target (for editor lists).
  virtual std::string describe() const { return "Output"; }
};
