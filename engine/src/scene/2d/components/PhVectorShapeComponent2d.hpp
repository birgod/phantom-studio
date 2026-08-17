#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent2d.hpp"
#include "PhMaterialProvider2d.hpp"
#include "PhShapeProvider2d.hpp"
#include "PhVectorShape2d.hpp"
#include <memory>

class PhShape2d;
class PhMaterial2d;

// A drawn polygon shape (MadMapper-style surface / mask). Contributes both the
// shape (feathered polygon, PosAlpha) and the material (solid shape2d fill) to
// the node's PhRendererComponent2d, which draws it alpha-composited in node
// order. The outline lives in the node's [0,1]^2 local frame; the fade softens
// the edge. Editing flows through the mask mutators (viewport handles).
class PH_API PhVectorShapeComponent2d : public PhComponent2d,
                                        public PhShapeProvider2d,
                                        public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVectorShapeComponent2d();
  ~PhVectorShapeComponent2d() override;

  PhVectorShapeComponent2d(const PhVectorShapeComponent2d &) = delete;
  PhVectorShapeComponent2d &
  operator=(const PhVectorShapeComponent2d &) = delete;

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
  PhVector2f preferredNodeSize() const override;

  // PhShapeProvider2d / PhMaterialProvider2d.
  const PhShape2d *shape() const override;
  PhMaterial2d *material() const override;

  void onUpdateContent() override;
  void onStart() override;
};
