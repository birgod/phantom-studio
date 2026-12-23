#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

class PhTableResource;

/// A fader: standing on a layer higher than wide, lying on another. It goes to
/// where it is pressed.
class PH_API PhSliderLayerComponent : public PhNumberControlLayerComponent {
public:
  PhVector2f preferredLayerSize() const override { return {60.0f, 240.0f}; }

protected:
  double partAt(const PhLayerPointer &pointer) const override;
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;
};

/// A knob, turned by a drag up or to the right from anywhere on it.
class PH_API PhDialLayerComponent : public PhNumberControlLayerComponent {
public:
  PhVector2f preferredLayerSize() const override { return {110.0f, 130.0f}; }

protected:
  double partAt(const PhLayerPointer &) const override { return -1.0; }
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;
};

/// A number to read, and to drag up and down.
class PH_API PhNumberLayerComponent : public PhNumberControlLayerComponent {
public:
  PhVector2f preferredLayerSize() const override { return {120.0f, 48.0f}; }

protected:
  double partAt(const PhLayerPointer &) const override { return -1.0; }
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;
};

/// A stretch between two numbers, `value` from the lower to the higher, lying
/// on a layer wider than high and standing on another. Near one of its ends a
/// press takes that; between them it takes both, and they keep their distance.
class PH_API PhRangeSliderLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRangeSliderLayerComponent();
  ~PhRangeSliderLayerComponent() override;

  // Between the two ends and on steps, as a slider's; the lower first,
  // whichever it is given first.
  PhVector2f value() const;
  void setValue(const PhVector2f &value);
  // Each by itself. It goes no further than the other is.
  double low() const { return static_cast<double>(value().x()); }
  void setLow(double low);
  double high() const { return static_cast<double>(value().y()); }
  void setHigh(double high);
  double minimum() const;
  void setMinimum(double minimum);
  double maximum() const;
  void setMaximum(double maximum);
  double step() const;
  void setStep(double step);
  PhVector2f initial() const;
  void setInitial(const PhVector2f &initial);

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {300.0f, 48.0f}; }

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  PhVariant told() const override;
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;

private:
  void changed(const PhVector2f &before);
  // From where to where it is, 0 to 1.
  PhVector2f parts() const;
};

/// Two numbers at once: across, and up.
class PH_API PhXyPadLayerComponent : public PhControlLayerComponent {
private:
  PhVector2f _value{0.0f, 0.0f};
  PhVector2f _minimum{0.0f, 0.0f};
  PhVector2f _maximum{1.0f, 1.0f};
  PhVector2f _initial{0.0f, 0.0f};
  int _pointer = -1;

public:
  PhVector2f value() const;
  void setValue(const PhVector2f &value);
  const PhVector2f &minimum() const { return _minimum; }
  void setMinimum(const PhVector2f &minimum);
  const PhVector2f &maximum() const { return _maximum; }
  void setMaximum(const PhVector2f &maximum);
  const PhVector2f &initial() const { return _initial; }
  void setInitial(const PhVector2f &initial);

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {240.0f, 240.0f}; }

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  PhVariant told() const override;
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;

private:
  void changed(const PhVector2f &before);
};

/// A row of faders one draws across with one stroke: `values`, or a column of a
/// Table -- the steps of a melody, a curve -- which is then drawn in place.
class PH_API PhMultiSliderLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMultiSliderLayerComponent();
  ~PhMultiSliderLayerComponent() override;

  // How many there are; those of a table are as many as it has rows.
  int count() const;
  void setCount(int count);
  std::vector<double> values() const;
  void setValues(const std::vector<double> &values);
  double minimum() const;
  void setMinimum(double minimum);
  double maximum() const;
  void setMaximum(double maximum);
  double step() const;
  void setStep(double step);
  PhRef<PhTableResource> table() const;
  void setTable(PhRef<PhTableResource> table);
  const std::string &column() const;
  void setColumn(const std::string &column);
  std::string columnOptions() const;

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {320.0f, 160.0f}; }
  void onUpdateContent() override;

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  PhVariant told() const override;
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;
};
