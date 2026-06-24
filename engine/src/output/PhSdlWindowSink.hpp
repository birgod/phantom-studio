#pragma once

#include "PhApi.hpp"
#include "PhVideoSink.hpp"
#include <cstdint>
#include <memory>
#include <string>

class PhImage;

// Video sink that presents canvas frames into an SDL window via the GPU
// swapchain (CPU frame uploaded to a texture, then blit aspect-fit). Window
// lifecycle and presentation must run on the main thread.
class PH_API PhSdlWindowSink : public PhVideoSink {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSdlWindowSink(int width, int height, const std::string &title);
  ~PhSdlWindowSink() override;

  PhSdlWindowSink(const PhSdlWindowSink &) = delete;
  PhSdlWindowSink &operator=(const PhSdlWindowSink &) = delete;

  // Target display (SDL_DisplayID; 0 = default) and borderless fullscreen.
  // Apply before open().
  void setTargetDisplay(uint32_t displayId);
  void setFullscreen(bool fullscreen);

  PhVideoSinkCaps caps() const override {
    return {.acceptsCpuFrame = true, .acceptsGpuTexture = true};
  }
  bool open() override;
  void close() override;
  void presentCpu(const PhImage &frame) override;
  void presentGpu(PhGpuTexture &texture) override;
  bool closeRequested() const override;
  std::string describe() const override;

private:
  // Blit a Sampler texture aspect-fit into the window swapchain and present.
  void blitToSwapchain(PhGpuTexture &texture);
};
