#include "PhSolidColorComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhReflection.hpp"
#include "PhSpriteMaterial2d.hpp"

namespace {
// The sprite shader with its texture switched off draws the tint alone, so the
// colour rides in the tint and the layer shares the default pipeline.
class SolidColorMaterial2d : public PhSpriteMaterial2d {
public:
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};

  bool showsSourceTexture() const override { return false; }
  PhByteArray fragmentUniform(float opacity, bool,
                              const PhColor &tint) const override {
    return PhSpriteMaterial2d::fragmentUniform(opacity, false, color * tint);
  }
};
} // namespace

struct PhSolidColorComponent2d::Impl {
  mutable SolidColorMaterial2d material;
};

PhSolidColorComponent2d::PhSolidColorComponent2d()
    : _impl(std::make_unique<Impl>()) {}
PhSolidColorComponent2d::~PhSolidColorComponent2d() = default;

PhColor PhSolidColorComponent2d::getColor() const {
  return _impl->material.color;
}

void PhSolidColorComponent2d::setColor(const PhColor &color) {
  if (_impl->material.color == color)
    return;
  _impl->material.color = color;
  notifyPropertyChanged("color");
}

PhMaterial2d *PhSolidColorComponent2d::material() const {
  return &_impl->material;
}

PH_REGISTRATION {
  PhType<PhSolidColorComponent2d>("SolidColorComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Solid Color")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhMaterialProvider2d::Role))
      .property("color", &PhSolidColorComponent2d::getColor,
                &PhSolidColorComponent2d::setColor);
}
