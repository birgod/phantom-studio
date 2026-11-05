#include "PhColorAdjustComponent2d.hpp"
#include "PhColorAdjustMaterial2d.hpp"
#include "PhColorLutResource.hpp"
#include "PhComponentRules.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include <algorithm>

struct PhColorAdjustComponent2d::Impl {
  // The material carries the settings, so there is one copy of them rather
  // than values here mirrored into a material every frame.
  mutable PhColorAdjustMaterial2d material;
  PhResourceClaim<PhColorLutResource> lut;
};

PhColorAdjustComponent2d::PhColorAdjustComponent2d()
    : _impl(std::make_unique<Impl>()) {}
PhColorAdjustComponent2d::~PhColorAdjustComponent2d() = default;

const PhColorAdjust &PhColorAdjustComponent2d::getAdjust() const {
  return _impl->material.adjust;
}

void PhColorAdjustComponent2d::setAdjust(const PhColorAdjust &adjust) {
  _impl->material.adjust = adjust;
  notifyPropertyChanged("adjust");
}

namespace {
// The ranges past which a control stops meaning what it is called.
float clampBrightness(float v) { return std::clamp(v, -1.0f, 1.0f); }
float clampScale(float v) { return std::max(v, 0.0f); }
float clampGamma(float v) { return std::max(v, 0.01f); }
float passThrough(float v) { return v; }
} // namespace

#define PH_COLOR_ADJUST_ACCESSORS(Name, property, member, clamp)               \
  float PhColorAdjustComponent2d::get##Name() const {                          \
    return _impl->material.adjust.member;                                      \
  }                                                                            \
  void PhColorAdjustComponent2d::set##Name(float value) {                      \
    value = clamp(value);                                                      \
    if (_impl->material.adjust.member == value)                                \
      return;                                                                  \
    _impl->material.adjust.member = value;                                     \
    notifyPropertyChanged(property);                                           \
  }

PH_COLOR_ADJUST_ACCESSORS(Brightness, "brightness", brightness, clampBrightness)
PH_COLOR_ADJUST_ACCESSORS(Contrast, "contrast", contrast, clampScale)
PH_COLOR_ADJUST_ACCESSORS(Saturation, "saturation", saturation, clampScale)
PH_COLOR_ADJUST_ACCESSORS(Hue, "hue", hue, passThrough)
PH_COLOR_ADJUST_ACCESSORS(Gamma, "gamma", gamma, clampGamma)

#undef PH_COLOR_ADJUST_ACCESSORS

PhColor PhColorAdjustComponent2d::getGain() const {
  return _impl->material.adjust.gain;
}

void PhColorAdjustComponent2d::setGain(const PhColor &gain) {
  if (_impl->material.adjust.gain == gain)
    return;
  _impl->material.adjust.gain = gain;
  notifyPropertyChanged("gain");
}

void PhColorAdjustComponent2d::setLut(PhSharedRef<PhColorLutResource> lut) {
  if (_impl->lut.shared() == lut.shared())
    return;
  _impl->lut.set(lut.shared());
  _impl->material.lut = _impl->lut.get();
  notifyPropertyChanged("lut");
}

PhSharedRef<PhColorLutResource> PhColorAdjustComponent2d::getLut() const {
  return _impl->lut.shared();
}

float PhColorAdjustComponent2d::getLutAmount() const {
  return _impl->material.lutAmount;
}

void PhColorAdjustComponent2d::setLutAmount(float amount) {
  amount = std::clamp(amount, 0.0f, 1.0f);
  if (_impl->material.lutAmount == amount)
    return;
  _impl->material.lutAmount = amount;
  notifyPropertyChanged("lutAmount");
}

PhMaterial2d *PhColorAdjustComponent2d::material() const {
  return _impl->material.isIdentity() ? nullptr : &_impl->material;
}

void PhColorAdjustComponent2d::onLoad() { _impl->lut.setActive(true); }
void PhColorAdjustComponent2d::onUnload() { _impl->lut.setActive(false); }

PH_REGISTRATION {
  PhType<PhColorAdjustComponent2d>("ColorAdjustComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhMaterialProvider2d::Role))
      // Sliders: every one of these is set by eye against the picture.
      // Contrast, saturation and gamma have no natural maximum, so their
      // sliders cover the part of the range that is useful.
      .property("brightness", &PhColorAdjustComponent2d::getBrightness,
                &PhColorAdjustComponent2d::setBrightness)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("contrast", &PhColorAdjustComponent2d::getContrast,
                &PhColorAdjustComponent2d::setContrast)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Widget, "slider")
      .property("saturation", &PhColorAdjustComponent2d::getSaturation,
                &PhColorAdjustComponent2d::setSaturation)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Widget, "slider")
      .property("hue", &PhColorAdjustComponent2d::getHue,
                &PhColorAdjustComponent2d::setHue)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, -180)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Widget, "slider")
      .property("gamma", &PhColorAdjustComponent2d::getGamma,
                &PhColorAdjustComponent2d::setGamma)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0.1f)
      .meta(PhMeta::Max, 3)
      .meta(PhMeta::Widget, "slider")
      .property("gain", &PhColorAdjustComponent2d::getGain,
                &PhColorAdjustComponent2d::setGain)
      .meta(PhMeta::Transient, true)
      .property("lut", &PhColorAdjustComponent2d::getLut,
                &PhColorAdjustComponent2d::setLut)
      .property("lutAmount", &PhColorAdjustComponent2d::getLutAmount,
                &PhColorAdjustComponent2d::setLutAmount)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      // The stored value. Edited through the flat rows above; a value object
      // has no editor of its own, so showing it would be an empty row.
      .property("adjust", &PhColorAdjustComponent2d::getAdjust,
                &PhColorAdjustComponent2d::setAdjust)
      .meta(PhMeta::EditorVisible, false);
}
