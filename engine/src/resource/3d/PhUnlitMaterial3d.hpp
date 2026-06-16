#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhMaterial3d.hpp"
#include "PhRef.hpp"
#include <memory>

class PhTexture;

// Unlit material for vertex-color and texture-only rendering.
class PH_API PhUnlitMaterial3d : public PhMaterial3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhUnlitMaterial3d();
  ~PhUnlitMaterial3d() override;

  PhUnlitMaterial3d(const PhUnlitMaterial3d &) = delete;
  PhUnlitMaterial3d &operator=(const PhUnlitMaterial3d &) = delete;

  PhColor getBaseColor() const;
  void setBaseColor(const PhColor &color);

  // Held as a resource reference (refType): serialized by id and editable as an
  // object reference in the inspector.
  void setColorMap(PhSharedRef<PhTexture> tex);
  PhSharedRef<PhTexture> getColorMap() const;

  bool bind(PhGpuCommandBuffer &cb,
            const PhMaterialRenderContext &ctx) override;
  void bindSubmesh(PhGpuCommandBuffer &cb) override;

protected:
  void onEnable() override;
  void onDisable() override;

private:
  bool ensurePipeline();
};
