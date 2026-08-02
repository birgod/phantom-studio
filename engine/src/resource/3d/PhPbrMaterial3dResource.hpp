#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhMaterial3dResource.hpp"
#include "PhRef.hpp"
#include "PhVector.hpp"
#include <cstddef>
#include <memory>
#include <span>

class PhTextureResource;
class PhGpuPipeline;
class PhGpuShader;

// Physically-based rendering material.
// Automatically loads the built-in PBR SPIR-V shaders on first bind.
class PH_API PhPbrMaterial3dResource : public PhMaterial3dResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPbrMaterial3dResource();
  ~PhPbrMaterial3dResource() override;

  PhPbrMaterial3dResource(const PhPbrMaterial3dResource &) = delete;
  PhPbrMaterial3dResource &operator=(const PhPbrMaterial3dResource &) = delete;

  // PBR scalar properties
  PhColor getBaseColor() const;
  void setBaseColor(const PhColor &color);
  float getMetallic() const;
  void setMetallic(float v);
  float getRoughness() const;
  void setRoughness(float v);
  float getAO() const;
  void setAO(float v);
  PhVector2f getUvScale() const;
  void setUvScale(const PhVector2f &scale);
  PhColor getEmissiveColor() const;
  void setEmissiveColor(const PhColor &color);
  float getEmissiveStrength() const;
  void setEmissiveStrength(float v);
  // When false, back faces are culled (single-sided). Default true keeps the
  // engine's double-sided rendering so existing content is unchanged.
  bool getDoubleSided() const;
  void setDoubleSided(bool v);

  // When true the material blends with what is behind it (alpha compositing)
  // and is drawn in the transparent pass with depth writes off. Importers set
  // it for a base color whose alpha is below one (e.g. MJCF's translucent
  // walls).
  bool getTransparent() const;
  void setTransparent(bool v);
  bool isTransparent() const override { return getTransparent(); }

  // PBR texture maps (all optional). Held as resource references (refType) so
  // they serialize by id and edit as object references in the inspector.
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

  // PhMaterial interface
  bool bind(PhGpuCommandBuffer &cb,
            const PhMaterialRenderContext &ctx) override;
  bool bindInstanced(PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
                     std::span<const PhMatrix4f> modelMatrices);
  void bindSubmesh(PhGpuCommandBuffer &cb) override;

  static constexpr size_t MaxInstancesPerDraw = 32;

protected:
  void onEnable() override;
  void onDisable() override;

private:
  bool ensurePipeline(bool instanced = false);
  void bindParameters(PhGpuCommandBuffer &cb,
                      const PhMaterialRenderContext &ctx);
};
