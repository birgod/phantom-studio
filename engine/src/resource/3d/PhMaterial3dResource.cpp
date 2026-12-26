#include "resource/3d/PhMaterial3dResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhCutoutShader.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhVertexOffset.hpp"

float PhMaterialRenderContext::facing() const {
  if (lighting && lighting->isLaidOut)
    return 2.0f;
  return mirrored ? 1.0f : 0.0f;
}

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

std::unique_ptr<const PhCutoutShader>
PhMaterial3dResource::cutoutShader(double /*time*/) const {
  return nullptr;
}

std::unique_ptr<const PhVertexOffset>
PhMaterial3dResource::vertexOffset(double /*time*/) const {
  return nullptr;
}

PH_REGISTRATION {
  PhType<PhMaterial3dResource>("Material3dResource")
      .module("Resource")
      .base<PhResource>()
      .property("renderOrder", &PhMaterial3dResource::renderOrder,
                &PhMaterial3dResource::setRenderOrder)
      .meta(PhMeta::Description,
            "Where it draws among the transparent surfaces, which no depth "
            "sorts: lower first, ties as they come.")
      .readOnlyProperty("transparent", &PhMaterial3dResource::isTransparent)
      .typeMeta(PhMeta::Category, "Material")
      .typeMeta(PhMeta::AssetKind, "material")
      .typeMeta(PhMeta::AssetPreview, "material")
      .typeMeta(PhMeta::AssetIcon, "sphere")
      .typeMeta(PhMeta::AssetColor, "#f0a070");
}
