#pragma once

#include "reflection/PhApi.hpp"

#include <string_view>

class PhShape2d;

/**
 * @brief A 2D component that contributes the shape (geometry) to draw
 *
 * One aspect of the source/renderer split: warp / mask build a PhShape2d, and
 * PhRendererLayerComponent on the same node draws it (with the node's texture
 * and material). No shape provider => the renderer draws a unit rect.
 */
class PH_API PhShapeProvider2d {
public:
  // The renderer resolves one shape provider, so a node holds at most one.
  // Implementations declare it as PhMeta::ExclusiveRoles; see
  // PhComponentRules.hpp.
  static constexpr std::string_view Role = "shape2d";

  virtual ~PhShapeProvider2d() = default;

  // The geometry to draw (nullptr / empty to fall back to a rect).
  virtual const PhShape2d *shape() const = 0;
};
