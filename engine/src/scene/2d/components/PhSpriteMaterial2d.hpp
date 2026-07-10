#pragma once

#include "PhColor.hpp"
#include "PhMaterial2d.hpp"

// Default 2D material: samples a texture and tints it. Used for sprite / media /
// warp (all textured, PosUV shapes).
class PH_API PhSpriteMaterial2d : public PhMaterial2d {
public:
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};

  const char *shaderKey() const override { return "sprite"; }
  const char *vertShaderPath() const override {
    return "exe://shader/sprite.vert.spv";
  }
  const char *fragShaderPath() const override {
    return "exe://shader/sprite.frag.spv";
  }
  bool usesTexture() const override { return true; }
  PhByteArray fragmentUniform(float opacity, bool hasTexture) const override;
};
