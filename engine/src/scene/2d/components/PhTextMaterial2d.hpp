#pragma once

#include "PhColor.hpp"
#include "PhMaterial2d.hpp"

// Text material. Two modes sharing one {tint[4]} fragment uniform:
//   polygon = false : atlas (raster / SDF / MSDF) — sprite.vert + text.frag,
//                     samples the glyph atlas (PosUV).
//   polygon = true  : vector triangles — text_poly.vert/frag, no texture (Pos).
class PH_API PhTextMaterial2d : public PhMaterial2d {
public:
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};
  bool polygon = false;

  const char *shaderKey() const override {
    return polygon ? "text_poly" : "text";
  }
  const char *vertShaderPath() const override {
    return polygon ? "exe://shader/text_poly.vert.spv"
                   : "exe://shader/sprite.vert.spv";
  }
  const char *fragShaderPath() const override {
    return polygon ? "exe://shader/text_poly.frag.spv"
                   : "exe://shader/text.frag.spv";
  }
  bool usesTexture() const override { return !polygon; }
  PhByteArray fragmentUniform(float opacity, bool hasTexture) const override;
};
