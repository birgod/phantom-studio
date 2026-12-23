#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"

#include <memory>
#include <string>

/// How much there is of something: of `value`, which something else sets or is
/// linked to, or how loud `bus` of the mix is, each of its channels.
class PH_API PhMeterLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMeterLayerComponent();
  ~PhMeterLayerComponent() override;

  double value() const;
  void setValue(double value);
  double minimum() const;
  void setMinimum(double minimum);
  double maximum() const;
  void setMaximum(double maximum);
  // Of a bus the whole meter is from -60 dB to 0.
  const std::string &bus() const;
  void setBus(const std::string &bus);
  std::string busOptions() const;

  PhVector2f preferredLayerSize() const override { return {40.0f, 240.0f}; }
  bool hasLiveContent() const override;
  void onUpdateContent() override;

protected:
  PhVariant told() const override { return PhVariant(value()); }
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;
};

/// How `value` went over the last `seconds`; or the wave of what `bus` of the
/// mix sounds like, standing still from one crossing of nothing to the next.
class PH_API PhScopeLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScopeLayerComponent();
  ~PhScopeLayerComponent() override;

  double value() const;
  void setValue(double value);
  double minimum() const;
  void setMinimum(double minimum);
  double maximum() const;
  void setMaximum(double maximum);
  double seconds() const;
  void setSeconds(double seconds);
  const std::string &bus() const;
  void setBus(const std::string &bus);
  std::string busOptions() const;

  PhVector2f preferredLayerSize() const override { return {320.0f, 160.0f}; }
  bool hasLiveContent() const override;
  void onUpdateContent() override;

protected:
  void onUpdate(double deltaTime) override;
  void onStart() override;
  PhVariant told() const override { return PhVariant(value()); }
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;
};
