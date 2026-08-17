#pragma once

#include "PhColor.hpp"
#include "PhMaterial2d.hpp"

// Solid, edge-feathered shape material (mask / MadMapper surface). Uses the
// shape2d shader (PosAlpha, no texture): fills with fillColor, the per-vertex
// alpha giving the feathered edge.
class PH_API PhVectorShapeMaterial2d : public PhMaterial2d {
public:
  PhColor fillColor{0.0f, 0.0f, 0.0f, 1.0f};
  float fadeGamma = 1.0f;

  const char *shaderKey() const override { return "shape2d"; }
  const char *vertShaderPath() const override {
    return "exe://shader/shape2d.vert.spv";
  }
  const char *fragShaderPath() const override {
    return "exe://shader/shape2d.frag.spv";
  }
  bool usesTexture() const override { return false; }
  PhByteArray fragmentUniform(float opacity, bool hasTexture,
                              const PhColor &tint) const override;
};
