#pragma once

#include "PhApi.hpp"
#include "PhByteArray.hpp"
#include "PhColor.hpp"

/**
 * @brief How to shade a 2D shape (shader + fragment uniform + sampler use)
 *
 * The "material" aspect of the source/renderer split. The vertex uniform is
 * always the mvp; this supplies the shader, whether it samples a texture, and
 * the per-draw fragment uniform. Concrete: PhSpriteMaterial2d (textured, tint),
 * PhVectorShapeMaterial2d (solid alpha shape). The renderer keys its pipeline on
 * shaderKey() × the shape's vertex layout.
 */
class PH_API PhMaterial2d {
public:
  virtual ~PhMaterial2d() = default;

  virtual const char *shaderKey() const = 0; // pipeline cache key
  virtual const char *vertShaderPath() const = 0;
  virtual const char *fragShaderPath() const = 0;
  virtual bool usesTexture() const = 0; // sampler count 1 vs 0

  // Fragment uniform bytes for this draw. `hasTexture` reflects whether a valid
  // texture is bound (textured materials gate sampling on it). `tint` is the
  // renderer's universal colour modulation, multiplied into the material's own
  // base colour so a renderer tint applies to any content (sprite / text / …).
  virtual PhByteArray fragmentUniform(float opacity, bool hasTexture,
                                      const PhColor &tint) const = 0;
};
