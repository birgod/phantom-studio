#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhMaterial3dResource.hpp"
#include "PhRef.hpp"
#include <memory>

class PhTextureResource;

// Unlit material for vertex-color and texture-only rendering.
class PH_API PhUnlitMaterial3dResource : public PhMaterial3dResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhUnlitMaterial3dResource();
  ~PhUnlitMaterial3dResource() override;

  PhUnlitMaterial3dResource(const PhUnlitMaterial3dResource &) = delete;
  PhUnlitMaterial3dResource &
  operator=(const PhUnlitMaterial3dResource &) = delete;

  PhColor getBaseColor() const;
  void setBaseColor(const PhColor &color);

  // Held as a resource reference (refType): serialized by id and editable as an
  // object reference in the inspector.
  void setColorMap(PhSharedRef<PhTextureResource> tex);
  PhSharedRef<PhTextureResource> getColorMap() const;

  bool bind(PhGpuCommandBuffer &cb,
            const PhMaterialRenderContext &ctx) override;
  void bindSubmesh(PhGpuCommandBuffer &cb) override;

protected:
  void onEnable() override;
  void onDisable() override;

private:
  bool ensurePipeline();
};
