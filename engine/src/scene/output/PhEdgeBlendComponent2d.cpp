#include "PhEdgeBlendComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhEdgeBlendMaterial2d.hpp"
#include "PhReflection.hpp"

struct PhEdgeBlendComponent2d::Impl {
  // The material carries the blend, so there is one copy of it rather than a
  // value here mirrored into a material every frame.
  mutable PhEdgeBlendMaterial2d material;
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

PhMaterial2d *PhEdgeBlendComponent2d::material() const {
  return &_impl->material;
}

PH_REGISTRATION {
  PhType<PhEdgeBlendComponent2d>("EdgeBlendComponent2d")
      .module("SceneOutput")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Edge Blend")
      .type_meta(PhMeta::PresetCategory, "Output")
      // Only offered inside an output scene: how much two projectors
      // overlap is a fact about the room, not about the content.
      .type_meta(PhMeta::SceneKind, "Output")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhMaterialProvider2d::Role))
      .property("blend", &PhEdgeBlendComponent2d::getBlend,
                &PhEdgeBlendComponent2d::setBlend);
}
