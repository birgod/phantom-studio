#include "PhPbrMaterial3dResource.hpp"
#include "PhByteArray.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTextureResource.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>

// Fragment uniform block — must match surface.frag.hlsl MaterialBlock under
// PH_SURFACE_PBR (std140, 160 bytes). Scene lighting is a separate per-frame
// block at slot 1; this one is per-draw.
struct PbrMaterialBlock {
  float baseColor[4]; // rgb=colour, a=opacity
  float pbrParams[4]; // metallic, roughness, occlusion, emissiveStrength
  float cameraPos[4]; // xyz=camera world position
  int32_t flags[4];   // useBaseColor, useNormal, useMetallicRoughness, useAO
  float emissiveColor[4];  // rgb=emissive
  int32_t flags2[4];       // x=useEmissive
  float uvScaleOffset[4];  // xy=scale, zw=offset
  float specularParams[4]; // specularWeight, specularIor, diffuseRoughness
  float specularColor[4];  // rgb=specular tint
  float coatParams[4];     // coatWeight, coatRoughness, coatIor
};
static_assert(sizeof(PbrMaterialBlock) == 160,
              "PbrMaterialBlock must be 160 bytes");

struct PhPbrMaterial3dResource::Impl {
  PhColor baseColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float metallic = 0.0f;
  float roughness = 0.5f;
  float ao = 1.0f;
  float diffuseRoughness = 0.0f;

  // 1.5 is the reflectance of common dielectrics (plastic, glass), and the
  // 0.04 that hardcoded PBR shaders use is exactly what it evaluates to.
  float specularWeight = 1.0f;
  float specularIor = 1.5f;
  PhColor specularColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);

  float coatWeight = 0.0f;
  float coatRoughness = 0.1f;
  float coatIor = 1.5f;

  PhVector2f uvScale = PhVector2f::Ones();
  PhColor emissiveColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  float emissiveStrength = 0.0f;

  PhResourceRef<PhTextureResource> albedoMap;
  PhResourceRef<PhTextureResource> normalMap;
  PhResourceRef<PhTextureResource> metallicRoughnessMap;
  PhResourceRef<PhTextureResource> aoMap;
  PhResourceRef<PhTextureResource> emissiveMap;
  bool active = false;
};

PhPbrMaterial3dResource::PhPbrMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhPbrMaterial3dResource::~PhPbrMaterial3dResource() = default;

// ── Scalar properties ────────────────────────────────────────────────────────

PhColor PhPbrMaterial3dResource::getBaseColor() const {
  return _impl->baseColor;
}
void PhPbrMaterial3dResource::setBaseColor(const PhColor &c) {
  if (_impl->baseColor == c)
    return;
  _impl->baseColor = c;
  notifyPropertyChanged("baseColor");
}

float PhPbrMaterial3dResource::getMetallic() const { return _impl->metallic; }
void PhPbrMaterial3dResource::setMetallic(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->metallic == v)
    return;
  _impl->metallic = v;
  notifyPropertyChanged("metallic");
}

float PhPbrMaterial3dResource::getRoughness() const { return _impl->roughness; }
void PhPbrMaterial3dResource::setRoughness(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->roughness == v)
    return;
  _impl->roughness = v;
  notifyPropertyChanged("roughness");
}

float PhPbrMaterial3dResource::getAO() const { return _impl->ao; }
void PhPbrMaterial3dResource::setAO(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->ao == v)
    return;
  _impl->ao = v;
  notifyPropertyChanged("ao");
}

float PhPbrMaterial3dResource::getDiffuseRoughness() const {
  return _impl->diffuseRoughness;
}
void PhPbrMaterial3dResource::setDiffuseRoughness(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->diffuseRoughness == v)
    return;
  _impl->diffuseRoughness = v;
  notifyPropertyChanged("diffuseRoughness");
}

