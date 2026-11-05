#include "PhLitMaterial3dResource.hpp"
#include "PhByteArray.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhTextureResource.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>

// Fragment uniform block — must match surface.frag.hlsl MaterialBlock under
// PH_SURFACE_LIT (std140, 96 bytes).
struct LitMaterialBlock {
  float baseColor[4];     // rgb=colour, a=opacity
  float litParams[4];     // specular, shininess, emissionLuminance
  float cameraPos[4];     // xyz=camera world position
  float emissionColor[4]; // rgb=emissive
  int32_t flags[4];       // useBaseColor, useNormal, useEmissive
  float uvScaleOffset[4]; // xy=scale, zw=offset
};
static_assert(sizeof(LitMaterialBlock) == 96,
              "LitMaterialBlock must be 96 bytes");

struct PhLitMaterial3dResource::Impl {
  PhColor baseColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float specular = 0.2f;
  float shininess = 32.0f;
  PhVector2f uvScale = PhVector2f::Ones();
  PhColor emissionColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  float emissionLuminance = 0.0f;

  PhResourceClaim<PhTextureResource> baseColorMap;
  PhResourceClaim<PhTextureResource> normalMap;
  PhResourceClaim<PhTextureResource> emissionColorMap;
  bool active = false;
};

PhLitMaterial3dResource::PhLitMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhLitMaterial3dResource::~PhLitMaterial3dResource() = default;

PhColor PhLitMaterial3dResource::getBaseColor() const {
  return _impl->baseColor;
}
void PhLitMaterial3dResource::setBaseColor(const PhColor &color) {
  if (_impl->baseColor == color)
    return;
  _impl->baseColor = color;
  notifyPropertyChanged("baseColor");
}

float PhLitMaterial3dResource::getSpecular() const { return _impl->specular; }
void PhLitMaterial3dResource::setSpecular(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->specular == v)
    return;
  _impl->specular = v;
  notifyPropertyChanged("specular");
}

float PhLitMaterial3dResource::getShininess() const { return _impl->shininess; }
void PhLitMaterial3dResource::setShininess(float v) {
  // Below 1 the exponent widens the highlight over the whole hemisphere, which
  // reads as a flat wash rather than a highlight.
  v = std::max(v, 1.0f);
  if (_impl->shininess == v)
    return;
  _impl->shininess = v;
  notifyPropertyChanged("shininess");
}

PhVector2f PhLitMaterial3dResource::getUvScale() const {
  return _impl->uvScale;
}
void PhLitMaterial3dResource::setUvScale(const PhVector2f &s) {
  if (_impl->uvScale == s)
    return;
  _impl->uvScale = s;
  notifyPropertyChanged("uvScale");
}

PhColor PhLitMaterial3dResource::getEmissionColor() const {
  return _impl->emissionColor;
}
void PhLitMaterial3dResource::setEmissionColor(const PhColor &color) {
  if (_impl->emissionColor == color)
    return;
  _impl->emissionColor = color;
  notifyPropertyChanged("emissionColor");
}

float PhLitMaterial3dResource::getEmissionLuminance() const {
  return _impl->emissionLuminance;
}
void PhLitMaterial3dResource::setEmissionLuminance(float v) {
  if (_impl->emissionLuminance == v)
    return;
  _impl->emissionLuminance = v;
  notifyPropertyChanged("emissionLuminance");
}

void PhLitMaterial3dResource::setBaseColorMap(
    PhSharedRef<PhTextureResource> t) {
  if (_impl->baseColorMap.shared() == t.shared())
    return;
  _impl->baseColorMap.set(t.shared());
  _impl->baseColorMap.setActive(_impl->active);
  notifyPropertyChanged("baseColorMap");
}
void PhLitMaterial3dResource::setNormalMap(PhSharedRef<PhTextureResource> t) {
  if (_impl->normalMap.shared() == t.shared())
    return;
  _impl->normalMap.set(t.shared());
  _impl->normalMap.setActive(_impl->active);
  notifyPropertyChanged("normalMap");
}
void PhLitMaterial3dResource::setEmissionColorMap(
    PhSharedRef<PhTextureResource> t) {
  if (_impl->emissionColorMap.shared() == t.shared())
    return;
  _impl->emissionColorMap.set(t.shared());
  _impl->emissionColorMap.setActive(_impl->active);
  notifyPropertyChanged("emissionColorMap");
}

