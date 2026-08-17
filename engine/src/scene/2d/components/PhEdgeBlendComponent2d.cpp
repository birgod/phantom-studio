#include "PhEdgeBlendComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhEdgeBlendMaterial2d.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhShape2d.hpp"
#include <algorithm>

struct PhEdgeBlendComponent2d::Impl {
  // The material carries the blend, so there is one copy of it rather than a
  // value here mirrored into a material every frame.
  mutable PhEdgeBlendMaterial2d material;
  PhShape2d shape = PhShape2d::rect();
};

PhEdgeBlendComponent2d::PhEdgeBlendComponent2d()
    : _impl(std::make_unique<Impl>()) {}
PhEdgeBlendComponent2d::~PhEdgeBlendComponent2d() = default;

const PhEdgeBlend &PhEdgeBlendComponent2d::getBlend() const {
  return _impl->material.blend;
}

void PhEdgeBlendComponent2d::setBlend(const PhEdgeBlend &blend) {
  _impl->material.blend = blend;
  notifyPropertyChanged("blend");
}

namespace {
// Widths are fractions of the node; gamma has to stay above zero or the ramp
// stops being one.
float clampWidth(float v) { return std::clamp(v, 0.0f, 1.0f); }
float clampGamma(float v) { return std::max(v, 0.01f); }
} // namespace

#define PH_EDGE_BLEND_ACCESSORS(Name, member, clamp)                           \
  float PhEdgeBlendComponent2d::get##Name() const {                            \
    return _impl->material.blend.member;                                       \
  }                                                                            \
  void PhEdgeBlendComponent2d::set##Name(float value) {                        \
    value = clamp(value);                                                      \
    if (_impl->material.blend.member == value)                                 \
      return;                                                                  \
    _impl->material.blend.member = value;                                      \
    notifyPropertyChanged(#Name);                                              \
  }

PH_EDGE_BLEND_ACCESSORS(WidthLeft, widthL, clampWidth)
PH_EDGE_BLEND_ACCESSORS(WidthRight, widthR, clampWidth)
PH_EDGE_BLEND_ACCESSORS(WidthTop, widthT, clampWidth)
PH_EDGE_BLEND_ACCESSORS(WidthBottom, widthB, clampWidth)
PH_EDGE_BLEND_ACCESSORS(GammaLeft, gammaL, clampGamma)
PH_EDGE_BLEND_ACCESSORS(GammaRight, gammaR, clampGamma)
PH_EDGE_BLEND_ACCESSORS(GammaTop, gammaT, clampGamma)
PH_EDGE_BLEND_ACCESSORS(GammaBottom, gammaB, clampGamma)

#undef PH_EDGE_BLEND_ACCESSORS

const PhShape2d *PhEdgeBlendComponent2d::shape() const { return &_impl->shape; }

PhMaterial2d *PhEdgeBlendComponent2d::material() const {
  return &_impl->material;
}

PH_REGISTRATION {
  PhType<PhEdgeBlendComponent2d>("EdgeBlendComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Edge Blend")
      .type_meta(PhMeta::PresetCategory, "Output")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(
          PhMeta::ExclusiveRoles,
          phExclusiveRoles(PhShapeProvider2d::Role, PhMaterialProvider2d::Role))
      // The widths are sliders: each is a fraction of the node with a real
      // 0..1 range, and a blend band is set by eye against the overlap on the
      // wall rather than by typing a number. The gammas below stay plain
      // fields -- they have no natural maximum to slide between.
      .property("widthLeft", &PhEdgeBlendComponent2d::getWidthLeft,
                &PhEdgeBlendComponent2d::setWidthLeft)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("widthRight", &PhEdgeBlendComponent2d::getWidthRight,
                &PhEdgeBlendComponent2d::setWidthRight)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("widthTop", &PhEdgeBlendComponent2d::getWidthTop,
                &PhEdgeBlendComponent2d::setWidthTop)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("widthBottom", &PhEdgeBlendComponent2d::getWidthBottom,
                &PhEdgeBlendComponent2d::setWidthBottom)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("gammaLeft", &PhEdgeBlendComponent2d::getGammaLeft,
                &PhEdgeBlendComponent2d::setGammaLeft)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .property("gammaRight", &PhEdgeBlendComponent2d::getGammaRight,
                &PhEdgeBlendComponent2d::setGammaRight)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .property("gammaTop", &PhEdgeBlendComponent2d::getGammaTop,
                &PhEdgeBlendComponent2d::setGammaTop)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .property("gammaBottom", &PhEdgeBlendComponent2d::getGammaBottom,
                &PhEdgeBlendComponent2d::setGammaBottom)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      // The stored value. Edited through the flat rows above; a value object
      // has no editor of its own, so showing it would be an empty row.
      .property("blend", &PhEdgeBlendComponent2d::getBlend,
                &PhEdgeBlendComponent2d::setBlend)
      .meta(PhMeta::EditorVisible, false);
}
