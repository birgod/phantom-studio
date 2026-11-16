#pragma once

#include "core/PhColor.hpp"
#include "render/PhMaterial2d.hpp"

class PhTextureResource;

// Solid, edge-feathered shape material (mask / MadMapper surface). Hard-edged
// outlines use PosAlpha geometry; faded outlines sample generated coverage.
class PH_API PhVectorShapeMaterial2d : public PhMaterial2d {
public:
  PhColor fillColor{0.0f, 0.0f, 0.0f, 1.0f};
  float fadeGamma = 1.0f;

  void setDistanceFieldTexture(PhTextureResource *texture) {
    _distanceFieldTexture = texture;
  }

  const char *shaderKey() const override {
    return _distanceFieldTexture ? "shape2dSdf" : "shape2d";
  }
  const char *vertShaderPath() const override {
    return _distanceFieldTexture ? "exe://shader/sprite.vert.spv"
                                 : "exe://shader/shape2d.vert.spv";
  }
  const char *fragShaderPath() const override {
    return _distanceFieldTexture ? "exe://shader/shape2d_sdf.frag.spv"
                                 : "exe://shader/shape2d.frag.spv";
  }
  bool usesTexture() const override { return _distanceFieldTexture != nullptr; }
  PhTextureResource *textureResource() const override {
    return _distanceFieldTexture;
  }
  PhByteArray fragmentUniform(float opacity, bool hasTexture,
                              const PhColor &tint) const override;

private:
  PhTextureResource *_distanceFieldTexture = nullptr;
};
