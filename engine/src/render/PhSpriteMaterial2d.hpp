#pragma once

#include "render/PhMaterial2d.hpp"

// Default 2D material: samples a texture and modulates it by the renderer tint.
// Used for sprite / media / warp (all textured, PosUV shapes). Stateless — the
// colour modulation (tint) is owned by the renderer and passed in.
class PH_API PhSpriteMaterial2d : public PhMaterial2d {
public:
  const char *shaderKey() const override { return "sprite"; }
  const char *vertShaderPath() const override {
    return "exe://shader/sprite.vert.spv";
  }
  const char *fragShaderPath() const override {
    return "exe://shader/sprite.frag.spv";
  }
  bool usesTexture() const override { return true; }
  bool showsSourceTexture() const override { return true; }
  PhByteArray fragmentUniform(float opacity, bool hasTexture,
                              const PhColor &tint) const override;
};
