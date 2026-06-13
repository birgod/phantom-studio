#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhMaterial3d.hpp"
#include "PhRef.hpp"
#include <memory>

class PhTexture;
class PhGpuPipeline;
class PhGpuShader;

// Physically-based rendering material.
// Automatically loads the built-in PBR SPIR-V shaders on first bind.
class PH_API PhPbrMaterial3d : public PhMaterial3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPbrMaterial3d();
  ~PhPbrMaterial3d() override;

  PhPbrMaterial3d(const PhPbrMaterial3d &) = delete;
  PhPbrMaterial3d &operator=(const PhPbrMaterial3d &) = delete;

  // PBR scalar properties
  PhColor getBaseColor() const;
  void setBaseColor(const PhColor &color);
  float getMetallic() const;
  void setMetallic(float v);
  float getRoughness() const;
  void setRoughness(float v);
  float getAO() const;
  void setAO(float v);
  PhColor getEmissiveColor() const;
  void setEmissiveColor(const PhColor &color);
  float getEmissiveStrength() const;
  void setEmissiveStrength(float v);

  // PBR texture maps (all optional). Held as resource references (refType) so
  // they serialize by id and edit as object references in the inspector.
  void setAlbedoMap(PhSharedRef<PhTexture> tex);
  void setNormalMap(PhSharedRef<PhTexture> tex);
  void setMetallicRoughnessMap(PhSharedRef<PhTexture> tex);
  void setAOMap(PhSharedRef<PhTexture> tex);
  void setEmissiveMap(PhSharedRef<PhTexture> tex);

  PhSharedRef<PhTexture> getAlbedoMap() const;
  PhSharedRef<PhTexture> getNormalMap() const;
  PhSharedRef<PhTexture> getMetallicRoughnessMap() const;
  PhSharedRef<PhTexture> getAOMap() const;
  PhSharedRef<PhTexture> getEmissiveMap() const;

  // PhMaterial interface
  void bind(PhGpuCommandBuffer &cb,
            const PhMaterialRenderContext &ctx) override;
  void bindSubmesh(PhGpuCommandBuffer &cb) override;

protected:
  void onEnable() override;
  void onDisable() override;

private:
  bool ensurePipeline();
};
