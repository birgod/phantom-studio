#pragma once

#include "core/PhColor.hpp"
#include "core/PhGradient.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"

#include <memory>

class PhShapePaint;

// One more line around the letters of the PhTextLayerComponent it is beside, of
// which there can be any number. Each lies around the one before it, the first
// around the text's own outline or the letters themselves, and all of them
// under the text. The text brings them up to date and draws them.
// It may also be a body as large as that instead of a line, moved aside: a
// shadow, or what makes the letters look thick.
class PH_API PhTextOutlineLayerComponent : public PhLayerComponent {
public:
  using Fill = PhTextLayerComponent::Fill;
  using Spread = PhTextLayerComponent::Spread;
  using Join = PhTextLayerComponent::Join;
  using GradientOver = PhTextLayerComponent::GradientOver;
  enum class Style : uint8_t {
    Line,
    Shadow,    // all that is inside of the line, and the line
    Extrusion, // that all the way from the letters to where it is moved
  };

  PhTextOutlineLayerComponent();
  ~PhTextOutlineLayerComponent() override;

  PhTextOutlineLayerComponent(const PhTextOutlineLayerComponent &) = delete;
  PhTextOutlineLayerComponent &
  operator=(const PhTextOutlineLayerComponent &) = delete;

  // How much wider it is than the one before it, in pixels of the layer: half
  // of that lies outside of it, as of the text's own.
  float lineWidth() const;
  void setLineWidth(float width);
  Join lineJoin() const;
  void setLineJoin(Join join);
  Style style() const;
  void setStyle(Style style);
  // How far it is moved away from the letters to the right and up, in pixels of
  // the layer. A letter that turns has it on the same side, and one that is
  // smaller for a while less far away. That of the one before it says nothing.
  PhVector2f offset() const;
  void setOffset(const PhVector2f &offset);
  // Whether there is anything of it to see.
  bool isSeen() const;

  // As those of the text's own.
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
  GradientOver gradientOver() const;
  void setGradientOver(GradientOver over);

  // What it is drawn in, which the text holds on to for as long as it draws it.
  const std::shared_ptr<PhShapePaint> &look() const;

  // As wide as goes with the letters, and light around what is dark. All
  // around an Extrusion, where that is the one before it.
  void onMadeNew() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
