#pragma once

#include "PhApi.hpp"

class PhMaterial2d;

/**
 * @brief A 2D component that contributes the material (shader) to draw with
 *
 * One aspect of the source/renderer split: mask supplies a shape2d material, so
 * PhRendererComponent2d draws its shape with that shader. No material provider
 * => the renderer uses its default textured (sprite) material.
 */
class PH_API PhMaterialProvider2d {
public:
  virtual ~PhMaterialProvider2d() = default;

  // The material to shade with (nullptr to fall back to the default).
  virtual PhMaterial2d *material() const = 0;
};
