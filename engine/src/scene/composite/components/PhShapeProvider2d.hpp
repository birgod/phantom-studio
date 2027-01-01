#pragma once

#include "core/PhColor.hpp"
#include "core/PhVectorPath.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMaterial2d.hpp"

#include <cstdint>
#include <span>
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

  // More shapes in materials of their own, as a line around what is filled: in
  // their order, those `under` it first and then those over it. They have the
  // renderer's tint, blend and opacity as well, and are drawn when shape() is
  // empty too. As they are until it is asked again.
  struct Overlay {
    const PhShape2d *shape = nullptr;
    const PhMaterial2d *material = nullptr;
    bool under = false;
    // What is to be seen where its triangles lie over one another: each over
    // the one before it, or the first of them alone, so that what is
    // see-through is not twice there.
    enum class Overlaps : uint8_t {
      All,
      FirstIfFaded, // where the layer is see-through or blends
      First,
    };
    Overlaps overlaps = Overlaps::All;
  };
  virtual std::span<const Overlay> overlays() const { return {}; }

  // All of that several times over, one after the other: each moved within the
  // layer's (0, 0)-(1, 1) and as opaque. None is once, as it is.
  struct Copy {
    PhVectorTransform places = PhVectorTransforms::kIdentity;
    float opacity = 1.0f;
    bool operator==(const Copy &) const = default;
  };
  virtual std::span<const Copy> copies() const { return {}; }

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
