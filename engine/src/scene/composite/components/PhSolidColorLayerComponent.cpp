#include "scene/composite/components/PhSolidColorLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhSpriteMaterial2d.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"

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

struct PhSolidColorLayerComponent::Impl {
  mutable SolidColorMaterial2d material;
};

PhSolidColorLayerComponent::PhSolidColorLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhSolidColorLayerComponent::~PhSolidColorLayerComponent() = default;

PhColor PhSolidColorLayerComponent::color() const {
  return _impl->material.color;
}

void PhSolidColorLayerComponent::setColor(const PhColor &color) {
  if (_impl->material.color == color)
    return;
  _impl->material.color = color;
  notifyPropertyChanged("color");
}

PhMaterial2d *PhSolidColorLayerComponent::material() const {
  return &_impl->material;
}

PH_REGISTRATION {
  PhType<PhSolidColorLayerComponent>("SolidColorLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::NodePreset, "Solid Color")
      .type_meta(PhMeta::PresetCategory, "Composite")
      .type_meta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhMaterialProvider2d::Role))
      .property("color", &PhSolidColorLayerComponent::color,
                &PhSolidColorLayerComponent::setColor);
}
