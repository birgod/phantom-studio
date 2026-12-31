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

void PhColorGradingComponent3d::setNightAdaptation(float v) {
  setLook(&PhColorLook::nightAdaptation, std::clamp(v, 0.0f, 1.0f),
          "nightAdaptation");
}

void PhColorGradingComponent3d::setTemperature(float v) {
  setLook(&PhColorLook::temperature, std::clamp(v, -1.0f, 1.0f), "temperature");
}

void PhColorGradingComponent3d::setTint(float v) {
  setLook(&PhColorLook::tint, std::clamp(v, -1.0f, 1.0f), "tint");
}

void PhColorGradingComponent3d::setMixerRed(const PhVector3f &v) {
  setLook(&PhColorLook::mixerRed, v, "mixerRed");
}

void PhColorGradingComponent3d::setMixerGreen(const PhVector3f &v) {
  setLook(&PhColorLook::mixerGreen, v, "mixerGreen");
}

void PhColorGradingComponent3d::setMixerBlue(const PhVector3f &v) {
  setLook(&PhColorLook::mixerBlue, v, "mixerBlue");
}

void PhColorGradingComponent3d::setShadows(const PhColor &v) {
  setLook(&PhColorLook::shadows, v, "shadows");
}

void PhColorGradingComponent3d::setMidtones(const PhColor &v) {
  setLook(&PhColorLook::midtones, v, "midtones");
}

void PhColorGradingComponent3d::setHighlights(const PhColor &v) {
  setLook(&PhColorLook::highlights, v, "highlights");
}

void PhColorGradingComponent3d::setTonalRanges(const PhVector4f &v) {
  setLook(&PhColorLook::tonalRanges, v, "tonalRanges");
}

void PhColorGradingComponent3d::setSlope(const PhColor &v) {
  setLook(&PhColorLook::slope, v, "slope");
}

void PhColorGradingComponent3d::setOffset(const PhVector3f &v) {
  setLook(&PhColorLook::offset, v, "offset");
}

void PhColorGradingComponent3d::setPower(const PhVector3f &v) {
  setLook(&PhColorLook::power, v, "power");
}

void PhColorGradingComponent3d::setVibrance(float v) {
  setLook(&PhColorLook::vibrance, std::clamp(v, 0.0f, 2.0f), "vibrance");
}

void PhColorGradingComponent3d::setShadowGamma(const PhVector3f &v) {
  setLook(&PhColorLook::shadowGamma, v, "shadowGamma");
}

void PhColorGradingComponent3d::setMidPoint(const PhVector3f &v) {
  setLook(&PhColorLook::midPoint, v, "midPoint");
}

void PhColorGradingComponent3d::setHighlightScale(const PhVector3f &v) {
  setLook(&PhColorLook::highlightScale, v, "highlightScale");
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
  const bool looks = !_look.isIdentity();
  effects.grading = PhColorGradingSettings{
      .adjust = _adjust,
      .lut = looks  ? bakedTable()
             : _lut ? _lut->table()
                    : nullptr,
      .lutAmount = looks ? 1.0f : _lutAmount,
  };
}

std::shared_ptr<const PhColorLutTable>
PhColorGradingComponent3d::bakedTable() const {
  auto after = _lut ? _lut->table() : nullptr;
  if (_baked.table && _baked.look == _look && _baked.after == after &&
      _baked.amount == _lutAmount)
    return _baked.table;
  auto table = PhColorLutTable::make(
      _look.bake(after ? &after->lut : nullptr, _lutAmount));
  table->useTexture();
  _baked = {std::move(table), _look, std::move(after), _lutAmount};
  return _baked.table;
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
      .property("nightAdaptation", &PhColorGradingComponent3d::nightAdaptation,
                &PhColorGradingComponent3d::setNightAdaptation)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How much is seen as by eyes used to the dark: paler and bluer, "
            "and red things nearly black. 0 is none.")
      .property("temperature", &PhColorGradingComponent3d::temperature,
                &PhColorGradingComponent3d::setTemperature)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "The white balance: below 0 bluer, above it warmer.")
      .property("tint", &PhColorGradingComponent3d::tint,
                &PhColorGradingComponent3d::setTint)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "The white balance across that: below 0 "
                                 "greener, above it more purple.")
      .property("mixerRed", &PhColorGradingComponent3d::mixerRed,
                &PhColorGradingComponent3d::setMixerRed)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of red, green and blue goes into the red shown.")
      .property("mixerGreen", &PhColorGradingComponent3d::mixerGreen,
                &PhColorGradingComponent3d::setMixerGreen)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of red, green and blue goes into the green shown.")
      .property("mixerBlue", &PhColorGradingComponent3d::mixerBlue,
                &PhColorGradingComponent3d::setMixerBlue)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of red, green and blue goes into the blue shown.")
      .property("shadows", &PhColorGradingComponent3d::shadows,
                &PhColorGradingComponent3d::setShadows)
      .meta(PhMeta::Description, "Multiplies what is dark.")
      .property("midtones", &PhColorGradingComponent3d::midtones,
                &PhColorGradingComponent3d::setMidtones)
      .meta(PhMeta::Description, "Multiplies what is neither dark nor bright.")
      .property("highlights", &PhColorGradingComponent3d::highlights,
                &PhColorGradingComponent3d::setHighlights)
      .meta(PhMeta::Description, "Multiplies what is bright.")
      .property("tonalRanges", &PhColorGradingComponent3d::tonalRanges,
                &PhColorGradingComponent3d::setTonalRanges)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Where the shadows begin and end, and where the highlights begin "
            "and are all there is, 0 to 1.")
      .property("slope", &PhColorGradingComponent3d::slope,
                &PhColorGradingComponent3d::setSlope)
      .meta(PhMeta::Description, "The ASC's colour decision list: multiplies "
                                 "each channel, before Offset and Power.")
      .property("offset", &PhColorGradingComponent3d::offset,
                &PhColorGradingComponent3d::setOffset)
      .meta(PhMeta::Step, 0.01)
      .meta(
          PhMeta::Description,
          "The ASC's colour decision list: added to each channel after Slope.")
      .property("power", &PhColorGradingComponent3d::power,
                &PhColorGradingComponent3d::setPower)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "The ASC's colour decision list: an exponent for each channel "
            "after Offset. Above 1 is darker.")
      .property("vibrance", &PhColorGradingComponent3d::vibrance,
                &PhColorGradingComponent3d::setVibrance)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "A saturation that leaves reds, and so skin, "
                                 "more as they are. 1 is unchanged.")
      .property("shadowGamma", &PhColorGradingComponent3d::shadowGamma,
                &PhColorGradingComponent3d::setShadowGamma)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "A curve for each channel: an exponent for "
                                 "what is below Mid Point. Above 1 is darker.")
      .property("midPoint", &PhColorGradingComponent3d::midPoint,
                &PhColorGradingComponent3d::setMidPoint)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "Where each channel's curve goes over from "
                                 "Shadow Gamma to Highlight Scale.")
      .property("highlightScale", &PhColorGradingComponent3d::highlightScale,
                &PhColorGradingComponent3d::setHighlightScale)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How steep each channel's curve is above Mid Point.")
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
