#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "render/PhColorAdjust.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

class PhColorLutResource;

// Colour correction of the scene's finished picture: the same controls, the
// same arithmetic and the same tables as a layer's
// (PhColorAdjustLayerComponent).
class PH_API PhColorGradingComponent3d : public PhPostEffect3d {
public:
  // Out of line, where the table's type is complete.
  PhColorGradingComponent3d();
  ~PhColorGradingComponent3d() override;

  void setAdjust(const PhColorAdjust &adjust);
  const PhColorAdjust &adjust() const { return _adjust; }

  // The parts of adjust(), one by one.
  void setBrightness(float brightness);
  float brightness() const { return _adjust.brightness; }
  void setContrast(float contrast);
  float contrast() const { return _adjust.contrast; }
  void setSaturation(float saturation);
  float saturation() const { return _adjust.saturation; }
  void setHue(float degrees);
  float hue() const { return _adjust.hue; }
  void setGamma(float gamma);
  float gamma() const { return _adjust.gamma; }
  void setGain(const PhColor &gain);
  PhColor gain() const { return _adjust.gain; }

  // The table applied after them, and how much of its answer is taken.
  void setLut(PhRef<PhColorLutResource> lut);
  PhRef<PhColorLutResource> lut() const;
  void setLutAmount(float amount);
  float lutAmount() const { return _lutAmount; }

  void addTo(PhPostEffects &effects) const override;

private:
  void setPart(float PhColorAdjust::*part, float value, const char *property);

  PhColorAdjust _adjust;
  PhRef<PhColorLutResource> _lut;
  float _lutAmount = 1.0f;
};
