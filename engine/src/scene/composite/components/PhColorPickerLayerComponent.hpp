#pragma once

#include "core/PhColor.hpp"
#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"

#include <memory>

/// A colour chosen by hand: how strong it is across a square and how bright up
/// it, its hue on a strip beside that, or below it on a layer higher than wide.
/// Two fingers have hold of both at once. `value` is linked to what is to have
/// the colour.
class PH_API PhColorPickerLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhColorPickerLayerComponent();
  ~PhColorPickerLayerComponent() override;

  // Kept as it is set, brighter than white too, until a hand moves it.
  PhColor value() const;
  void setValue(const PhColor &value);
  PhColor initial() const;
  void setInitial(const PhColor &initial);
  // Whether there is a strip for how much is seen through it. Without one that
  // stays as it is.
  bool opacity() const;
  void setOpacity(bool opacity);

  // Where on the layer what is, in pixels from its top-left.
  struct Places {
    PhRectf square;
    PhRectf hue;
    PhRectf opacity;    // empty without one
    PhRectf words;      // empty where there is no room for them
    bool beside = true; // the strips stand beside the square
  };
  Places places(const PhVector2f &size) const;

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {260.0f, 240.0f}; }

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  PhVariant told() const override;
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;
};
