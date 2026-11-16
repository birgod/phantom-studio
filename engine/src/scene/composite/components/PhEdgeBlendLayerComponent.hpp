#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhEdgeBlend.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhMaterialProvider2d.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"

#include <memory>

class PhMaterial2d;
class PhShape2d;

/**
 * @brief A soft-edge ramp drawn over whatever is underneath
 *
 * Two projectors aimed at the same wall are set up to overlap, and the overlap
 * has to come to the same brightness as the rest. Each side ramps its own image
 * down across the shared band, with a curve shaped so the pair sums to one.
 *
 * **It is a layer, not a material.** It shapes the finished picture rather than
 * one sprite in it, so an output made of six sources blends as one image and a
 * single output can carry several blend regions. It dims what is below by
 * drawing with PhRendererLayerComponent::BlendMode::Multiply.
 *
 * That also makes it physically right, and simpler than the material form it
 * replaces. Each projector's own image is multiplied by its own ramp, and the
 * light adds up in the room -- so nothing here depends on how the layers
 * underneath were composited. The old form needed its neighbours to be drawn
 * additively for the sum to work, which was a coupling nobody could see.
 *
 * Ramp widths are fractions of this node's own rect, so moving or resizing the
 * node moves the band with it.
 */
class PH_API PhEdgeBlendLayerComponent : public PhLayerComponent,
                                         public PhShapeProvider2d,
                                         public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhEdgeBlendLayerComponent();
  ~PhEdgeBlendLayerComponent() override;

  PhEdgeBlendLayerComponent(const PhEdgeBlendLayerComponent &) = delete;
  PhEdgeBlendLayerComponent &
  operator=(const PhEdgeBlendLayerComponent &) = delete;

  const PhEdgeBlend &getBlend() const;
  void setBlend(const PhEdgeBlend &blend);

  // Flat accessors for the property panel. It resolves an editor by type name
  // and has none for a value object, so a nested one shows as an empty row --
  // the blend value stays the thing that is stored, and these are how a person
  // reaches into it. Same shape as PhVectorShapeLayerComponent.
  //
  // Widths are fractions of this node's rect, so the band moves and scales with
  // it. Gamma shapes the ramp; the pair of overlapping ramps only sums to one
  // when both sides use the same one.
  float getWidthLeft() const;
  void setWidthLeft(float width);
  float getWidthRight() const;
  void setWidthRight(float width);
  float getWidthTop() const;
  void setWidthTop(float width);
  float getWidthBottom() const;
  void setWidthBottom(float width);

  float getGammaLeft() const;
  void setGammaLeft(float gamma);
  float getGammaRight() const;
  void setGammaRight(float gamma);
  float getGammaTop() const;
  void setGammaTop(float gamma);
  float getGammaBottom() const;
  void setGammaBottom(float gamma);

  // PhShapeProvider2d / PhMaterialProvider2d.
  const PhShape2d *shape() const override;
  PhMaterial2d *material() const override;
};
