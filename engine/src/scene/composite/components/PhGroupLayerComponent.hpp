#pragma once

#include "render/PhPictureMix.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <memory>

/**
 * @brief Draws a layer and all the layers in it as one picture
 *
 * That picture is faded by the layer's opacity as a whole, blended with what is
 * under it, and cut out by another layer, its matte. Without a Group each layer
 * is drawn on its own: where two lie over one another both are seen through,
 * and the opacity of one does not reach those in it.
 *
 * What is in it blends with one another and not with what is under the group.
 *
 * A matte that is in the group is not drawn otherwise, and lives on: it moves
 * and plays. One elsewhere is also seen where it is, unless it is hidden, and
 * what is hidden stands still.
 *
 * A blur (PhBlurLayerComponent) or a glow (PhGlowLayerComponent) beside it is
 * of the picture before it is cut out. Not on a canvas, which is one picture
 * anyway.
 */
class PH_API PhGroupLayerComponent : public PhLayerComponent {
public:
  using BlendMode = PhPictureMix::Blend;
  using MatteMode = PhPictureMix::Matte;

  PhGroupLayerComponent();
  ~PhGroupLayerComponent() override;

  void setBlendMode(BlendMode mode);
  BlendMode blendMode() const;

  void setMatte(PhRef<PhLayer> layer);
  PhRef<PhLayer> matte() const;
  void setMatteMode(MatteMode mode);
  MatteMode matteMode() const;
  // Null when nothing cuts it: none is set, or it cannot be one.
  PhLayer *matteLayer() const;

  bool drawsAsOne() const override { return true; }

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
