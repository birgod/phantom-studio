#pragma once

#include "PhApi.hpp"
#include "PhEdgeBlend.hpp"
#include <cstdint>
#include <string>

class PhImage;
class PhGpuTexture;

struct PhVideoSinkCaps {
  // The sink consumes a CPU RGBA frame (PhGpuTexture readback boundary).
  bool acceptsCpuFrame = true;
  // The sink consumes the canvas GPU texture directly (zero-copy: no download /
  // upload roundtrip). Preferred when both the source and sink share the device
  // (e.g. the SDL window sink). CPU sinks (NDI / DeckLink) leave this false.
  bool acceptsGpuTexture = false;
};

// Generic creation parameters passed to a sink factory. Sinks read the fields
// they care about (a window sink uses display/fullscreen/size; a stream sink
// would use the title as its stream name).
struct PhVideoSinkParams {
  std::string title = "Phantom Output";
  uint32_t display = 0; // SDL_DisplayID (sinks that target a screen)
  bool fullscreen = false;
  int width = 1280;
  int height = 720;
  // Normalized source crop of the canvas to present, in 0..1 (x, y, w, h).
  // Default = whole canvas. For video-wall tiling, each output shows a
  // sub-region of one shared canvas.
  float cropX = 0.0f;
  float cropY = 0.0f;
  float cropW = 1.0f;
  float cropH = 1.0f;
  // Normalized placement of this canvas within its (display-shared) window, in
  // 0..1 (x, y, w, h). Default = whole window. Outputs to the same display
  // composite into one window, each at its dst rect.
  float dstX = 0.0f;
  float dstY = 0.0f;
  float dstW = 1.0f;
  float dstH = 1.0f;
  // Soft-edge blend applied at present (multi-projector overlap). Default off.
  PhEdgeBlend blend;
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

  // Normalized source crop of the canvas to present, in 0..1 (x, y, w, h);
  // default = whole canvas. Sinks that present a sub-region (e.g. video-wall
  // tiling) honor it; others ignore it. Safe to change live between presents.
  virtual void setCrop(float x, float y, float w, float h) {}

  // Present one canvas frame (RGBA8). Called on the main thread.
  virtual void presentCpu(const PhImage &frame) {}

  // Present the canvas GPU texture directly (zero-copy). Only called when
  // caps().acceptsGpuTexture is set. The texture is the canvas master frame
  // (RGBA8, Sampler usage); it is kept alive for the call by the published GPU
  // frame, and SDL_GPU synchronizes the runtime thread's write against this
  // read. Runs on the main thread.
  virtual void presentGpu(PhGpuTexture &texture) {}

  // True once the sink wants to be torn down (e.g. its window was closed).
  virtual bool closeRequested() const { return false; }

  // Short human-readable description of the target (for editor lists).
  virtual std::string describe() const { return "Output"; }
};
