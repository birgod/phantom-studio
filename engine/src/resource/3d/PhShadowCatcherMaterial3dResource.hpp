#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

#include <memory>

// The shadow CG throws on something real: the material for the stand-in of a
// real floor or wall. Shows nothing of its own -- like a holdout it hides CG
// behind it and lets the camera's own frame through -- except a veil where the
// scene's lights are shadowed or kept out (PhAmbientOcclusion), so the frame
// darkens there as it would have.
//
// How dark comes from the lights: what reaches the surface with its shadows
// over what would without them, against the scene's ambient light or
// environment.
class PH_API PhShadowCatcherMaterial3dResource
    : public PhSurfaceMaterial3dResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhShadowCatcherMaterial3dResource();
  ~PhShadowCatcherMaterial3dResource() override;

  PhShadowCatcherMaterial3dResource(const PhShadowCatcherMaterial3dResource &) =
      delete;
  PhShadowCatcherMaterial3dResource &
  operator=(const PhShadowCatcherMaterial3dResource &) = delete;

  // 0 no shadow at all, 1 as dark as the lights say.
  float shadowStrength() const;
  void setShadowStrength(float strength);
  // What the shadow is tinted towards. Black is the frame simply darkening.
  PhColor shadowColor() const;
  void setShadowColor(const PhColor &color);

protected:
  const char *fragmentShaderName() const override {
    return "surface_shadow_catcher";
  }
  uint32_t fragmentSamplerCount() const override {
    return 3;
  } // the two atlases and the view's occlusion
  bool usesLighting() const override { return true; }
  bool usesFog() const override { return false; }
  void bindParameters(PhGpuCommandBuffer &cb,
                      const PhMaterialRenderContext &ctx) override;
};
