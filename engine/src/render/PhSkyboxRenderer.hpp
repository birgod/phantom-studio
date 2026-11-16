#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhEnvironmentMap.hpp"

#include <memory>

class PhGpuCommandBuffer;

// Draws the environment behind the scene, as a fullscreen pass rather than a
// mesh: the ray for each pixel comes from the inverse view-projection, so there
// is no sphere to tessellate and no seam where its poles would be.
//
// Runs first inside the scene pass, writing linear HDR with depth off, so the
// geometry that follows simply covers it.
class PH_API PhSkyboxRenderer {
public:
  PhSkyboxRenderer();
  ~PhSkyboxRenderer();

  PhSkyboxRenderer(const PhSkyboxRenderer &) = delete;
  PhSkyboxRenderer &operator=(const PhSkyboxRenderer &) = delete;

  // Draw inside the caller's already-open render pass, of `sampleCount`
  // samples per pixel.
  bool render(PhGpuCommandBuffer &cb,
              const PhEnvironmentRenderData &environment,
              const PhMatrix4f &viewProjection,
              const PhVector3f &cameraPosition,
              PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1);

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
