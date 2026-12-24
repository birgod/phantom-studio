#pragma once

#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"

#include <string_view>

class PhTextureResource;

/**
 * @brief A 2D component that contributes a texture to the node's renderer
 *
 * One aspect of the source/renderer split: a content component (sprite / media)
 * provides the texture, and PhRendererLayerComponent on the same node samples
 * it. Combine with a PhShapeProvider2d (warp) to draw the texture on a custom
 * shape.
 */
class PH_API PhTextureProvider2d {
public:
  // One texture provider per node; see PhShapeProvider2d::Role.
  static constexpr std::string_view Role = "texture2d";

  virtual ~PhTextureProvider2d() = default;

  // The GPU texture the renderer should sample (nullptr until ready). Kept
  // uploaded by the provider in onUpdateContent().
  virtual PhTextureResource *providedTexture() const = 0;

  // Texture orientation on the default rect (a source concern). The renderer
  // honors these when it draws its default rect; a shape provider carries its
  // own UVs so it ignores them.
  virtual bool flipHorizontal() const { return false; }
  virtual bool flipVertical() const { return false; }

  // Where on the default rect the picture goes, in fractions of the node's
  // size (0..1, top-left origin). The whole node unless a source letterboxes
  // its picture: the rest of the node is then left empty. Honored, and
  // ignored, where the flips are.
  virtual PhRectf contentRect() const { return {0.0f, 0.0f, 1.0f, 1.0f}; }

  // Which part of the texture is shown, in fractions of it (0..1, origin at
  // the picture's top-left, unflipped). The whole texture unless the source is
  // cropped. Applied to whatever UVs the renderer draws with, a warp's
  // included: a warp carries its own geometry, but which part of the picture
  // goes on it is still the source's call.
  virtual PhRectf sourceRect() const { return {0.0f, 0.0f, 1.0f, 1.0f}; }

  // What of the texture a node of its own size shows: `sourceRect`, unless
  // empty edges of the picture are not in the texture. contentRect then leaves
  // them empty.
  virtual PhRectf wholeRect() const { return sourceRect(); }
};
