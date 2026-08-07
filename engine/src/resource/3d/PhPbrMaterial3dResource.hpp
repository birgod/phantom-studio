#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhRef.hpp"
#include "PhSurfaceMaterial3dResource.hpp"
#include "PhVector.hpp"
#include <memory>

class PhTextureResource;

// Physically-based material. The shading model follows OpenPBR where a
// real-time evaluation can: the specular lobe is stated by index of refraction,
// the diffuse lobe has its own roughness, and a coat layer sits over both.
//
// OpenPBR's parameter *names* are deliberately not adopted -- see AGENTS.md.
// The glTF spelling (baseColor / metallic / roughness) is what importers and
// existing scenes speak, and the engine's camelCase convention would rename
// them anyway, so nothing would end up matching the specification's spelling.
class PH_API PhPbrMaterial3dResource : public PhSurfaceMaterial3dResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPbrMaterial3dResource();
  ~PhPbrMaterial3dResource() override;

  PhPbrMaterial3dResource(const PhPbrMaterial3dResource &) = delete;
  PhPbrMaterial3dResource &operator=(const PhPbrMaterial3dResource &) = delete;

  // Base layer
  PhColor getBaseColor() const;
  void setBaseColor(const PhColor &color);
  float getMetallic() const;
  void setMetallic(float v);
  float getRoughness() const;
  void setRoughness(float v);
  float getAO() const;
  void setAO(float v);
  // Roughness of the diffuse lobe itself (OpenPBR base_diffuse_roughness).
  // Zero is Lambert; higher values add the flat, dusty retroreflection of
  // clay or unfinished plaster.
  float getDiffuseRoughness() const;
  void setDiffuseRoughness(float v);

  // Specular lobe. The index of refraction sets normal-incidence reflectance
  // (1.5 = common dielectric, 1.33 = water, 2.4 = diamond); weight scales it
  // and colour tints it. Metals ignore all three and reflect the base colour.
  float getSpecularWeight() const;
  void setSpecularWeight(float v);
  float getSpecularIor() const;
  void setSpecularIor(float v);
  PhColor getSpecularColor() const;
  void setSpecularColor(const PhColor &color);

  // Clear coat: a second smooth lobe over everything else, attenuating what is
  // below it. Car paint, lacquer, a wet surface.
  float getCoatWeight() const;
  void setCoatWeight(float v);
  float getCoatRoughness() const;
  void setCoatRoughness(float v);
  float getCoatIor() const;
  void setCoatIor(float v);

  PhVector2f getUvScale() const;
  void setUvScale(const PhVector2f &scale);
  PhColor getEmissiveColor() const;
  void setEmissiveColor(const PhColor &color);
  float getEmissiveStrength() const;
  void setEmissiveStrength(float v);

  // Texture maps (all optional). Held as resource references (refType) so they
  // serialize by id and edit as object references in the property panel.
  void setAlbedoMap(PhSharedRef<PhTextureResource> tex);
  void setNormalMap(PhSharedRef<PhTextureResource> tex);
  void setMetallicRoughnessMap(PhSharedRef<PhTextureResource> tex);
  void setAOMap(PhSharedRef<PhTextureResource> tex);
  void setEmissiveMap(PhSharedRef<PhTextureResource> tex);

  PhSharedRef<PhTextureResource> getAlbedoMap() const;
  PhSharedRef<PhTextureResource> getNormalMap() const;
  PhSharedRef<PhTextureResource> getMetallicRoughnessMap() const;
  PhSharedRef<PhTextureResource> getAOMap() const;
  PhSharedRef<PhTextureResource> getEmissiveMap() const;

  void bindSubmesh(PhGpuCommandBuffer &cb) override;

protected:
  const char *fragmentShaderName() const override { return "surface_pbr"; }
  uint32_t fragmentSamplerCount() const override { return 5; }
  bool usesLighting() const override { return true; }
  void bindParameters(PhGpuCommandBuffer &cb,
                      const PhMaterialRenderContext &ctx) override;

  void onEnable() override;
  void onDisable() override;
};
