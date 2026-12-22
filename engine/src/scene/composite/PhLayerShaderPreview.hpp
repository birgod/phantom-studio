#pragma once

#include "reflection/PhApi.hpp"

#include <memory>

class PhImage;
class PhLayerShaderResource;

// Offscreen layer: shows what a layer shader does to a picture, a made-up one
// that has every hue, light and dark, fine detail and an up side. With the
// values the graph itself has.
//
// The scene is built once and reused. Must run on the thread that owns the
// shader (the editor main thread for shared resources); GPU work locks
// PhSceneRuntime::gpuRenderMutex().
class PH_API PhLayerShaderPreview {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLayerShaderPreview();
  ~PhLayerShaderPreview();

  PhLayerShaderPreview(const PhLayerShaderPreview &) = delete;
  PhLayerShaderPreview &operator=(const PhLayerShaderPreview &) = delete;

  // A 16:9 RGBA frame `width` wide, see-through where the layer is (null on
  // failure). Until the shader is compiled it is the picture as it is.
  std::shared_ptr<PhImage>
  render(const std::shared_ptr<PhLayerShaderResource> &shader, int width);
};
