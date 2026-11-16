#pragma once

#include "render/PhEdgeBlend.hpp"
#include "render/PhMaterial2d.hpp"

// Draws nothing but the ramp: white shaped by the four edge curves, so that a
// renderer set to Multiply dims whatever is underneath by exactly that amount.
//
// What is being blended is the picture already on the surface, not anything
// this layer carries -- which is why one of these can cover an output built
// from any number of sources.
//
// ⚠️ It still declares a texture. The shader ignores it (flags.x is 0, so the
// sampled value is 1), but the sampler count is part of the *pipeline*, not
// just the HLSL: saying "no texture" here while the shader still declares one
// leaves a descriptor unbound, which no compiler catches and the validation
// layer reports from inside the draw.
//
// The ramp runs across the shape's own UVs, so a warped surface blends along
// the surface rather than along the screen -- which is the direction a
// projector's overlap actually follows.
class PH_API PhEdgeBlendMaterial2d : public PhMaterial2d {
public:
  PhEdgeBlend blend;

  const char *shaderKey() const override { return "spriteBlend"; }
  const char *vertShaderPath() const override {
    return "exe://shader/sprite.vert.spv";
  }
  const char *fragShaderPath() const override {
    return "exe://shader/sprite_blend.frag.spv";
  }
  bool usesTexture() const override { return true; }
  // Only ever a dimming layer. Composited any other way, a ramp of white is a
  // white rectangle over the show -- which is exactly what happened while this
  // was left for the component to arrange.
  std::optional<PhBlendMode2d> requiredBlendMode() const override {
    return PhBlendMode2d::Multiply;
  }
  PhByteArray fragmentUniform(float opacity, bool hasTexture,
                              const PhColor &tint) const override;
};
