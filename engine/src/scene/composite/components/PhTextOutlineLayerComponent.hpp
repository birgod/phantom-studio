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
class PH_API PhTextOutlineLayerComponent : public PhLayerComponent {
public:
  using Fill = PhTextLayerComponent::Fill;
  using Spread = PhTextLayerComponent::Spread;
  using Join = PhTextLayerComponent::Join;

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

  // What it is drawn in, which the text holds on to for as long as it draws it.
  const std::shared_ptr<PhShapePaint> &look() const;

  // As wide as goes with the letters, and light around what is dark.
  void onMadeNew() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
