#include "scene/3d/components/PhColorGradingComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPostEffects.hpp"
#include "resource/color/PhColorLutResource.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

PhColorGradingComponent3d::PhColorGradingComponent3d() = default;
PhColorGradingComponent3d::~PhColorGradingComponent3d() = default;

void PhColorGradingComponent3d::setAdjust(const PhColorAdjust &adjust) {
  _adjust = adjust;
  notifyPropertyChanged("adjust");
}

void PhColorGradingComponent3d::setPart(float PhColorAdjust::*part, float value,
                                        const char *property) {
  if (_adjust.*part == value)
    return;
  _adjust.*part = value;
  notifyPropertyChanged(property);
}

void PhColorGradingComponent3d::setBrightness(float brightness) {
  setPart(&PhColorAdjust::brightness, std::clamp(brightness, -1.0f, 1.0f),
          "brightness");
}

void PhColorGradingComponent3d::setContrast(float contrast) {
  setPart(&PhColorAdjust::contrast, std::max(contrast, 0.0f), "contrast");
}

void PhColorGradingComponent3d::setSaturation(float saturation) {
  setPart(&PhColorAdjust::saturation, std::max(saturation, 0.0f), "saturation");
}

void PhColorGradingComponent3d::setHue(float degrees) {
  setPart(&PhColorAdjust::hue, degrees, "hue");
}

void PhColorGradingComponent3d::setGamma(float gamma) {
  setPart(&PhColorAdjust::gamma, std::max(gamma, 0.01f), "gamma");
}

void PhColorGradingComponent3d::setGain(const PhColor &gain) {
  if (_adjust.gain == gain)
    return;
  _adjust.gain = gain;
  notifyPropertyChanged("gain");
}

void PhColorGradingComponent3d::setLut(PhRef<PhColorLutResource> lut) {
  if (_lut.shared() == lut.shared())
    return;
  _lut = lut.shared();
  notifyPropertyChanged("lut");
}

PhRef<PhColorLutResource> PhColorGradingComponent3d::lut() const {
  return _lut.shared();
}

void PhColorGradingComponent3d::setLutAmount(float amount) {
  amount = std::clamp(amount, 0.0f, 1.0f);
  if (_lutAmount == amount)
    return;
  _lutAmount = amount;
  notifyPropertyChanged("lutAmount");
}

void PhColorGradingComponent3d::addTo(PhPostEffects &effects) const {
  if (effects.grading)
    return;
  effects.grading = PhColorGradingSettings{
      .adjust = _adjust,
      .lut = _lut ? _lut->table() : nullptr,
      .lutAmount = _lutAmount,
  };
}

PH_REGISTRATION {
  PhType<PhColorGradingComponent3d>("ColorGradingComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhPostEffect3d>()
      .typeMeta(PhMeta::NodePreset, "Color Grading")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Colour correction and a lookup table over every view of the "
                "scene. The first one in the scene is used.")
      .property("brightness", &PhColorGradingComponent3d::brightness,
                &PhColorGradingComponent3d::setBrightness)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "Added to every channel.")
      .property("contrast", &PhColorGradingComponent3d::contrast,
                &PhColorGradingComponent3d::setContrast)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "Around mid grey; 1 is unchanged.")
      .property("saturation", &PhColorGradingComponent3d::saturation,
                &PhColorGradingComponent3d::setSaturation)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "0 is grey, 1 unchanged.")
      .property("hue", &PhColorGradingComponent3d::hue,
                &PhColorGradingComponent3d::setHue)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, -180)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "Turns every colour around the wheel, in degrees.")
      .property("gamma", &PhColorGradingComponent3d::gamma,
                &PhColorGradingComponent3d::setGamma)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Max, 3)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "Above 1 lifts the mid tones.")
      .property("gain", &PhColorGradingComponent3d::gain,
                &PhColorGradingComponent3d::setGain)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Multiplies each channel.")
      .property("lut", &PhColorGradingComponent3d::lut,
                &PhColorGradingComponent3d::setLut)
      .meta(PhMeta::Description, "A lookup table, applied after the above.")
      .property("lutAmount", &PhColorGradingComponent3d::lutAmount,
                &PhColorGradingComponent3d::setLutAmount)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How much of the table's answer is taken.")
      // The stored value: the rows above are its parts, and a value object has
      // no editor of its own.
      .property("adjust", &PhColorGradingComponent3d::adjust,
                &PhColorGradingComponent3d::setAdjust)
      .meta(PhMeta::EditorVisible, false);
}
