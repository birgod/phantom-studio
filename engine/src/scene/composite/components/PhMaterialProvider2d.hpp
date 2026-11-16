#pragma once

#include "reflection/PhApi.hpp"

#include <string_view>

class PhMaterial2d;

/**
 * @brief A 2D component that contributes the material (shader) to draw with
 *
 * One aspect of the source/renderer split: mask supplies a shape2d material, so
 * PhRendererLayerComponent draws its shape with that shader. No material
 * provider
 * => the renderer uses its default textured (sprite) material.
 */
class PH_API PhMaterialProvider2d {
public:
  // One material provider per node; see PhShapeProvider2d::Role.
  static constexpr std::string_view Role = "material2d";

  virtual ~PhMaterialProvider2d() = default;

  // The material to shade with (nullptr to fall back to the default).
  virtual PhMaterial2d *material() const = 0;
};
