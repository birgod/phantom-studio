#pragma once

#include "core/PhColor.hpp"
#include "core/PhVectorPath.hpp"
#include "core/PhVectorPicture.hpp"
#include "render/PhMaterial2d.hpp"

class PhTextureResource;

// Edge-feathered shape material (mask / MadMapper surface) of one colour or a
// gradient. Hard-edged outlines use PosAlpha geometry, or PosUV with a
// gradient; faded outlines sample generated coverage.
class PH_API PhVectorShapeMaterial2d : public PhMaterial2d {
public:
  PhColor fillColor{0.0f, 0.0f, 0.0f, 1.0f};
  // Instead of the colour, where it is a gradient; in the shape's places, to
  // which `toShape` takes the texture coordinates.
  PhVectorPaint paint;
  PhVectorTransform toShape = PhVectorTransforms::kIdentity;
  float fadeGamma = 1.0f;
  float opacity = 1.0f; // of the colour or the gradient

  bool hasGradient() const { return paint.kind != PhVectorPaint::Kind::Solid; }
  // The colour or the gradient as opaque as it is, times this one.
  PhVectorPaint tinted(const PhColor &tint) const;

  void setDistanceFieldTexture(PhTextureResource *texture) {
    _distanceFieldTexture = texture;
  }

  const char *shaderKey() const override {
    if (hasGradient())
      return _distanceFieldTexture ? "shape2dSdfGradient" : "shape2dGradient";
    return _distanceFieldTexture ? "shape2dSdf" : "shape2d";
  }
  const char *vertShaderPath() const override {
    return _distanceFieldTexture || hasGradient()
               ? "exe://shader/sprite.vert.spv"
               : "exe://shader/shape2d.vert.spv";
  }
  const char *fragShaderPath() const override {
    if (hasGradient())
      return _distanceFieldTexture
                 ? "exe://shader/shape2d_sdf_gradient.frag.spv"
                 : "exe://shader/shape2d_gradient.frag.spv";
    return _distanceFieldTexture ? "exe://shader/shape2d_sdf.frag.spv"
                                 : "exe://shader/shape2d.frag.spv";
  }
  bool usesTexture() const override { return _distanceFieldTexture != nullptr; }
  PhTextureResource *textureResource() const override {
    return _distanceFieldTexture;
  }
  PhByteArray fragmentUniform(float layerOpacity, bool hasTexture,
                              const PhColor &tint) const override;

private:
  PhTextureResource *_distanceFieldTexture = nullptr;
};
