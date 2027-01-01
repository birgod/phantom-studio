#pragma once

#include "core/PhColor.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuTexture;
class PhNode3d;

// Screen-space selection outline. Renders the selected meshes' silhouettes into
// a coverage mask, then composites a uniform-width ring around them onto the
// scene color target via a fullscreen edge pass. Owned and driven by
// PhScene3dRenderer.
class PH_API PhOutlineRenderer {
public:
  PhOutlineRenderer();
  ~PhOutlineRenderer();

  PhOutlineRenderer(const PhOutlineRenderer &) = delete;
  PhOutlineRenderer &operator=(const PhOutlineRenderer &) = delete;

  // (Re)create the mask target to match the color target size.
  void setSize(int width, int height);

  void setColor(const PhColor &color);
  // In pixels of the view.
  void setThickness(float pixels);

  // Render selected silhouettes into the mask. Opens its own render pass.
  // Returns true if anything was drawn (i.e. a composite is worth doing).
  // `coarseness` as of PhScene3dTarget.
  bool renderMask(PhGpuCommandBuffer &cb,
                  const std::vector<PhNode3d *> &selectedNodes,
                  const PhMatrix4f &viewProjection, float coarseness = 1.0f);

  // Composite the outline onto `colorTarget` (loaded, not cleared). Opens its
  // own render pass. Call only after a successful renderMask(). `pixelRatio`
  // of the target's pixels make one of the view's.
  bool composite(PhGpuCommandBuffer &cb, PhGpuTexture &colorTarget,
                 float pixelRatio = 1.0f);

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
