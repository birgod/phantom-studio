#pragma once

#include "PhApi.hpp"

class PhShape2d;

/**
 * @brief A 2D component that contributes the shape (geometry) to draw
 *
 * One aspect of the source/renderer split: warp / mask build a PhShape2d, and
 * PhRendererComponent2d on the same node draws it (with the node's texture and
 * material). No shape provider => the renderer draws a unit rect.
 */
class PH_API PhShapeProvider2d {
public:
  virtual ~PhShapeProvider2d() = default;

  // The geometry to draw (nullptr / empty to fall back to a rect).
  virtual const PhShape2d *shape() const = 0;
};
