#include "scene/composite/components/PhColorAdjustLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhColorAdjustMaterial2d.hpp"
#include "resource/color/PhColorLutResource.hpp"
#include "scene/PhComponentRules.hpp"

#include <algorithm>

struct PhColorAdjustLayerComponent::Impl {
  // The material carries the settings, so there is one copy of them rather
  // than values here mirrored into a material every frame.
  mutable PhColorAdjustMaterial2d material;
  PhRef<PhColorLutResource> lut;
};

PhColorAdjustLayerComponent::PhColorAdjustLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhColorAdjustLayerComponent::~PhColorAdjustLayerComponent() = default;

const PhColorAdjust &PhColorAdjustLayerComponent::getAdjust() const {
  return _impl->material.adjust;
}

void PhColorAdjustLayerComponent::setAdjust(const PhColorAdjust &adjust) {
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
  float PhColorAdjustLayerComponent::get##Name() const {                       \
    return _impl->material.adjust.member;                                      \
  }                                                                            \
  void PhColorAdjustLayerComponent::set##Name(float value) {                   \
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

PhColor PhColorAdjustLayerComponent::getGain() const {
  return _impl->material.adjust.gain;
}

void PhColorAdjustLayerComponent::setGain(const PhColor &gain) {
  if (_impl->material.adjust.gain == gain)
    return;
  _impl->material.adjust.gain = gain;
  notifyPropertyChanged("gain");
}

void PhColorAdjustLayerComponent::setLut(PhRef<PhColorLutResource> lut) {
  if (_impl->lut.shared() == lut.shared())
    return;
  _impl->lut = lut.shared();
  _impl->material.lut = _impl->lut ? _impl->lut->table() : nullptr;
  notifyPropertyChanged("lut");
}

PhRef<PhColorLutResource> PhColorAdjustLayerComponent::getLut() const {
  return _impl->lut.shared();
}

float PhColorAdjustLayerComponent::getLutAmount() const {
  return _impl->material.lutAmount;
}

void PhColorAdjustLayerComponent::setLutAmount(float amount) {
  amount = std::clamp(amount, 0.0f, 1.0f);
  if (_impl->material.lutAmount == amount)
    return;
  _impl->material.lutAmount = amount;
  notifyPropertyChanged("lutAmount");
}

void PhColorAdjustLayerComponent::onUpdateContent() {
  // Once a frame, before it draws: a table read or made since is taken here,
  // and the draw keeps to this one.
  _impl->material.lut = _impl->lut ? _impl->lut->table() : nullptr;
}

PhMaterial2d *PhColorAdjustLayerComponent::material() const {
  return _impl->material.isIdentity() ? nullptr : &_impl->material;
}

PH_REGISTRATION {
  PhType<PhColorAdjustLayerComponent>("ColorAdjustLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhMaterialProvider2d::Role))
      // Sliders: every one of these is set by eye against the picture.
      // Contrast, saturation and gamma have no natural maximum, so their
      // sliders cover the part of the range that is useful.
      .property("brightness", &PhColorAdjustLayerComponent::getBrightness,
                &PhColorAdjustLayerComponent::setBrightness)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("contrast", &PhColorAdjustLayerComponent::getContrast,
                &PhColorAdjustLayerComponent::setContrast)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Widget, "slider")
      .property("saturation", &PhColorAdjustLayerComponent::getSaturation,
                &PhColorAdjustLayerComponent::setSaturation)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Widget, "slider")
      .property("hue", &PhColorAdjustLayerComponent::getHue,
                &PhColorAdjustLayerComponent::setHue)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, -180)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Widget, "slider")
      .property("gamma", &PhColorAdjustLayerComponent::getGamma,
                &PhColorAdjustLayerComponent::setGamma)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0.1f)
      .meta(PhMeta::Max, 3)
      .meta(PhMeta::Widget, "slider")
      .property("gain", &PhColorAdjustLayerComponent::getGain,
                &PhColorAdjustLayerComponent::setGain)
      .meta(PhMeta::Transient, true)
      .property("lut", &PhColorAdjustLayerComponent::getLut,
                &PhColorAdjustLayerComponent::setLut)
      .property("lutAmount", &PhColorAdjustLayerComponent::getLutAmount,
                &PhColorAdjustLayerComponent::setLutAmount)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      // The stored value. Edited through the flat rows above; a value object
      // has no editor of its own, so showing it would be an empty row.
      .property("adjust", &PhColorAdjustLayerComponent::getAdjust,
                &PhColorAdjustLayerComponent::setAdjust)
      .meta(PhMeta::EditorVisible, false);
}
