#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

#include <memory>

class PhTextureResource;

// Lightweight lit material: Lambert diffuse plus a Blinn-Phong highlight, from
// the scene lights only. No environment, no energy conservation, no metalness.
//
// It exists because most surfaces in a working scene do not need a microfacet
// model to read correctly, and this one costs a fraction of it. Reach for
// PhPbrMaterial3dResource when the material is meant to look like a real
// substance; reach for this when it just needs to catch the light.
class PH_API PhLitMaterial3dResource : public PhSurfaceMaterial3dResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLitMaterial3dResource();
  ~PhLitMaterial3dResource() override;

  PhLitMaterial3dResource(const PhLitMaterial3dResource &) = delete;
  PhLitMaterial3dResource &operator=(const PhLitMaterial3dResource &) = delete;

  PhColor getBaseColor() const;
  void setBaseColor(const PhColor &color);

  // Strength of the highlight, and how tight it is. Shininess is a Blinn-Phong
  // exponent: bigger is a smaller, sharper spot.
  float getSpecular() const;
  void setSpecular(float v);
  float getShininess() const;
  void setShininess(float v);

  PhVector2f getUvScale() const;
  void setUvScale(const PhVector2f &scale);
  PhColor getEmissionColor() const;
  void setEmissionColor(const PhColor &color);
  float getEmissionLuminance() const;
  void setEmissionLuminance(float v);

  void setBaseColorMap(PhRef<PhTextureResource> tex);
  void setNormalMap(PhRef<PhTextureResource> tex);
  void setEmissionColorMap(PhRef<PhTextureResource> tex);

  PhRef<PhTextureResource> getBaseColorMap() const;
  PhRef<PhTextureResource> getNormalMap() const;
  PhRef<PhTextureResource> getEmissionColorMap() const;

  void bindSubmesh(PhGpuCommandBuffer &cb) override;
  bool hasLiveTexture() const override;
  void updateTextures() override;

protected:
  std::optional<ShadowCutout> alphaSource() const override;
  const char *fragmentShaderName() const override { return "surface_lit"; }
  // Three material maps, then the shadow atlas last.
  // 3 material maps, the shadow atlas and the cookie atlas.
  uint32_t fragmentSamplerCount() const override { return 5; }
  bool usesLighting() const override { return true; }
  void bindParameters(PhGpuCommandBuffer &cb,
                      const PhMaterialRenderContext &ctx) override;
};