PhSharedRef<PhTextureResource>
PhLitMaterial3dResource::getBaseColorMap() const {
  return _impl->baseColorMap.shared();
}
PhSharedRef<PhTextureResource> PhLitMaterial3dResource::getNormalMap() const {
  return _impl->normalMap.shared();
}
PhSharedRef<PhTextureResource>
PhLitMaterial3dResource::getEmissionColorMap() const {
  return _impl->emissionColorMap.shared();
}

void PhLitMaterial3dResource::bindParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  bindTexture(cb, 0, _impl->baseColorMap.shared());
  bindTexture(cb, 1, _impl->normalMap.shared());
  bindTexture(cb, 2, _impl->emissionColorMap.shared());

  LitMaterialBlock mb{};
  mb.baseColor[0] = _impl->baseColor.r;
  mb.baseColor[1] = _impl->baseColor.g;
  mb.baseColor[2] = _impl->baseColor.b;
  mb.baseColor[3] = _impl->baseColor.a;

  mb.litParams[0] = _impl->specular;
  mb.litParams[1] = _impl->shininess;
  mb.litParams[2] = _impl->emissionLuminance;

  mb.cameraPos[0] = ctx.cameraPosition.x();
  mb.cameraPos[1] = ctx.cameraPosition.y();
  mb.cameraPos[2] = ctx.cameraPosition.z();

  mb.emissionColor[0] = _impl->emissionColor.r;
  mb.emissionColor[1] = _impl->emissionColor.g;
  mb.emissionColor[2] = _impl->emissionColor.b;
  mb.emissionColor[3] = 1.0f;

  // The base colour slot always samples; the shared white texture stands in.
  mb.flags[0] = 1;
  mb.flags[1] = _impl->normalMap ? 1 : 0;
  mb.flags[2] = _impl->emissionColorMap ? 1 : 0;

  mb.uvScaleOffset[0] = _impl->uvScale.x();
  mb.uvScaleOffset[1] = _impl->uvScale.y();

  PhByteArray mbData(reinterpret_cast<const uint8_t *>(&mb), sizeof(mb));
  cb.pushFragmentUniformData(0, mbData);
}

void PhLitMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  bindTexture(cb, 0, _impl->baseColorMap.shared());
}

bool PhLitMaterial3dResource::hasLiveTexture() const {
  for (const auto *map :
       {&_impl->baseColorMap, &_impl->normalMap, &_impl->emissionColorMap})
    if (*map && (*map)->isLive())
      return true;
  return false;
}

void PhLitMaterial3dResource::updateTextures() {
  for (auto *map :
       {&_impl->baseColorMap, &_impl->normalMap, &_impl->emissionColorMap})
    if (*map)
      (*map)->update();
}

void PhLitMaterial3dResource::onEnable() {
  _impl->active = true;
  _impl->baseColorMap.setActive(true);
  _impl->normalMap.setActive(true);
  _impl->emissionColorMap.setActive(true);
}

void PhLitMaterial3dResource::onDisable() {
  _impl->active = false;
  _impl->baseColorMap.setActive(false);
  _impl->normalMap.setActive(false);
  _impl->emissionColorMap.setActive(false);
}

PH_REGISTRATION {
  PhType<PhLitMaterial3dResource>("LitMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhSurfaceMaterial3dResource>()
      .property("baseColor", &PhLitMaterial3dResource::getBaseColor,
                &PhLitMaterial3dResource::setBaseColor)
      .property("specular", &PhLitMaterial3dResource::getSpecular,
                &PhLitMaterial3dResource::setSpecular)
      .property("shininess", &PhLitMaterial3dResource::getShininess,
                &PhLitMaterial3dResource::setShininess)
      .property("uvScale", &PhLitMaterial3dResource::getUvScale,
                &PhLitMaterial3dResource::setUvScale)
      .property("emissionColor", &PhLitMaterial3dResource::getEmissionColor,
                &PhLitMaterial3dResource::setEmissionColor)
      .property("emissionLuminance",
                &PhLitMaterial3dResource::getEmissionLuminance,
                &PhLitMaterial3dResource::setEmissionLuminance)
      .property("baseColorMap", &PhLitMaterial3dResource::getBaseColorMap,
                &PhLitMaterial3dResource::setBaseColorMap)
      .property("normalMap", &PhLitMaterial3dResource::getNormalMap,
                &PhLitMaterial3dResource::setNormalMap)
      .property("emissionColorMap",
                &PhLitMaterial3dResource::getEmissionColorMap,
                &PhLitMaterial3dResource::setEmissionColorMap);
}
