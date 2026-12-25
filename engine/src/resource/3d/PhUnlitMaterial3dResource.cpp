#include "resource/3d/PhUnlitMaterial3dResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhSnapshot.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <cstdint>
#include <cstring>

// Fragment uniform block — must match surface.frag.hlsl MaterialBlock under
// PH_SURFACE_UNLIT (std140, 48 bytes).
struct UnlitMaterialBlock {
  float baseColor[4];
  int32_t flags[4];     // x=useBaseColorMap, y=the map holds linear light
  float unlitParams[4]; // x=alphaCutoff
};
static_assert(sizeof(UnlitMaterialBlock) == 48,
              "UnlitMaterialBlock must be 48 bytes");

// What a draw reads, written by the setters on the engine's thread. ⚠️ A
// setter that writes here calls publish(), or the change is never drawn.
struct UnlitMaterialParams {
  PhColor baseColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  PhRef<PhTextureResource> baseColorMap;
};

struct PhUnlitMaterial3dResource::Impl : UnlitMaterialParams {
  // The values as of the last setter, replaced whole: a draw on a scene's
  // thread reads one version from start to end.
  PhSnapshot<UnlitMaterialParams> drawn{
      std::make_shared<const UnlitMaterialParams>()};
  void publish() {
    drawn.set(std::make_shared<const UnlitMaterialParams>(
        static_cast<const UnlitMaterialParams &>(*this)));
  }
};

PhUnlitMaterial3dResource::PhUnlitMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhUnlitMaterial3dResource::~PhUnlitMaterial3dResource() = default;

PhColor PhUnlitMaterial3dResource::baseColor() const {
  return _impl->baseColor;
}
void PhUnlitMaterial3dResource::setBaseColor(const PhColor &color) {
  if (_impl->baseColor == color)
    return;
  _impl->baseColor = color;
  _impl->publish();
  notifyPropertyChanged("baseColor");
}

void PhUnlitMaterial3dResource::setBaseColorMap(PhRef<PhTextureResource> tex) {
  if (_impl->baseColorMap.shared() == tex.shared())
    return;
  _impl->baseColorMap = tex.shared();
  _impl->publish();
  notifyPropertyChanged("baseColorMap");
}

PhRef<PhTextureResource> PhUnlitMaterial3dResource::baseColorMap() const {
  return _impl->baseColorMap.shared();
}

void PhUnlitMaterial3dResource::bindParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  const auto p = _impl->drawn.get();
  (void)ctx;
  bindTexture(cb, 0, p->baseColorMap.shared());

  UnlitMaterialBlock mb{};
  mb.baseColor[0] = p->baseColor.r;
  mb.baseColor[1] = p->baseColor.g;
  mb.baseColor[2] = p->baseColor.b;
  mb.baseColor[3] = p->baseColor.a;
  mb.flags[0] = p->baseColorMap ? 1 : 0;
  mb.flags[1] = bindsLinearLight(p->baseColorMap.shared()) ? 1 : 0;
  mb.unlitParams[0] = alphaCutoff();

  PhByteArray mbData(reinterpret_cast<const uint8_t *>(&mb), sizeof(mb));
  cb.pushFragmentUniformData(0, mbData);
}

void PhUnlitMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  const auto p = _impl->drawn.get();
  bindTexture(cb, 0, p->baseColorMap.shared());
}

bool PhUnlitMaterial3dResource::hasLiveTexture() const {
  const auto p = _impl->drawn.get();
  return p->baseColorMap && p->baseColorMap->isLive();
}

void PhUnlitMaterial3dResource::updateTextures() {
  const auto p = _impl->drawn.get();
  if (p->baseColorMap)
    p->baseColorMap->update();
}

std::optional<PhMaterial3dResource::ShadowCutout>
PhUnlitMaterial3dResource::alphaSource() const {
  ShadowCutout out;
  out.texture = baseColorMap().shared();
  out.alpha = baseColor().a;
  return out;
}

PH_REGISTRATION {
  PhType<PhUnlitMaterial3dResource>("UnlitMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base<PhSurfaceMaterial3dResource>()
      .property("baseColor", &PhUnlitMaterial3dResource::baseColor,
                &PhUnlitMaterial3dResource::setBaseColor)
      .property("baseColorMap", &PhUnlitMaterial3dResource::baseColorMap,
                &PhUnlitMaterial3dResource::setBaseColorMap)
      .meta(PhMeta::PictureUse, "Color");
}
