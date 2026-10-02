#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhRef.hpp"
#include "PhSurfaceMaterial3dResource.hpp"
#include "PhVector.hpp"
#include <memory>

class PhTextureResource;

// Physically-based material following OpenPBR, in both the shading model and
// the parameter names: `base_metalness` is `baseMetalness`, `specular_ior` is
// `specularIor`. The engine spells members in camelCase (see AGENTS.md), so the
// specification's snake_case names transliterate rather than appear verbatim,
// but the vocabulary and the meaning are OpenPBR's.
//
// What OpenPBR does not define, the engine names in OpenPBR's own vocabulary:
// ambient occlusion is `geometryOcclusion`, in the `geometry_*` family, because
// it describes the surface's geometry rather than its substance.
//
// Not implemented: base weight, coat colour and darkening, transmission,
// subsurface, fuzz, thin film and anisotropy. Adding one is adding a parameter
// and a lobe, not a rename.
class PH_API PhPbrMaterial3dResource : public PhSurfaceMaterial3dResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPbrMaterial3dResource();
  ~PhPbrMaterial3dResource() override;

  PhPbrMaterial3dResource(const PhPbrMaterial3dResource &) = delete;
  PhPbrMaterial3dResource &operator=(const PhPbrMaterial3dResource &) = delete;

  // Base layer (OpenPBR base_*)
  PhColor getBaseColor() const;
  void setBaseColor(const PhColor &color);
  float getBaseMetalness() const;
  void setBaseMetalness(float v);
  // Roughness of the diffuse lobe itself. Zero is Lambert; higher values add
  // the flat, dusty retroreflection of clay or unfinished plaster.
  float getBaseDiffuseRoughness() const;
  void setBaseDiffuseRoughness(float v);

  // Specular lobe (OpenPBR specular_*). The index of refraction sets
  // normal-incidence reflectance (1.5 = common dielectric, 1.33 = water,
  // 2.4 = diamond); weight scales it and colour tints it. Metals ignore all
  // three and reflect the base colour instead.
  float getSpecularRoughness() const;
  void setSpecularRoughness(float v);
  float getSpecularWeight() const;
  void setSpecularWeight(float v);
  float getSpecularIor() const;
  void setSpecularIor(float v);
  PhColor getSpecularColor() const;
  void setSpecularColor(const PhColor &color);

  // Coat layer (OpenPBR coat_*): a second smooth lobe over everything else,
  // attenuating what is below it. Car paint, lacquer, a wet surface.
  float getCoatWeight() const;
  void setCoatWeight(float v);
  float getCoatRoughness() const;
  void setCoatRoughness(float v);
  float getCoatIor() const;
  void setCoatIor(float v);

  // Emission (OpenPBR emission_*). Luminance is relative here, on the same
  // footing as a light's intensity, until the renderer carries absolute units.
  PhColor getEmissionColor() const;
  void setEmissionColor(const PhColor &color);
  float getEmissionLuminance() const;
  void setEmissionLuminance(float v);

  // Ambient occlusion. Not an OpenPBR parameter -- a real-time stand-in for the
  // shadowing a full light transport would compute -- so it takes OpenPBR's
  // `geometry_*` naming for attributes that describe the surface's shape.
  float getGeometryOcclusion() const;
  void setGeometryOcclusion(float v);

  // Texture coordinate transform. Not a shading parameter: it changes where the
  // maps are sampled, not what the surface is.
  PhVector2f getUvScale() const;
  void setUvScale(const PhVector2f &scale);

  // Texture maps (all optional), each named for the parameter it drives. Held
  // as resource references (refType) so they serialize by id and edit as object
  // references in the property panel.
  void setBaseColorMap(PhSharedRef<PhTextureResource> tex);
  void setNormalMap(PhSharedRef<PhTextureResource> tex);
  // glTF's packing: green is roughness, blue is metalness.
  void setMetalnessRoughnessMap(PhSharedRef<PhTextureResource> tex);
  void setGeometryOcclusionMap(PhSharedRef<PhTextureResource> tex);
  void setEmissionColorMap(PhSharedRef<PhTextureResource> tex);

  PhSharedRef<PhTextureResource> getBaseColorMap() const;
  PhSharedRef<PhTextureResource> getNormalMap() const;
  PhSharedRef<PhTextureResource> getMetalnessRoughnessMap() const;
  PhSharedRef<PhTextureResource> getGeometryOcclusionMap() const;
  PhSharedRef<PhTextureResource> getEmissionColorMap() const;

  void bindSubmesh(PhGpuCommandBuffer &cb) override;
  bool hasLiveTexture() const override;
  void updateTextures() override;

protected:
  const char *fragmentShaderName() const override { return "surface_pbr"; }
  // Five material maps, the environment's irradiance and reflection, then the
  // shadow atlas last.
  // 5 material maps, the environment's 2, the shadow atlas and the cookie
  // atlas.
  uint32_t fragmentSamplerCount() const override { return 9; }
  bool usesLighting() const override { return true; }
  bool usesEnvironment() const override { return true; }
  uint32_t environmentSamplerSlot() const override { return 5; }
  // The simple view drops the microfacet model and the environment; what
  // survives is the base colour, the maps that describe it, and the lights.
  const char *simpleFragmentShaderName() const override {
    return "surface_lit";
  }
  void bindSimpleParameters(PhGpuCommandBuffer &cb,
                            const PhMaterialRenderContext &ctx) override;
  void bindParameters(PhGpuCommandBuffer &cb,
                      const PhMaterialRenderContext &ctx) override;

  void onEnable() override;
  void onDisable() override;
};
