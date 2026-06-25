#pragma once

#include "PhApi.hpp"
#include "PhEdgeBlend.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhGpuTexture;

// A canvas layer placed into a composite window. All rects are normalized
// (0..1): `src*` crops the source texture, `dst*` places it within the window.
struct PhCompositeLayer {
  PhGpuTexture *texture = nullptr;
  float srcX = 0.0f, srcY = 0.0f, srcW = 1.0f, srcH = 1.0f;
  float dstX = 0.0f, dstY = 0.0f, dstW = 1.0f, dstH = 1.0f;
  PhEdgeBlend blend; // soft-edge blend, applied per layer at present
};

// One SDL window that composites several canvas layers into its swapchain:
// acquire once, clear, blit each layer aspect-fit into its dst rect (first blit
// clears the window, the rest preserve), present once. Lifecycle and
// presentation run on the main thread. Used for video-wall / multiviewer output
// where multiple canvases share a display.
class PH_API PhCompositeWindow {
public:
  PhCompositeWindow(int width, int height, const std::string &title);
  ~PhCompositeWindow();

  PhCompositeWindow(const PhCompositeWindow &) = delete;
  PhCompositeWindow &operator=(const PhCompositeWindow &) = delete;

  // Target display (SDL_DisplayID; 0 = default) and borderless fullscreen.
  // Apply before open().
  void setTargetDisplay(uint32_t displayId);
  void setFullscreen(bool fullscreen);

  bool open();
  void close();
  bool closeRequested() const;

  // Composite + present one frame. Layers blit back-to-front (first = bottom).
  void present(const std::vector<PhCompositeLayer> &layers);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
