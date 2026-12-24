#pragma once

#include "core/PhColor.hpp"

#include <memory>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuTexture;
class PhLayer;
class PhLayerRenderTarget;

// What a canvas is drawn through when components of its node work on all of it:
// its layers into a texture of their own, that through each effect and blur
// (PhCanvasEffectLayerComponent, PhBlurLayerComponent) in turn, and what the
// last came to with its glow (PhGlowLayerComponent) into the canvas.
//
// Holds the textures in between, for as long as there is something to do.
class PhCanvasFinish {
public:
  PhCanvasFinish();
  ~PhCanvasFinish();

  // Draws `nodes` in `canvas`'s space into `target`, which has been ensure()d
  // over `background`. As target.render() would, when there is nothing to do.
  bool render(PhGpuCommandBuffer &cb, const PhLayer &canvas,
              const std::vector<PhLayer *> &nodes, const PhColor &background,
              PhLayerRenderTarget &target);
  void reset();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
