#include "PhEdgeBlendComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhEdgeBlendMaterial2d.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhRendererComponent2d.hpp"
#include "PhShape2d.hpp"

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

const PhShape2d *PhEdgeBlendComponent2d::shape() const { return &_impl->shape; }

PhMaterial2d *PhEdgeBlendComponent2d::material() const {
  return &_impl->material;
}

void PhEdgeBlendComponent2d::onStart() {
  auto *node = getNode();
  auto *renderer = node ? node->getComponent<PhRendererComponent2d>() : nullptr;
  // Only from the default. A ramp drawn with alpha-over paints a grey rectangle
  // over the show, so Multiply is the mode that makes this mean anything -- but
  // an author who chose something else chose it, and this does not argue.
  if (renderer &&
      renderer->getBlendMode() == PhRendererComponent2d::BlendMode::Normal)
    renderer->setBlendMode(PhRendererComponent2d::BlendMode::Multiply);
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
      .property("blend", &PhEdgeBlendComponent2d::getBlend,
                &PhEdgeBlendComponent2d::setBlend);
}