float PhPbrMaterial3dResource::getSpecularWeight() const {
  return _impl->specularWeight;
}
void PhPbrMaterial3dResource::setSpecularWeight(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->specularWeight == v)
    return;
  _impl->specularWeight = v;
  notifyPropertyChanged("specularWeight");
}

float PhPbrMaterial3dResource::getSpecularIor() const {
  return _impl->specularIor;
}
void PhPbrMaterial3dResource::setSpecularIor(float v) {
  // Below 1 there is no boundary to reflect off; the shader would produce a
  // negative reflectance.
  v = std::clamp(v, 1.0f, 5.0f);
  if (_impl->specularIor == v)
    return;
  _impl->specularIor = v;
  notifyPropertyChanged("specularIor");
}

PhColor PhPbrMaterial3dResource::getSpecularColor() const {
  return _impl->specularColor;
}
void PhPbrMaterial3dResource::setSpecularColor(const PhColor &c) {
  if (_impl->specularColor == c)
    return;
  _impl->specularColor = c;
  notifyPropertyChanged("specularColor");
}

float PhPbrMaterial3dResource::getCoatWeight() const {
  return _impl->coatWeight;
}
void PhPbrMaterial3dResource::setCoatWeight(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->coatWeight == v)
    return;
  _impl->coatWeight = v;
  notifyPropertyChanged("coatWeight");
}

float PhPbrMaterial3dResource::getCoatRoughness() const {
  return _impl->coatRoughness;
}
void PhPbrMaterial3dResource::setCoatRoughness(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->coatRoughness == v)
    return;
  _impl->coatRoughness = v;
  notifyPropertyChanged("coatRoughness");
}

float PhPbrMaterial3dResource::getCoatIor() const { return _impl->coatIor; }
void PhPbrMaterial3dResource::setCoatIor(float v) {
  v = std::clamp(v, 1.0f, 5.0f);
  if (_impl->coatIor == v)
    return;
  _impl->coatIor = v;
  notifyPropertyChanged("coatIor");
}

PhVector2f PhPbrMaterial3dResource::getUvScale() const {
  return _impl->uvScale;
}
void PhPbrMaterial3dResource::setUvScale(const PhVector2f &s) {
  if (_impl->uvScale == s)
    return;
  _impl->uvScale = s;
  notifyPropertyChanged("uvScale");
}

PhColor PhPbrMaterial3dResource::getEmissiveColor() const {
  return _impl->emissiveColor;
}
void PhPbrMaterial3dResource::setEmissiveColor(const PhColor &c) {
  if (_impl->emissiveColor == c)
    return;
  _impl->emissiveColor = c;
  notifyPropertyChanged("emissiveColor");
}

float PhPbrMaterial3dResource::getEmissiveStrength() const {
  return _impl->emissiveStrength;
}
void PhPbrMaterial3dResource::setEmissiveStrength(float v) {
  if (_impl->emissiveStrength == v)
    return;
  _impl->emissiveStrength = v;
  notifyPropertyChanged("emissiveStrength");
}

// ── Texture maps ─────────────────────────────────────────────────────────────

void PhPbrMaterial3dResource::setAlbedoMap(PhSharedRef<PhTextureResource> t) {
  if (_impl->albedoMap.shared() == t.shared())
    return;
  _impl->albedoMap.set(t.shared());
  _impl->albedoMap.setActive(_impl->active);
  notifyPropertyChanged("albedoMap");
}
void PhPbrMaterial3dResource::setNormalMap(PhSharedRef<PhTextureResource> t) {
  if (_impl->normalMap.shared() == t.shared())
    return;
  _impl->normalMap.set(t.shared());
  _impl->normalMap.setActive(_impl->active);
  notifyPropertyChanged("normalMap");
}
void PhPbrMaterial3dResource::setMetallicRoughnessMap(
    PhSharedRef<PhTextureResource> t) {
  if (_impl->metallicRoughnessMap.shared() == t.shared())
    return;
  _impl->metallicRoughnessMap.set(t.shared());
  _impl->metallicRoughnessMap.setActive(_impl->active);
  notifyPropertyChanged("metallicRoughnessMap");
}
void PhPbrMaterial3dResource::setAOMap(PhSharedRef<PhTextureResource> t) {
  if (_impl->aoMap.shared() == t.shared())
    return;
  _impl->aoMap.set(t.shared());
  _impl->aoMap.setActive(_impl->active);
  notifyPropertyChanged("aoMap");
}
void PhPbrMaterial3dResource::setEmissiveMap(PhSharedRef<PhTextureResource> t) {
  if (_impl->emissiveMap.shared() == t.shared())
    return;
  _impl->emissiveMap.set(t.shared());
  _impl->emissiveMap.setActive(_impl->active);
  notifyPropertyChanged("emissiveMap");
}

