#include "resource/3d/PhMaterial3dResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

struct PhMaterial3dResource::Impl {
  int renderOrder = 0;
};

PhMaterial3dResource::PhMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhMaterial3dResource::~PhMaterial3dResource() = default;

int PhMaterial3dResource::renderOrder() const { return _impl->renderOrder; }

void PhMaterial3dResource::setRenderOrder(int order) {
  if (_impl->renderOrder == order)
    return;
  _impl->renderOrder = order;
  notifyPropertyChanged("renderOrder");
}

PH_REGISTRATION {
  PhType<PhMaterial3dResource>("Material3dResource")
      .module("Resource")
      .base_class<PhResource>()
      .property("renderOrder", &PhMaterial3dResource::renderOrder,
                &PhMaterial3dResource::setRenderOrder)
      .meta(PhMeta::Description,
            "Where it draws among the transparent surfaces, which no depth "
            "sorts: lower first, ties as they come.")
      .readonly_property("transparent", &PhMaterial3dResource::isTransparent)
      .type_meta(PhMeta::Category, "Material")
      .type_meta(PhMeta::AssetKind, "material")
      .type_meta(PhMeta::AssetPreview, "material")
      .type_meta(PhMeta::AssetIcon, "sphere")
      .type_meta(PhMeta::AssetColor, "#f0a070");
}
