#include "resource/3d/PhLitMaterial3dResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhSnapshot.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>

// Fragment uniform block — must match surface.frag.hlsl MaterialBlock under
// PH_SURFACE_LIT (std140, 160 bytes).
struct LitMaterialBlock {
  float baseColor[4];     // rgb=colour, a=opacity
  float litParams[4];     // specular, shininess, emissionLuminance
  float cameraPos[4];     // xyz=camera world position, w=1 when mirrored
  float emissionColor[4]; // rgb=emissive
  int32_t flags[4];       // useBaseColor, useNormal, emissionMapFlag,
                          // base colour map holds linear light
  float uvAxes[3][4];     // PhUvPlacement::axes of each map
  float uvOffsets[2][4];  // two to a vector
};
static_assert(sizeof(LitMaterialBlock) == 160,
              "LitMaterialBlock must be 160 bytes");

// What a draw reads, written by the setters on the engine's thread. ⚠️ A
// setter that writes here calls publish(), or the change is never drawn.
struct LitMaterialParams {
  PhColor baseColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float specular = 0.2f;
  float shininess = 32.0f;
  PhVector2f uvScale = PhVector2f::Ones();
  PhColor emissionColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  float emissionLuminance = 0.0f;

  PhRef<PhTextureResource> baseColorMap;
  PhRef<PhTextureResource> normalMap;
  PhRef<PhTextureResource> emissionColorMap;
};

struct PhLitMaterial3dResource::Impl : LitMaterialParams {
  // The values as of the last setter, replaced whole: a draw on a scene's
  // thread reads one version from start to end.
  PhSnapshot<LitMaterialParams> drawn{
      std::make_shared<const LitMaterialParams>()};
  void publish() {
    drawn.set(std::make_shared<const LitMaterialParams>(
        static_cast<const LitMaterialParams &>(*this)));
  }
};

PhLitMaterial3dResource::PhLitMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhLitMaterial3dResource::~PhLitMaterial3dResource() = default;

PhColor PhLitMaterial3dResource::baseColor() const { return _impl->baseColor; }
void PhLitMaterial3dResource::setBaseColor(const PhColor &color) {
  if (_impl->baseColor == color)
    return;
  _impl->baseColor = color;
  _impl->publish();
  notifyPropertyChanged("baseColor");
}

float PhLitMaterial3dResource::specular() const { return _impl->specular; }
void PhLitMaterial3dResource::setSpecular(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->specular == v)
    return;
  _impl->specular = v;
  _impl->publish();
  notifyPropertyChanged("specular");
}

float PhLitMaterial3dResource::shininess() const { return _impl->shininess; }
void PhLitMaterial3dResource::setShininess(float v) {
  // Below 1 the exponent widens the highlight over the whole hemisphere, which
  // reads as a flat wash rather than a highlight.
  v = std::max(v, 1.0f);
  if (_impl->shininess == v)
    return;
  _impl->shininess = v;
  _impl->publish();
  notifyPropertyChanged("shininess");
}

PhVector2f PhLitMaterial3dResource::uvScale() const { return _impl->uvScale; }
void PhLitMaterial3dResource::setUvScale(const PhVector2f &s) {
  if (_impl->uvScale == s)
    return;
  _impl->uvScale = s;
  _impl->publish();
  notifyPropertyChanged("uvScale");
}

PhColor PhLitMaterial3dResource::emissionColor() const {
  return _impl->emissionColor;
}
void PhLitMaterial3dResource::setEmissionColor(const PhColor &color) {
  if (_impl->emissionColor == color)
    return;
  _impl->emissionColor = color;
  _impl->publish();
  notifyPropertyChanged("emissionColor");
}

float PhLitMaterial3dResource::emissionLuminance() const {
  return _impl->emissionLuminance;
}
void PhLitMaterial3dResource::setEmissionLuminance(float v) {
  if (_impl->emissionLuminance == v)
    return;
  _impl->emissionLuminance = v;
  _impl->publish();
  notifyPropertyChanged("emissionLuminance");
}

void PhLitMaterial3dResource::setBaseColorMap(PhRef<PhTextureResource> t) {
  if (_impl->baseColorMap.shared() == t.shared())
    return;
  _impl->baseColorMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("baseColorMap");
}
void PhLitMaterial3dResource::setNormalMap(PhRef<PhTextureResource> t) {
  if (_impl->normalMap.shared() == t.shared())
    return;
  _impl->normalMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("normalMap");
}
void PhLitMaterial3dResource::setEmissionColorMap(PhRef<PhTextureResource> t) {
  if (_impl->emissionColorMap.shared() == t.shared())
    return;
  _impl->emissionColorMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("emissionColorMap");
}

