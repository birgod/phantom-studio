#pragma once

#include "render/PhColorAdjust.hpp"
#include "render/PhMaterial2d.hpp"

class PhColorLutResource;

// The sprite material with a colour correction between the texture and the
// tint, and optionally a lookup table after it.
//
// Two shaders, chosen by whether there is a table to read right now: the
// sampler count is part of the pipeline, so a table that is absent or not yet
// loaded draws with the shader that never declared one.
class PH_API PhColorAdjustMaterial2d : public PhMaterial2d {
public:
  PhColorAdjust adjust;
  // Not owned; the component holds the reference and its enable claim.
  PhColorLutResource *lut = nullptr;
  float lutAmount = 1.0f; // 0 = the corrected colour, 1 = the table's answer

  // Whether drawing through this changes anything. When it does not, the
  // component offers no material at all and the layer is an ordinary sprite.
  bool isIdentity() const;

  const char *shaderKey() const override;
  const char *vertShaderPath() const override {
    return "exe://shader/sprite.vert.spv";
  }
  const char *fragShaderPath() const override;
  bool usesTexture() const override { return true; }
  bool showsSourceTexture() const override { return true; }
  PhTextureResource *lookupTexture() const override;
  PhByteArray fragmentUniform(float opacity, bool hasTexture,
                              const PhColor &tint) const override;
};
