#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhEdgeBlend.hpp"
#include "PhMaterialProvider2d.hpp"
#include "PhShapeProvider2d.hpp"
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
 * drawing with PhRendererComponent2d::BlendMode::Multiply.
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
class PH_API PhEdgeBlendComponent2d : public PhComponent2d,
                                      public PhShapeProvider2d,
                                      public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhEdgeBlendComponent2d();
  ~PhEdgeBlendComponent2d() override;

  PhEdgeBlendComponent2d(const PhEdgeBlendComponent2d &) = delete;
  PhEdgeBlendComponent2d &operator=(const PhEdgeBlendComponent2d &) = delete;

  const PhEdgeBlend &getBlend() const;
  void setBlend(const PhEdgeBlend &blend);

  // PhShapeProvider2d / PhMaterialProvider2d.
  const PhShape2d *shape() const override;
  PhMaterial2d *material() const override;

  // Sets the node's renderer to Multiply when the component is added: the ramp
  // only means anything as a dimming layer, and leaving it on Normal would
  // paint a grey rectangle over the show.
  void onStart() override;
};
