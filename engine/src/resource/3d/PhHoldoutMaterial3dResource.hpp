#pragma once

#include "reflection/PhApi.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

// A hole in the CG: the material for the stand-in of something real -- a
// person's proxy, a desk that is really in the studio. CG behind it is hidden
// and, the picture being transparent there, the camera's own frame shows
// through in the composite. Draws nothing of its own, in any light.
//
// Its mesh still casts shadows on CG
// (PhMeshRendererComponent3d::setCastShadows). On a Shadow Catcher floor that
// doubles the shadow the real thing already has in the frame, so turn it off
// where it shows.
class PH_API PhHoldoutMaterial3dResource : public PhSurfaceMaterial3dResource {
protected:
  const char *fragmentShaderName() const override { return "surface_holdout"; }
  uint32_t fragmentSamplerCount() const override { return 0; }
  void bindParameters(PhGpuCommandBuffer &,
                      const PhMaterialRenderContext &) override {}
};
