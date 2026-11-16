#include "resource/3d/PhMaterial3dResource.hpp"

#include "reflection/PhReflection.hpp"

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
  PhType<PhMaterial3dResource>("Material3dResource")
      .module("Resource")
      .base_class<PhResource>()
      .begin_enum<PhMaterial3dResource::BlendMode>("BlendMode")
      .value("Opaque", PhMaterial3dResource::BlendMode::Opaque)
      .value("Transparent", PhMaterial3dResource::BlendMode::Transparent)
      .value("Additive", PhMaterial3dResource::BlendMode::Additive)
      .end_enum()
      .begin_enum<PhMaterial3dResource::CullMode>("CullMode")
      .value("Back", PhMaterial3dResource::CullMode::Back)
      .value("Front", PhMaterial3dResource::CullMode::Front)
      .value("None", PhMaterial3dResource::CullMode::None)
      .end_enum()
      .property("blendMode", &PhMaterial3dResource::getBlendMode,
                &PhMaterial3dResource::setBlendMode)
      .property("cullMode", &PhMaterial3dResource::getCullMode,
                &PhMaterial3dResource::setCullMode)
      .property("depthWrite", &PhMaterial3dResource::getDepthWrite,
                &PhMaterial3dResource::setDepthWrite)
      .property("depthTest", &PhMaterial3dResource::getDepthTest,
                &PhMaterial3dResource::setDepthTest)
      .readonly_property("transparent", &PhMaterial3dResource::isTransparent)
      .type_meta(PhMeta::Category, "Material")
      .type_meta(PhMeta::AssetKind, "material")
      .type_meta(PhMeta::AssetPreview, "material")
      .type_meta(PhMeta::AssetIcon, "sphere")
      .type_meta(PhMeta::AssetColor, "#f0a070");
}
