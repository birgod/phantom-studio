#pragma once

#include "core/PhColor.hpp"
#include "core/PhGradient.hpp"
#include "core/PhVectorPath.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"

#include <memory>

class PhShapeOutline;
class PhVectorCanvas2d;

// One more fill or line of the PhShapeLayerComponent it is beside, of which
// there can be any number. They lie over one another as they are listed: under
// the shape's own fill and line those that come before it, over them those that
// come after. The shape brings them up to date and draws them.
class PH_API PhShapePartLayerComponent : public PhLayerComponent {
public:
  // The outline as it is now. True where another one is to be drawn, and not
  // the same in other colours or elsewhere.
  virtual bool updatePart(const PhShapeOutline &outline) = 0;
  // Whether it is what a soft edge is of.
  virtual bool isFilled() const { return false; }
  // As a mesh; empty before it was brought up to date with the outline.
  virtual PhShapeProvider2d::Overlay mesh(const PhShapeOutline &outline) = 0;
  virtual void drawPart(PhVectorCanvas2d &canvas, const PhShapeOutline &outline,
                        const PhVectorTransform &places,
                        const PhShapeProvider2d::Look &look) const = 0;

protected:
  void changed(bool is, const char *name) {
    if (is)
      notifyPropertyChanged(name);
  }
};

class PH_API PhShapeFillLayerComponent : public PhShapePartLayerComponent {
public:
  using Fill = PhShapeLayerComponent::Fill;
  using Spread = PhShapeLayerComponent::Spread;

  PhShapeFillLayerComponent();
  ~PhShapeFillLayerComponent() override;

  PhShapeFillLayerComponent(const PhShapeFillLayerComponent &) = delete;
  PhShapeFillLayerComponent &
  operator=(const PhShapeFillLayerComponent &) = delete;

  // As those of the shape.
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
  PhVector2f gradientStart() const;
  void setGradientStart(const PhVector2f &at);
  PhVector2f gradientEnd() const;
  void setGradientEnd(const PhVector2f &at);
  PhVector2f gradientFocus() const;
  void setGradientFocus(const PhVector2f &at);
  float gradientAspect() const;
  void setGradientAspect(float aspect);
  Spread gradientSpread() const;
  void setGradientSpread(Spread spread);
  float gradientOffset() const;
  void setGradientOffset(float offset);

  bool updatePart(const PhShapeOutline &outline) override;
  bool isFilled() const override;
  PhShapeProvider2d::Overlay mesh(const PhShapeOutline &outline) override;
  void drawPart(PhVectorCanvas2d &canvas, const PhShapeOutline &outline,
                const PhVectorTransform &places,
                const PhShapeProvider2d::Look &look) const override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

class PH_API PhShapeLineLayerComponent : public PhShapePartLayerComponent {
public:
  using Fill = PhShapeLayerComponent::Fill;
  using Spread = PhShapeLayerComponent::Spread;
  using Cap = PhShapeLayerComponent::Cap;
  using Join = PhShapeLayerComponent::Join;

  PhShapeLineLayerComponent();
  ~PhShapeLineLayerComponent() override;

  PhShapeLineLayerComponent(const PhShapeLineLayerComponent &) = delete;
  PhShapeLineLayerComponent &
  operator=(const PhShapeLineLayerComponent &) = delete;

  // As the line of the shape, which may also be of a gradient.
  float lineWidth() const;
  void setLineWidth(float width);
  float shownBeyond() const override { return lineWidth() * 0.5f; }
  Fill paint() const;
  void setPaint(Fill paint);
  bool hasGradient() const;
  bool isGradientRound() const;
  bool hasGradientEnds() const;
  PhColor lineColor() const;
  void setLineColor(const PhColor &c);
  PhGradient lineGradient() const;
  void setLineGradient(const PhGradient &gradient);
  PhVector2f gradientStart() const;
  void setGradientStart(const PhVector2f &at);
  PhVector2f gradientEnd() const;
  void setGradientEnd(const PhVector2f &at);
  PhVector2f gradientFocus() const;
  void setGradientFocus(const PhVector2f &at);
  float gradientAspect() const;
  void setGradientAspect(float aspect);
  Spread gradientSpread() const;
  void setGradientSpread(Spread spread);
  float gradientOffset() const;
  void setGradientOffset(float offset);
  Cap lineCap() const;
  void setLineCap(Cap cap);
  Join lineJoin() const;
  void setLineJoin(Join join);
  float miterLimit() const;
  void setMiterLimit(float limit);
  float dash() const;
  void setDash(float length);
  float gap() const;
  void setGap(float length);
  float dashOffset() const;
  void setDashOffset(float length);
  float lineStart() const;
  void setLineStart(float at);
  float lineEnd() const;
  void setLineEnd(float at);

  bool updatePart(const PhShapeOutline &outline) override;
  PhShapeProvider2d::Overlay mesh(const PhShapeOutline &outline) override;
  void drawPart(PhVectorCanvas2d &canvas, const PhShapeOutline &outline,
                const PhVectorTransform &places,
                const PhShapeProvider2d::Look &look) const override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
