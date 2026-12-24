#pragma once

#include "core/PhColor.hpp"
#include "core/PhVectorPath.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMaterial2d.hpp"

#include <string_view>

class PhShape2d;
class PhVectorCanvas2d;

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

  // Another shape on top of it in a material of its own, as a line around what
  // is filled. It has the renderer's tint, blend and opacity as well, and is
  // drawn when shape() is empty too.
  struct Overlay {
    const PhShape2d *shape = nullptr;
    const PhMaterial2d *material = nullptr;
  };
  virtual Overlay overlay() const { return {}; }

  // Whether it is to be drawn as paths right now, and not as the shapes above:
  // then drawPaths() takes all of it down, with its own colours, for a provider
  // of its material too. `places` takes (0, 0)-(1, 1), Y up, to the canvas's
  // pixels.
  virtual bool isPaths() const { return false; }
  struct Look {
    PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};
    float opacity = 1.0f;
    PhBlendMode2d blend = PhBlendMode2d::Normal;
  };
  virtual void drawPaths(PhVectorCanvas2d & /*canvas*/,
                         const PhVectorTransform & /*places*/,
                         const Look & /*look*/) const {}
};
