#pragma once

#include "core/PhColor.hpp"
#include "core/PhGradient.hpp"
#include "core/PhOutlines.hpp"
#include "core/PhVectorPath.hpp"
#include "core/PhVectorPicture.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVectorShape2d.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhMaterialProvider2d.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"

#include <cstdint>
#include <memory>
#include <span>

class PhShape2d;
class PhMaterial2d;

// A shape as large as its layer, filled and with a line around it: a plain one
// by its measures, or a path of one's own, drawn in the viewport. Contributes
// both the shape and the material to the node's PhRendererLayerComponent. One
// with hard edges is drawn as paths while its outline changes, and as a mesh
// once that stays as it is, wherever its layer goes; fades use a generated
// distance-field quad so offset geometry cannot fold. More fills and lines are
// PhShapeFillLayerComponent and PhShapeLineLayerComponent beside it, and what
// changes the outline is a PhShapeModifierLayerComponent.
//
// It is stretched with its layer. The width of the line, its dashes and the
// radius of the corners are in pixels of the layer, so that they are the same
// everywhere however it is stretched, and are made anew when its size changes.
class PH_API PhShapeLayerComponent : public PhLayerComponent,
                                     public PhShapeProvider2d,
                                     public PhMaterialProvider2d {
public:
  enum class Kind : uint8_t { Rectangle, Ellipse, Polygon, Star, Path };
  enum class Fill : uint8_t { None, Solid, Linear, Radial, Angular };
  using Spread = PhVectorPaint::Spread;
  // Auto is round at the ends of the line and flat at those of its dashes.
  enum class Cap : uint8_t { Auto, Round, Flat, Square };
  using Join = PhOutlines::Pen::Join;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  template <typename Value>
  void set(Value &field, const Value &value, const char *name);
  void setOutline(float &field, float value, const char *name);
  void changed(bool is, const char *name);

public:
  PhShapeLayerComponent();
  ~PhShapeLayerComponent() override;

  PhShapeLayerComponent(const PhShapeLayerComponent &) = delete;
  PhShapeLayerComponent &operator=(const PhShapeLayerComponent &) = delete;

  // One that becomes a path is the path of what it was, unless it has one that
  // was drawn.
  Kind kind() const;
  void setKind(Kind kind);
  float cornerRadius() const;
  void setCornerRadius(float radius);
  // Of a star, or the corners of a polygon.
  int points() const;
  void setPoints(int count);
  // How far in the corners between a star's points are: 0 in the middle, 1 as
  // far out as they.
  float innerRadius() const;
  void setInnerRadius(float radius);
  // What the kind has.
  bool hasCorners() const;
  bool hasPoints() const;

  Fill fill() const;
  void setFill(Fill fill);
  bool hasGradient() const;
  bool isGradientRound() const;
  bool hasGradientEnds() const;
  PhColor fillColor() const;
  void setFillColor(const PhColor &c);
  PhGradient fillGradient() const;
  void setFillGradient(const PhGradient &gradient);
  // Of the fill alone, 0 to 1.
  float fillOpacity() const;
  void setFillOpacity(float opacity);
  // Where the gradient begins and ends, in the layer's (0, 0)-(1, 1), Y up. A
  // radial one is a circle in pixels, from its middle to its rim, and an
  // angular one goes round its start, from the way to its end on.
  PhVector2f gradientStart() const;
  void setGradientStart(const PhVector2f &at);
  PhVector2f gradientEnd() const;
  void setGradientEnd(const PhVector2f &at);
  // Of a radial one, where the colours start: from its middle on, in its
  // radius, X the way to its end and Y to the left of that.
  PhVector2f gradientFocus() const;
  void setGradientFocus(const PhVector2f &at);
  // How far a radial or an angular one reaches to its sides, in its radius.
  float gradientAspect() const;
  void setGradientAspect(float aspect);
  // What a linear or a radial one does past its ends.
  Spread gradientSpread() const;
  void setGradientSpread(Spread spread);
  // How far its colours are moved on from its start: 1 is as far as it goes, or
  // once around.
  float gradientOffset() const;
  void setGradientOffset(float offset);

  // The path, which also carries the fade of any kind.
  const PhVectorShape2d &vectorShape() const;
  void setVectorShape(PhVectorShape2d m);

  // What setKind() would make a path of it as it is now, whatever it is.
  PhVectorShape2d asPath() const;

  // Flat inspector accessors of it.
  PhSplineInterpolation interpolation() const;
  void setInterpolation(PhSplineInterpolation i);
  float fadeWidth() const;
  void setFadeWidth(float w);
  float fadeGamma() const;
  void setFadeGamma(float gamma);
  // Without it a path is a line from its first point to its last, and nothing
  // is filled.
  bool closed() const;
  void setClosed(bool closed);

  // The line along the outline: none at a width of 0.
  float lineWidth() const;
  void setLineWidth(float width);
  PhColor lineColor() const;
  void setLineColor(const PhColor &c);
  Cap lineCap() const;
  void setLineCap(Cap cap);
  Join lineJoin() const;
  void setLineJoin(Join join);
  float miterLimit() const;
  void setMiterLimit(float limit);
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

  // A path covers the canvas it is on: its outline lives in the node's [0,1]
  // frame, so anything smaller starts as a shape that cannot reach the corners
  // of the thing it is masking. The others are a part of it, as wide as high.
  PhVector2f preferredLayerSize() const override;

  // Has its modifiers make what is drawn of the outline as it is now, where
  // that is another. The number is another for every outline and its copies.
  uint64_t bringUpToDate();
  // What is inside of the outline they made, and of its copies: in pixels of
  // the layer, from its lower left corner on. Empty for a line.
  PhVectorPath insides() const;
  // The outline they made itself, and once, in the same places.
  PhVectorPath madePath() const;

  // PhShapeProvider2d / PhMaterialProvider2d.
  const PhShape2d *shape() const override;
  std::span<const Overlay> overlays() const override;
  std::span<const Copy> copies() const override;
  std::vector<PhVectorTransform> shownParts() const override;
  float shownBeyond() const override { return lineWidth() * 0.5f; }
  bool isPaths() const override;
  void drawPaths(PhVectorCanvas2d &canvas, const PhVectorTransform &places,
                 const Look &look) const override;
  PhMaterial2d *material() const override;

  void onUpdateContent() override;
  void onStart() override;
};
