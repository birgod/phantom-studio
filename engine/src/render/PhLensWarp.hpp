#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

class PhGpuCommandBuffer;

// Drawing a scene through a lens. A rasterizer draws straight lines straight,
// so the bending is done after: the scene goes into a target a little wider
// than the picture (a lens draws its edges in from beyond the straight frame),
// and this resamples it, in linear HDR, into the target the tone mapping starts
// from.
//
//   prepare()     once a frame, before the scene pass
//   overscan()    multiply onto the camera's view-projection for the scene pass
//   render()      after it, into the scene target
//
// What was drawn at the centre keeps its pixels: the target only grows
// outwards.
class PH_API PhLensWarp {
public:
  PhLensWarp();
  ~PhLensWarp();

  PhLensWarp(const PhLensWarp &) = delete;
  PhLensWarp &operator=(const PhLensWarp &) = delete;

  // `lens` at the size of the picture. Outside a pass. False when the GPU would
  // not make the targets; then draw the scene straight.
  bool prepare(PhGpuCommandBuffer &commandBuffer,
               const PhCameraIntrinsics &lens, PhGpuSampleCount sampleCount);

  const PhMatrix4f &overscan() const;
  int width() const;
  int height() const;

  // What the scene pass draws into. The MSAA pair is null when single-sampled.
  PhGpuTexture *sceneTarget() const;
  PhGpuTexture *depthTarget() const;
  PhGpuTexture *msaaSceneTarget() const;
  PhGpuTexture *msaaDepthTarget() const;

  // Into a PhPostProcessChain::HdrFormat target. Alpha comes through, so what
  // the camera did not see stays transparent.
  bool render(PhGpuCommandBuffer &commandBuffer, PhGpuTexture &destination);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
