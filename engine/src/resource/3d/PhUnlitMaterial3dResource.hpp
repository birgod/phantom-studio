#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

#include <memory>

class PhTextureResource;

// Unlit material: base colour times an optional texture times the vertex
// colour, with no lighting at all. The cheapest surface the engine draws, and
// the right one for flat-shaded overlays, debug geometry and video surfaces.
class PH_API PhUnlitMaterial3dResource : public PhSurfaceMaterial3dResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhUnlitMaterial3dResource();
  ~PhUnlitMaterial3dResource() override;

  PhUnlitMaterial3dResource(const PhUnlitMaterial3dResource &) = delete;
  PhUnlitMaterial3dResource &
  operator=(const PhUnlitMaterial3dResource &) = delete;

  PhColor baseColor() const;
  void setBaseColor(const PhColor &color);

  // Held as a resource reference (refType): serialized by id and editable as an
  // object reference in the property panel.
  void setBaseColorMap(PhRef<PhTextureResource> tex);
  PhRef<PhTextureResource> baseColorMap() const;

  void bindSubmesh(PhGpuCommandBuffer &cb) override;
  bool hasLiveTexture() const override;
  void updateTextures() override;

protected:
  std::optional<ShadowCutout> alphaSource() const override;
  const char *fragmentShaderName() const override { return "surface_unlit"; }
  bool endsBlended() const override { return true; }
  uint32_t fragmentSamplerCount() const override { return 1; }
  void bindParameters(PhGpuCommandBuffer &cb,
                      const PhMaterialRenderContext &ctx) override;
};
