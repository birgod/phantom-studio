#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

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

enum class PhSpectrumStyle : uint8_t { Curve, Bars };

/// How loud what `bus` of the mix sounds like is at each height, from the
/// lowest to the highest, each octave as wide as another. Each of its bands is
/// where a sine as loud as all of it would be, so pink noise lies level. A
/// finger on it reads what is there: the frequency that howls.
class PH_API PhSpectrumLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSpectrumLayerComponent();
  ~PhSpectrumLayerComponent() override;

  const std::string &bus() const;
  void setBus(const std::string &bus);
  std::string busOptions() const;
  PhSpectrumStyle style() const;
  void setStyle(PhSpectrumStyle style);
  int bands() const;
  void setBands(int bands);
  // Hertz, at the left and at the right.
  double lowest() const;
  void setLowest(double hertz);
  double highest() const;
  void setHighest(double hertz);
  // Decibels, at the bottom and at the top.
  double minimum() const;
  void setMinimum(double decibels);
  double maximum() const;
  void setMaximum(double decibels);
  // How loud each band is as it is shown, in decibels.
  const std::vector<double> &levels() const;

  PhVector2f preferredLayerSize() const override { return {480.0f, 200.0f}; }
  bool hasLiveContent() const override;
  bool takesPointer() const override { return true; }
  void onUpdateContent() override;

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;
};
