#include "PhUnlitMaterial3dResource.hpp"
#include "PhByteArray.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhTextureResource.hpp"
#include <cstdint>
#include <cstring>

// Fragment uniform block — must match surface.frag.hlsl MaterialBlock under
// PH_SURFACE_UNLIT (std140, 32 bytes).
struct UnlitMaterialBlock {
  float baseColor[4];
  int32_t flags[4]; // x=useBaseColorMap
};
static_assert(sizeof(UnlitMaterialBlock) == 32,
              "UnlitMaterialBlock must be 32 bytes");

struct PhUnlitMaterial3dResource::Impl {
  PhColor baseColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  PhResourceClaim<PhTextureResource> baseColorMap;
  bool active = false;
};

PhUnlitMaterial3dResource::PhUnlitMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhUnlitMaterial3dResource::~PhUnlitMaterial3dResource() = default;

PhColor PhUnlitMaterial3dResource::getBaseColor() const {
  return _impl->baseColor;
}
void PhUnlitMaterial3dResource::setBaseColor(const PhColor &color) {
  if (_impl->baseColor == color)
    return;
  _impl->baseColor = color;
  notifyPropertyChanged("baseColor");
}

void PhUnlitMaterial3dResource::setBaseColorMap(
    PhSharedRef<PhTextureResource> tex) {
  if (_impl->baseColorMap.shared() == tex.shared())
    return;
  _impl->baseColorMap.set(tex.shared());
  _impl->baseColorMap.setActive(_impl->active);
  notifyPropertyChanged("baseColorMap");
}

PhSharedRef<PhTextureResource>
PhUnlitMaterial3dResource::getBaseColorMap() const {
  return _impl->baseColorMap.shared();
}

void PhUnlitMaterial3dResource::bindParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  (void)ctx;
  bindTexture(cb, 0, _impl->baseColorMap.shared());

  UnlitMaterialBlock mb{};
  mb.baseColor[0] = _impl->baseColor.r;
  mb.baseColor[1] = _impl->baseColor.g;
  mb.baseColor[2] = _impl->baseColor.b;
  mb.baseColor[3] = _impl->baseColor.a;
  mb.flags[0] = _impl->baseColorMap ? 1 : 0;

  PhByteArray mbData(reinterpret_cast<const uint8_t *>(&mb), sizeof(mb));
  cb.pushFragmentUniformData(0, mbData);
}

void PhUnlitMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  bindTexture(cb, 0, _impl->baseColorMap.shared());
}

bool PhUnlitMaterial3dResource::hasLiveTexture() const {
  return _impl->baseColorMap && _impl->baseColorMap->isLive();
}

void PhUnlitMaterial3dResource::updateTextures() {
  if (_impl->baseColorMap)
    _impl->baseColorMap->update();
}

void PhUnlitMaterial3dResource::onEnable() {
  _impl->active = true;
  _impl->baseColorMap.setActive(true);
}

void PhUnlitMaterial3dResource::onDisable() {
  _impl->active = false;
  _impl->baseColorMap.setActive(false);
}

PH_REGISTRATION {
  PhType<PhUnlitMaterial3dResource>("UnlitMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhSurfaceMaterial3dResource>()
      .property("baseColor", &PhUnlitMaterial3dResource::getBaseColor,
                &PhUnlitMaterial3dResource::setBaseColor)
      .property("baseColorMap", &PhUnlitMaterial3dResource::getBaseColorMap,
                &PhUnlitMaterial3dResource::setBaseColorMap);
}
