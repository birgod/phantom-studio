#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhEnvironmentMap.hpp"

#include <cstdint>
#include <memory>

class PhGpuCommandBuffer;
class PhGpuTexture;

// Holds the six views a panoramic camera renders and folds them into a layout.
//
// The faces live in tiles of one HDR texture rather than six, so the composite
// is one draw with one sampler whatever the layout is -- the same reason the
// shadow maps and the projected images share theirs.
//
// Tone mapping happens after this, on the finished panorama, not on each face:
// a curve applied per face would meet at the seams as a visible edge.
class PH_API PhPanoramaRenderer {
public:
  PhPanoramaRenderer();
  ~PhPanoramaRenderer();

  PhPanoramaRenderer(const PhPanoramaRenderer &) = delete;
  PhPanoramaRenderer &operator=(const PhPanoramaRenderer &) = delete;

  // Size the face atlas, for faces cleared to `clearColor`. Cheap when both
  // already match.
  bool ensureCreated(int faceSize, const PhColor &clearColor);

  // Where face `face` is, for the pass that draws it.
  void faceViewport(uint32_t face, int &x, int &y, int &size) const;
  PhGpuTexture *faceTexture() const;
  PhGpuTexture *faceDepth() const;
  uint32_t tilesPerSide() const;
  int faceSize() const;
  bool isValid() const;

  // Fold the faces into `target`, which must be the HDR format the scene is
  // drawn in. Opens its own pass.
  bool composite(PhGpuCommandBuffer &commandBuffer, PhGpuTexture &target,
                 PhEnvironmentLayout layout, const PhColor &background);

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
