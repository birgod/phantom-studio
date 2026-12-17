#include "scene/composite/components/PhEdgeBlendLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhEdgeBlendMaterial2d.hpp"
#include "render/PhShape2d.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/composite/PhLayer.hpp"

#include <algorithm>

struct PhEdgeBlendLayerComponent::Impl {
  // The material carries the blend, so there is one copy of it rather than a
  // value here mirrored into a material every frame.
  mutable PhEdgeBlendMaterial2d material;
  PhShape2d shape = PhShape2d::rect();
};

PhEdgeBlendLayerComponent::PhEdgeBlendLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhEdgeBlendLayerComponent::~PhEdgeBlendLayerComponent() = default;

const PhEdgeBlend &PhEdgeBlendLayerComponent::blend() const {
  return _impl->material.blend;
}

void PhEdgeBlendLayerComponent::setBlend(const PhEdgeBlend &blend) {
  _impl->material.blend = blend;
  notifyPropertyChanged("blend");
}

namespace {
// Widths are fractions of the node; gamma has to stay above zero or the ramp
// stops being one.
float clampWidth(float v) { return std::clamp(v, 0.0f, 1.0f); }
float clampGamma(float v) { return std::max(v, 0.01f); }
} // namespace

#define PH_EDGE_BLEND_ACCESSORS(name, Name, member, clamp)                     \
  float PhEdgeBlendLayerComponent::name() const {                              \
    return _impl->material.blend.member;                                       \
  }                                                                            \
  void PhEdgeBlendLayerComponent::set##Name(float value) {                     \
    value = clamp(value);                                                      \
    if (_impl->material.blend.member == value)                                 \
      return;                                                                  \
    _impl->material.blend.member = value;                                      \
    notifyPropertyChanged(#name);                                              \
  }

PH_EDGE_BLEND_ACCESSORS(widthLeft, WidthLeft, widthL, clampWidth)
PH_EDGE_BLEND_ACCESSORS(widthRight, WidthRight, widthR, clampWidth)
PH_EDGE_BLEND_ACCESSORS(widthTop, WidthTop, widthT, clampWidth)
PH_EDGE_BLEND_ACCESSORS(widthBottom, WidthBottom, widthB, clampWidth)
PH_EDGE_BLEND_ACCESSORS(gammaLeft, GammaLeft, gammaL, clampGamma)
PH_EDGE_BLEND_ACCESSORS(gammaRight, GammaRight, gammaR, clampGamma)
PH_EDGE_BLEND_ACCESSORS(gammaTop, GammaTop, gammaT, clampGamma)
PH_EDGE_BLEND_ACCESSORS(gammaBottom, GammaBottom, gammaB, clampGamma)

#undef PH_EDGE_BLEND_ACCESSORS

const PhShape2d *PhEdgeBlendLayerComponent::shape() const {
  return &_impl->shape;
}

PhMaterial2d *PhEdgeBlendLayerComponent::material() const {
  return &_impl->material;
}

PH_REGISTRATION {
  PhType<PhEdgeBlendLayerComponent>("EdgeBlendLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::NodePreset, "Edge Blend")
      .type_meta(PhMeta::PresetCategory, "Output")
      .type_meta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .type_meta(
          PhMeta::ExclusiveRoles,
          phExclusiveRoles(PhShapeProvider2d::Role, PhMaterialProvider2d::Role))
      // The widths are sliders: each is a fraction of the node with a real
      // 0..1 range, and a blend band is set by eye against the overlap on the
      // wall rather than by typing a number. The gammas below stay plain
      // fields -- they have no natural maximum to slide between.
      .property("widthLeft", &PhEdgeBlendLayerComponent::widthLeft,
                &PhEdgeBlendLayerComponent::setWidthLeft)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("widthRight", &PhEdgeBlendLayerComponent::widthRight,
                &PhEdgeBlendLayerComponent::setWidthRight)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("widthTop", &PhEdgeBlendLayerComponent::widthTop,
                &PhEdgeBlendLayerComponent::setWidthTop)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("widthBottom", &PhEdgeBlendLayerComponent::widthBottom,
                &PhEdgeBlendLayerComponent::setWidthBottom)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("gammaLeft", &PhEdgeBlendLayerComponent::gammaLeft,
                &PhEdgeBlendLayerComponent::setGammaLeft)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .property("gammaRight", &PhEdgeBlendLayerComponent::gammaRight,
                &PhEdgeBlendLayerComponent::setGammaRight)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .property("gammaTop", &PhEdgeBlendLayerComponent::gammaTop,
                &PhEdgeBlendLayerComponent::setGammaTop)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .property("gammaBottom", &PhEdgeBlendLayerComponent::gammaBottom,
                &PhEdgeBlendLayerComponent::setGammaBottom)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      // The stored value. Edited through the flat rows above; a value object
      // has no editor of its own, so showing it would be an empty row.
      .property("blend", &PhEdgeBlendLayerComponent::blend,
                &PhEdgeBlendLayerComponent::setBlend)
      .meta(PhMeta::EditorVisible, false);
}
