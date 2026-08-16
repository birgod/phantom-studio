#pragma once

#include "PhEdgeBlend.hpp"
#include "PhMaterial2d.hpp"

// The sprite material with a soft-edge ramp on its four sides. Used where two
// projections overlap: the ramp is shaped so the pair sums to uniform
// brightness, which only works if the overlapping layers are drawn additively
// (PhRendererComponent2d::BlendMode::Additive).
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
  PhByteArray fragmentUniform(float opacity, bool hasTexture,
                              const PhColor &tint) const override;
};
