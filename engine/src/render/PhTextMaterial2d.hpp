#pragma once

#include "core/PhColor.hpp"
#include "render/PhMaterial2d.hpp"

// Vector text material: draws glyph triangles (text_poly shader, Pos layout, no
// texture) filled with `color`. Text is always vector — crisp at any scale and
// composable with warp / mask.
class PH_API PhTextMaterial2d : public PhMaterial2d {
public:
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};

  const char *shaderKey() const override { return "text_poly"; }
  const char *vertShaderPath() const override {
    return "exe://shader/text_poly.vert.spv";
  }
  const char *fragShaderPath() const override {
    return "exe://shader/text_poly.frag.spv";
  }
  bool usesTexture() const override { return false; }
  PhByteArray fragmentUniform(float opacity, bool hasTexture,
                              const PhColor &tint) const override;
};