PhSharedRef<PhTextureResource> PhPbrMaterial3dResource::getAlbedoMap() const {
  return _impl->albedoMap.shared();
}
PhSharedRef<PhTextureResource> PhPbrMaterial3dResource::getNormalMap() const {
  return _impl->normalMap.shared();
}
PhSharedRef<PhTextureResource>
PhPbrMaterial3dResource::getMetallicRoughnessMap() const {
  return _impl->metallicRoughnessMap.shared();
}
PhSharedRef<PhTextureResource> PhPbrMaterial3dResource::getAOMap() const {
  return _impl->aoMap.shared();
}
PhSharedRef<PhTextureResource> PhPbrMaterial3dResource::getEmissiveMap() const {
  return _impl->emissiveMap.shared();
}

// ── Binding ──────────────────────────────────────────────────────────────────

void PhPbrMaterial3dResource::bindParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  bindTexture(cb, 0, _impl->albedoMap.shared());
  bindTexture(cb, 1, _impl->normalMap.shared());
  bindTexture(cb, 2, _impl->emissiveMap.shared());
  bindTexture(cb, 3, _impl->metallicRoughnessMap.shared());
  bindTexture(cb, 4, _impl->aoMap.shared());

  PbrMaterialBlock mb{};
  mb.baseColor[0] = _impl->baseColor.r;
  mb.baseColor[1] = _impl->baseColor.g;
  mb.baseColor[2] = _impl->baseColor.b;
  mb.baseColor[3] = _impl->baseColor.a;

  mb.pbrParams[0] = _impl->metallic;
  mb.pbrParams[1] = _impl->roughness;
  mb.pbrParams[2] = _impl->ao;
  mb.pbrParams[3] = _impl->emissiveStrength;

  mb.cameraPos[0] = ctx.cameraPosition.x();
  mb.cameraPos[1] = ctx.cameraPosition.y();
  mb.cameraPos[2] = ctx.cameraPosition.z();

  // The base colour slot always samples: the shared white texture stands in
  // when no map is set, so there is no branch to take.
  mb.flags[0] = 1;
  mb.flags[1] = _impl->normalMap ? 1 : 0;
  mb.flags[2] = _impl->metallicRoughnessMap ? 1 : 0;
  mb.flags[3] = _impl->aoMap ? 1 : 0;

  mb.emissiveColor[0] = _impl->emissiveColor.r;
  mb.emissiveColor[1] = _impl->emissiveColor.g;
  mb.emissiveColor[2] = _impl->emissiveColor.b;
  mb.emissiveColor[3] = 1.0f;

  mb.flags2[0] = _impl->emissiveMap ? 1 : 0;

  mb.uvScaleOffset[0] = _impl->uvScale.x();
  mb.uvScaleOffset[1] = _impl->uvScale.y();

  mb.specularParams[0] = _impl->specularWeight;
  mb.specularParams[1] = _impl->specularIor;
  mb.specularParams[2] = _impl->diffuseRoughness;

  mb.specularColor[0] = _impl->specularColor.r;
  mb.specularColor[1] = _impl->specularColor.g;
  mb.specularColor[2] = _impl->specularColor.b;
  mb.specularColor[3] = 1.0f;

  mb.coatParams[0] = _impl->coatWeight;
  mb.coatParams[1] = _impl->coatRoughness;
  mb.coatParams[2] = _impl->coatIor;

  PhByteArray mbData(reinterpret_cast<const uint8_t *>(&mb), sizeof(mb));
  cb.pushFragmentUniformData(0, mbData);
}

void PhPbrMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  bindTexture(cb, 0, _impl->albedoMap.shared());
}

void PhPbrMaterial3dResource::onEnable() {
  _impl->active = true;
  _impl->albedoMap.setActive(true);
  _impl->normalMap.setActive(true);
  _impl->metallicRoughnessMap.setActive(true);
  _impl->aoMap.setActive(true);
  _impl->emissiveMap.setActive(true);
}

void PhPbrMaterial3dResource::onDisable() {
  _impl->active = false;
  _impl->albedoMap.setActive(false);
  _impl->normalMap.setActive(false);
  _impl->metallicRoughnessMap.setActive(false);
  _impl->aoMap.setActive(false);
  _impl->emissiveMap.setActive(false);
}

PH_REGISTRATION {
  PhType<PhPbrMaterial3dResource>("PbrMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhSurfaceMaterial3dResource>()
      .property("baseColor", &PhPbrMaterial3dResource::getBaseColor,
                &PhPbrMaterial3dResource::setBaseColor)
      .property("metallic", &PhPbrMaterial3dResource::getMetallic,
                &PhPbrMaterial3dResource::setMetallic)
      .property("roughness", &PhPbrMaterial3dResource::getRoughness,
                &PhPbrMaterial3dResource::setRoughness)
      .property("ao", &PhPbrMaterial3dResource::getAO,
                &PhPbrMaterial3dResource::setAO)
      .property("diffuseRoughness",
                &PhPbrMaterial3dResource::getDiffuseRoughness,
                &PhPbrMaterial3dResource::setDiffuseRoughness)
      .property("specularWeight", &PhPbrMaterial3dResource::getSpecularWeight,
                &PhPbrMaterial3dResource::setSpecularWeight)
      .property("specularIor", &PhPbrMaterial3dResource::getSpecularIor,
                &PhPbrMaterial3dResource::setSpecularIor)
      .property("specularColor", &PhPbrMaterial3dResource::getSpecularColor,
                &PhPbrMaterial3dResource::setSpecularColor)
      .property("coatWeight", &PhPbrMaterial3dResource::getCoatWeight,
                &PhPbrMaterial3dResource::setCoatWeight)
      .property("coatRoughness", &PhPbrMaterial3dResource::getCoatRoughness,
                &PhPbrMaterial3dResource::setCoatRoughness)
      .property("coatIor", &PhPbrMaterial3dResource::getCoatIor,
                &PhPbrMaterial3dResource::setCoatIor)
      .property("uvScale", &PhPbrMaterial3dResource::getUvScale,
                &PhPbrMaterial3dResource::setUvScale)
      .property("emissiveColor", &PhPbrMaterial3dResource::getEmissiveColor,
                &PhPbrMaterial3dResource::setEmissiveColor)
      .property("emissiveStrength",
                &PhPbrMaterial3dResource::getEmissiveStrength,
                &PhPbrMaterial3dResource::setEmissiveStrength)
      .property("albedoMap", &PhPbrMaterial3dResource::getAlbedoMap,
                &PhPbrMaterial3dResource::setAlbedoMap)
      .property("normalMap", &PhPbrMaterial3dResource::getNormalMap,
                &PhPbrMaterial3dResource::setNormalMap)
      .property("metallicRoughnessMap",
                &PhPbrMaterial3dResource::getMetallicRoughnessMap,
                &PhPbrMaterial3dResource::setMetallicRoughnessMap)
      .property("aoMap", &PhPbrMaterial3dResource::getAOMap,
                &PhPbrMaterial3dResource::setAOMap)
      .property("emissiveMap", &PhPbrMaterial3dResource::getEmissiveMap,
                &PhPbrMaterial3dResource::setEmissiveMap);
}
