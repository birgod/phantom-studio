#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVectorShape2d.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhMaterialProvider2d.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"

#include <memory>

class PhShape2d;
class PhMaterial2d;

// A drawn polygon shape (MadMapper-style surface / mask). Contributes both the
// shape and material to the node's PhRendererLayerComponent. Hard edges use the
// polygon mesh; fades use a generated distance-field quad so offset geometry
// cannot fold. Editing flows through the viewport handles.
class PH_API PhVectorShapeLayerComponent : public PhLayerComponent,
                                           public PhShapeProvider2d,
                                           public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVectorShapeLayerComponent();
  ~PhVectorShapeLayerComponent() override;

  PhVectorShapeLayerComponent(const PhVectorShapeLayerComponent &) = delete;
  PhVectorShapeLayerComponent &
  operator=(const PhVectorShapeLayerComponent &) = delete;

  const PhVectorShape2d &vectorShape() const;
  PhVectorShape2d getVectorShape() const;
  void setVectorShape(PhVectorShape2d m);

  PhColor getFillColor() const;
  void setFillColor(const PhColor &c);

  // Flat inspector accessors (the mask object carries the outline + fade).
  PhSplineInterpolation getInterpolation() const;
  void setInterpolation(PhSplineInterpolation i);
  float getFadeWidth() const;
  void setFadeWidth(float w);
  float getFadeGamma() const;
  void setFadeGamma(float gamma);

  // A drawn shape covers the canvas it is on: its outline lives in the node's
  // [0,1] frame, so anything smaller starts as a shape that cannot reach the
  // corners of the thing it is masking.
  PhVector2f preferredLayerSize() const override;

  // PhShapeProvider2d / PhMaterialProvider2d.
  const PhShape2d *shape() const override;
  PhMaterial2d *material() const override;

  void onUpdateContent() override;
  void onStart() override;
};
