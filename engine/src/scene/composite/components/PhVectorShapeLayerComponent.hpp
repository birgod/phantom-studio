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
// shape and material to the node's PhRendererLayerComponent. One with hard
// edges is drawn as paths while its outline changes, and as a polygon mesh once
// that stays as it is, wherever its layer goes; fades use a generated
// distance-field quad so offset geometry cannot fold. Editing flows
// through the viewport handles.
//
// With a line width there is a line along the outline too, over the fill and in
// a colour of its own. Its measures are in pixels of the layer, so that it is
// as wide everywhere however the layer is stretched, and is made anew when the
// layer's size changes.
class PH_API PhVectorShapeLayerComponent : public PhLayerComponent,
                                           public PhShapeProvider2d,
                                           public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void setLine(float &field, float value, const char *name);

public:
  PhVectorShapeLayerComponent();
  ~PhVectorShapeLayerComponent() override;

  PhVectorShapeLayerComponent(const PhVectorShapeLayerComponent &) = delete;
  PhVectorShapeLayerComponent &
  operator=(const PhVectorShapeLayerComponent &) = delete;

  const PhVectorShape2d &vectorShape() const;
  void setVectorShape(PhVectorShape2d m);

  PhColor fillColor() const;
  void setFillColor(const PhColor &c);

  // Flat inspector accessors (the mask object carries the outline + fade).
  PhSplineInterpolation interpolation() const;
  void setInterpolation(PhSplineInterpolation i);
  float fadeWidth() const;
  void setFadeWidth(float w);
  float fadeGamma() const;
  void setFadeGamma(float gamma);

  // Without it the outline is a line from its first point to its last, and
  // nothing is filled.
  bool closed() const;
  void setClosed(bool closed);

  // The line along the outline: none at a width of 0.
  float lineWidth() const;
  void setLineWidth(float width);
  PhColor lineColor() const;
  void setLineColor(const PhColor &c);
  // How long each piece and each hole is; one line without both.
  float dash() const;
  void setDash(float length);
  float gap() const;
  void setGap(float length);
  float dashOffset() const;
  void setDashOffset(float length);
  // The part of its length that is seen, 0 to 1. Around a closed outline it may
  // go on past the first point: from 0.75 to 1.25.
  float lineStart() const;
  void setLineStart(float at);
  float lineEnd() const;
  void setLineEnd(float at);

  // A drawn shape covers the canvas it is on: its outline lives in the node's
  // [0,1] frame, so anything smaller starts as a shape that cannot reach the
  // corners of the thing it is masking.
  PhVector2f preferredLayerSize() const override;

  // PhShapeProvider2d / PhMaterialProvider2d.
  const PhShape2d *shape() const override;
  Overlay overlay() const override;
  bool isPaths() const override;
  void drawPaths(PhVectorCanvas2d &canvas, const PhVectorTransform &places,
                 const Look &look) const override;
  PhMaterial2d *material() const override;

  void onUpdateContent() override;
  void onStart() override;
};