PhRef<PhTextureResource> PhLitMaterial3dResource::baseColorMap() const {
  return _impl->baseColorMap.shared();
}
PhRef<PhTextureResource> PhLitMaterial3dResource::normalMap() const {
  return _impl->normalMap.shared();
}
PhRef<PhTextureResource> PhLitMaterial3dResource::emissionColorMap() const {
  return _impl->emissionColorMap.shared();
}

void PhLitMaterial3dResource::bindParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  const auto p = _impl->drawn.get();
  bindTexture(cb, 0, p->baseColorMap.shared());
  bindTexture(cb, 1, p->normalMap.shared());
  bindTexture(cb, 2, p->emissionColorMap.shared());

  LitMaterialBlock mb{};
  mb.baseColor[0] = p->baseColor.r;
  mb.baseColor[1] = p->baseColor.g;
  mb.baseColor[2] = p->baseColor.b;
  mb.baseColor[3] = p->baseColor.a;

  mb.litParams[0] = p->specular;
  mb.litParams[1] = p->shininess;
  mb.litParams[2] = p->emissionLuminance;
  mb.litParams[3] = alphaCutoff();

  mb.cameraPos[0] = ctx.cameraPosition.x();
  mb.cameraPos[1] = ctx.cameraPosition.y();
  mb.cameraPos[2] = ctx.cameraPosition.z();
  mb.cameraPos[3] = ctx.mirrored ? 1.0f : 0.0f;

  mb.emissionColor[0] = p->emissionColor.r;
  mb.emissionColor[1] = p->emissionColor.g;
  mb.emissionColor[2] = p->emissionColor.b;
  mb.emissionColor[3] = 1.0f;

  // The base colour slot always samples; the shared white texture stands in.
  mb.flags[0] = 1;
  mb.flags[1] = p->normalMap ? 1 : 0;
  mb.flags[2] = emissionMapFlag(p->emissionColorMap.shared());
  mb.flags[3] = bindsLinearLight(p->baseColorMap.shared()) ? 1 : 0;

  const PhUvPlacement lies{p->uvScale};
  for (auto &axes : mb.uvAxes)
    std::ranges::copy(lies.axes(), axes);

  PhByteArray mbData(reinterpret_cast<const uint8_t *>(&mb), sizeof(mb));
  cb.pushFragmentUniformData(0, mbData);
}

void PhLitMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  const auto p = _impl->drawn.get();
  bindTexture(cb, 0, p->baseColorMap.shared());
}

bool PhLitMaterial3dResource::hasLiveTexture() const {
  const auto p = _impl->drawn.get();
  for (const auto *map :
       {&p->baseColorMap, &p->normalMap, &p->emissionColorMap})
    if (*map && (*map)->isLive())
      return true;
  return false;
}

void PhLitMaterial3dResource::updateTextures() {
  const auto p = _impl->drawn.get();
  for (auto *map : {&p->baseColorMap, &p->normalMap, &p->emissionColorMap})
    if (*map)
      (*map)->update();
}

std::optional<PhMaterial3dResource::ShadowCutout>
PhLitMaterial3dResource::alphaSource() const {
  ShadowCutout out;
  out.texture = baseColorMap().shared();
  out.alpha = baseColor().a;
  out.placement.scale = uvScale();
  return out;
}

PH_REGISTRATION {
  PhType<PhLitMaterial3dResource>("LitMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base<PhSurfaceMaterial3dResource>()
      .property("baseColor", &PhLitMaterial3dResource::baseColor,
                &PhLitMaterial3dResource::setBaseColor)
      .property("specular", &PhLitMaterial3dResource::specular,
                &PhLitMaterial3dResource::setSpecular)
      .property("shininess", &PhLitMaterial3dResource::shininess,
                &PhLitMaterial3dResource::setShininess)
      .property("uvScale", &PhLitMaterial3dResource::uvScale,
                &PhLitMaterial3dResource::setUvScale)
      .property("emissionColor", &PhLitMaterial3dResource::emissionColor,
                &PhLitMaterial3dResource::setEmissionColor)
      .property("emissionLuminance",
                &PhLitMaterial3dResource::emissionLuminance,
                &PhLitMaterial3dResource::setEmissionLuminance)
      .property("baseColorMap", &PhLitMaterial3dResource::baseColorMap,
                &PhLitMaterial3dResource::setBaseColorMap)
      .meta(PhMeta::PictureUse, "Color")
      .property("normalMap", &PhLitMaterial3dResource::normalMap,
                &PhLitMaterial3dResource::setNormalMap)
      .meta(PhMeta::PictureUse, "Normal")
      .property("emissionColorMap", &PhLitMaterial3dResource::emissionColorMap,
                &PhLitMaterial3dResource::setEmissionColorMap)
      .meta(PhMeta::PictureUse, "Color");
}
