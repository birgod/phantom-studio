#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "render/PhColorAdjust.hpp"
#include "render/PhColorLook.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

class PhColorLutResource;
struct PhColorLutTable;

// Colour correction of the scene's finished picture: the same controls, the
// same arithmetic and the same tables as a layer's
// (PhColorAdjustLayerComponent). Beyond them what a colourist has
// (PhColorLook), between the controls and the table.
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

  const PhColorLook &look() const { return _look; }
  // The parts of look(), one by one.
  void setNightAdaptation(float v);
  float nightAdaptation() const { return _look.nightAdaptation; }
  void setTemperature(float v);
  float temperature() const { return _look.temperature; }
  void setTint(float v);
  float tint() const { return _look.tint; }
  void setMixerRed(const PhVector3f &v);
  PhVector3f mixerRed() const { return _look.mixerRed; }
  void setMixerGreen(const PhVector3f &v);
  PhVector3f mixerGreen() const { return _look.mixerGreen; }
  void setMixerBlue(const PhVector3f &v);
  PhVector3f mixerBlue() const { return _look.mixerBlue; }
  void setShadows(const PhColor &v);
  PhColor shadows() const { return _look.shadows; }
  void setMidtones(const PhColor &v);
  PhColor midtones() const { return _look.midtones; }
  void setHighlights(const PhColor &v);
  PhColor highlights() const { return _look.highlights; }
  void setTonalRanges(const PhVector4f &v);
  PhVector4f tonalRanges() const { return _look.tonalRanges; }
  void setSlope(const PhColor &v);
  PhColor slope() const { return _look.slope; }
  void setOffset(const PhVector3f &v);
  PhVector3f offset() const { return _look.offset; }
  void setPower(const PhVector3f &v);
  PhVector3f power() const { return _look.power; }
  void setVibrance(float v);
  float vibrance() const { return _look.vibrance; }
  void setShadowGamma(const PhVector3f &v);
  PhVector3f shadowGamma() const { return _look.shadowGamma; }
  void setMidPoint(const PhVector3f &v);
  PhVector3f midPoint() const { return _look.midPoint; }
  void setHighlightScale(const PhVector3f &v);
  PhVector3f highlightScale() const { return _look.highlightScale; }

  // The table applied after them, and how much of its answer is taken.
  void setLut(PhRef<PhColorLutResource> lut);
  PhRef<PhColorLutResource> lut() const;
  void setLutAmount(float amount);
  float lutAmount() const { return _lutAmount; }

  void addTo(PhPostEffects &effects) const override;

private:
  void setPart(float PhColorAdjust::*part, float value, const char *property);

  template <typename T>
  void setLook(T PhColorLook::*part, const T &value, const char *property) {
    if (_look.*part == value)
      return;
    _look.*part = value;
    notifyPropertyChanged(property);
  }
  std::shared_ptr<const PhColorLutTable> bakedTable() const;

  PhColorAdjust _adjust;
  PhColorLook _look;
  PhRef<PhColorLutResource> _lut;
  float _lutAmount = 1.0f;
  // The look and the table after it in one, and what it is of. Views are drawn
  // one at a time.
  struct Baked {
    std::shared_ptr<const PhColorLutTable> table;
    PhColorLook look;
    std::shared_ptr<const PhColorLutTable> after;
    float amount = 1.0f;
  };
  mutable Baked _baked;
};
