#pragma once

#include "PhApi.hpp"

class PhTextureResource;

/**
 * @brief A 2D component that contributes a texture to the node's renderer
 *
 * One aspect of the source/renderer split: a content component (sprite / media)
 * provides the texture, and PhRendererComponent2d on the same node samples it.
 * Combine with a PhShapeProvider2d (warp) to draw the texture on a custom shape.
 */
class PH_API PhTextureProvider2d {
public:
  virtual ~PhTextureProvider2d() = default;

  // The GPU texture the renderer should sample (nullptr until ready). Kept
  // uploaded by the provider in updateTextures().
  virtual PhTextureResource *texture() const = 0;

  // Texture orientation on the default rect (a source concern). The renderer
  // honors these when it draws its default rect; a shape provider carries its
  // own UVs so it ignores them.
  virtual bool flipHorizontal() const { return false; }
  virtual bool flipVertical() const { return false; }
};
