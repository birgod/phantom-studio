#include "PhMaterial3dResource.hpp"
#include "PhReflection.hpp"

struct PhMaterial3dResource::Impl {
  BlendMode blendMode = BlendMode::Opaque;
  CullMode cullMode = CullMode::Back;
  bool depthWrite = true;
  bool depthTest = true;
};

PhMaterial3dResource::PhMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhMaterial3dResource::~PhMaterial3dResource() = default;

PhMaterial3dResource::BlendMode PhMaterial3dResource::getBlendMode() const {
  return _impl->blendMode;
}
void PhMaterial3dResource::setBlendMode(BlendMode m) { _impl->blendMode = m; }

PhMaterial3dResource::CullMode PhMaterial3dResource::getCullMode() const {
  return _impl->cullMode;
}
void PhMaterial3dResource::setCullMode(CullMode m) { _impl->cullMode = m; }

bool PhMaterial3dResource::getDepthWrite() const { return _impl->depthWrite; }
void PhMaterial3dResource::setDepthWrite(bool v) { _impl->depthWrite = v; }

bool PhMaterial3dResource::getDepthTest() const { return _impl->depthTest; }
void PhMaterial3dResource::setDepthTest(bool v) { _impl->depthTest = v; }

PH_REGISTRATION {
  PhType<PhMaterial3dResource>("PhMaterial3dResource")
      .base_class<PhResource>()
      .type_meta("category", "Material")
      .type_meta("assetKind", "material")
      .type_meta("assetPreview", "material")
      .type_meta("assetIcon", "sphere")
      .type_meta("assetColor", "#f0a070");
}
