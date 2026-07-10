#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent2d.hpp"
#include "PhMask2d.hpp"
#include "PhMaterialProvider2d.hpp"
#include "PhShapeProvider2d.hpp"
#include <memory>

class PhShape2d;
class PhMaterial2d;

// A drawn polygon shape (MadMapper-style surface / mask). Contributes both the
// shape (feathered polygon, PosAlpha) and the material (solid shape2d fill) to
// the node's PhRendererComponent2d, which draws it alpha-composited in node
// order. The outline lives in the node's [0,1]^2 local frame; the fade softens
// the edge. Editing flows through the mask mutators (viewport handles).
class PH_API PhMaskComponent2d : public PhComponent2d,
                                 public PhShapeProvider2d,
                                 public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMaskComponent2d();
  ~PhMaskComponent2d() override;

  PhMaskComponent2d(const PhMaskComponent2d &) = delete;
  PhMaskComponent2d &operator=(const PhMaskComponent2d &) = delete;

  const PhMask2d &mask() const;
  PhMask2d getMask() const;
  void setMask(PhMask2d m);

  PhColor getFillColor() const;
  void setFillColor(const PhColor &c);

  // Flat inspector accessors (the mask object carries the outline + fade).
  PhSplineInterpolation getInterpolation() const;
  void setInterpolation(PhSplineInterpolation i);
  float getFadeWidth() const;
  void setFadeWidth(float w);

  // PhShapeProvider2d / PhMaterialProvider2d.
  const PhShape2d *shape() const override;
  PhMaterial2d *material() const override;

  void updateTextures() override;
  void onStart() override;
};
