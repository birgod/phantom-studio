#include "PhPbrMaterial3dResource.hpp"
#include "PhByteArray.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhTextureResource.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>

// Fragment uniform block — must match surface.frag.hlsl MaterialBlock under
// PH_SURFACE_PBR (std140, 160 bytes). Scene lighting is a separate per-frame
// block at slot 1; this one is per-draw.
struct PbrMaterialBlock {
  float baseColor[4];      // rgb=colour, a=opacity
  float surfaceParams[4];  // baseMetalness, specularRoughness,
                           // geometryOcclusion, emissionLuminance
  float cameraPos[4];      // xyz=camera world position
  int32_t flags[4];        // useBaseColor, useNormal,
                           // useMetalnessRoughness, useGeometryOcclusion
  float emissionColor[4];  // rgb=emission
  int32_t flags2[4];       // x=useEmissionColor
  float uvScaleOffset[4];  // xy=scale, zw=offset
  float specularParams[4]; // specularWeight, specularIor, baseDiffuseRoughness
  float specularColor[4];  // rgb=specular tint
  float coatParams[4];     // coatWeight, coatRoughness, coatIor
};
static_assert(sizeof(PbrMaterialBlock) == 160,
              "PbrMaterialBlock must be 160 bytes");

struct PhPbrMaterial3dResource::Impl {
  PhColor baseColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float baseMetalness = 0.0f;
  float baseDiffuseRoughness = 0.0f;

  float specularRoughness = 0.5f;
  // 1.5 is the reflectance of common dielectrics (plastic, glass), and the
  // 0.04 that hardcoded PBR shaders use is exactly what it evaluates to.
  float specularWeight = 1.0f;
  float specularIor = 1.5f;
  PhColor specularColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);

  float coatWeight = 0.0f;
  float coatRoughness = 0.1f;
  float coatIor = 1.5f;

  PhColor emissionColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  float emissionLuminance = 0.0f;

  float geometryOcclusion = 1.0f;
  PhVector2f uvScale = PhVector2f::Ones();

  PhResourceClaim<PhTextureResource> baseColorMap;
  PhResourceClaim<PhTextureResource> normalMap;
  PhResourceClaim<PhTextureResource> metalnessRoughnessMap;
  PhResourceClaim<PhTextureResource> geometryOcclusionMap;
  PhResourceClaim<PhTextureResource> emissionColorMap;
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

float PhPbrMaterial3dResource::getBaseMetalness() const {
  return _impl->baseMetalness;
}
void PhPbrMaterial3dResource::setBaseMetalness(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->baseMetalness == v)
    return;
  _impl->baseMetalness = v;
  notifyPropertyChanged("baseMetalness");
}

float PhPbrMaterial3dResource::getSpecularRoughness() const {
  return _impl->specularRoughness;
}
void PhPbrMaterial3dResource::setSpecularRoughness(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->specularRoughness == v)
    return;
  _impl->specularRoughness = v;
  notifyPropertyChanged("specularRoughness");
}

float PhPbrMaterial3dResource::getGeometryOcclusion() const {
  return _impl->geometryOcclusion;
}
void PhPbrMaterial3dResource::setGeometryOcclusion(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->geometryOcclusion == v)
    return;
  _impl->geometryOcclusion = v;
  notifyPropertyChanged("geometryOcclusion");
}

float PhPbrMaterial3dResource::getBaseDiffuseRoughness() const {
  return _impl->baseDiffuseRoughness;
}
void PhPbrMaterial3dResource::setBaseDiffuseRoughness(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->baseDiffuseRoughness == v)
    return;
  _impl->baseDiffuseRoughness = v;
  notifyPropertyChanged("baseDiffuseRoughness");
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

PhColor PhPbrMaterial3dResource::getEmissionColor() const {
  return _impl->emissionColor;
}
void PhPbrMaterial3dResource::setEmissionColor(const PhColor &c) {
  if (_impl->emissionColor == c)
    return;
  _impl->emissionColor = c;
  notifyPropertyChanged("emissionColor");
}

float PhPbrMaterial3dResource::getEmissionLuminance() const {
  return _impl->emissionLuminance;
}
void PhPbrMaterial3dResource::setEmissionLuminance(float v) {
  if (_impl->emissionLuminance == v)
    return;
  _impl->emissionLuminance = v;
  notifyPropertyChanged("emissionLuminance");
}

// ── Texture maps ─────────────────────────────────────────────────────────────

void PhPbrMaterial3dResource::setBaseColorMap(
    PhSharedRef<PhTextureResource> t) {
  if (_impl->baseColorMap.shared() == t.shared())
    return;
  _impl->baseColorMap.set(t.shared());
  _impl->baseColorMap.setActive(_impl->active);
  notifyPropertyChanged("baseColorMap");
}
void PhPbrMaterial3dResource::setNormalMap(PhSharedRef<PhTextureResource> t) {
  if (_impl->normalMap.shared() == t.shared())
    return;
  _impl->normalMap.set(t.shared());
  _impl->normalMap.setActive(_impl->active);
  notifyPropertyChanged("normalMap");
}
void PhPbrMaterial3dResource::setMetalnessRoughnessMap(
    PhSharedRef<PhTextureResource> t) {
  if (_impl->metalnessRoughnessMap.shared() == t.shared())
    return;
  _impl->metalnessRoughnessMap.set(t.shared());
  _impl->metalnessRoughnessMap.setActive(_impl->active);
  notifyPropertyChanged("metalnessRoughnessMap");
}
void PhPbrMaterial3dResource::setGeometryOcclusionMap(
    PhSharedRef<PhTextureResource> t) {
  if (_impl->geometryOcclusionMap.shared() == t.shared())
    return;
  _impl->geometryOcclusionMap.set(t.shared());
  _impl->geometryOcclusionMap.setActive(_impl->active);
  notifyPropertyChanged("geometryOcclusionMap");
}
void PhPbrMaterial3dResource::setEmissionColorMap(
    PhSharedRef<PhTextureResource> t) {
  if (_impl->emissionColorMap.shared() == t.shared())
    return;
  _impl->emissionColorMap.set(t.shared());
  _impl->emissionColorMap.setActive(_impl->active);
  notifyPropertyChanged("emissionColorMap");
}

PhSharedRef<PhTextureResource>
PhPbrMaterial3dResource::getBaseColorMap() const {
  return _impl->baseColorMap.shared();
}
PhSharedRef<PhTextureResource> PhPbrMaterial3dResource::getNormalMap() const {
  return _impl->normalMap.shared();
}
PhSharedRef<PhTextureResource>
PhPbrMaterial3dResource::getMetalnessRoughnessMap() const {
  return _impl->metalnessRoughnessMap.shared();
}
PhSharedRef<PhTextureResource>
PhPbrMaterial3dResource::getGeometryOcclusionMap() const {
  return _impl->geometryOcclusionMap.shared();
}
PhSharedRef<PhTextureResource>
PhPbrMaterial3dResource::getEmissionColorMap() const {
  return _impl->emissionColorMap.shared();
}

// ── Binding ──────────────────────────────────────────────────────────────────

void PhPbrMaterial3dResource::bindParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  bindTexture(cb, 0, _impl->baseColorMap.shared());
  bindTexture(cb, 1, _impl->normalMap.shared());
  bindTexture(cb, 2, _impl->emissionColorMap.shared());
  bindTexture(cb, 3, _impl->metalnessRoughnessMap.shared());
  bindTexture(cb, 4, _impl->geometryOcclusionMap.shared());

  PbrMaterialBlock mb{};
  mb.baseColor[0] = _impl->baseColor.r;
  mb.baseColor[1] = _impl->baseColor.g;
  mb.baseColor[2] = _impl->baseColor.b;
  mb.baseColor[3] = _impl->baseColor.a;

  mb.surfaceParams[0] = _impl->baseMetalness;
  mb.surfaceParams[1] = _impl->specularRoughness;
  mb.surfaceParams[2] = _impl->geometryOcclusion;
  mb.surfaceParams[3] = _impl->emissionLuminance;

  mb.cameraPos[0] = ctx.cameraPosition.x();
  mb.cameraPos[1] = ctx.cameraPosition.y();
  mb.cameraPos[2] = ctx.cameraPosition.z();

  // The base colour slot always samples: the shared white texture stands in
  // when no map is set, so there is no branch to take.
  mb.flags[0] = 1;
  mb.flags[1] = _impl->normalMap ? 1 : 0;
  mb.flags[2] = _impl->metalnessRoughnessMap ? 1 : 0;
  mb.flags[3] = _impl->geometryOcclusionMap ? 1 : 0;

  mb.emissionColor[0] = _impl->emissionColor.r;
  mb.emissionColor[1] = _impl->emissionColor.g;
  mb.emissionColor[2] = _impl->emissionColor.b;
  mb.emissionColor[3] = 1.0f;

  mb.flags2[0] = _impl->emissionColorMap ? 1 : 0;

  mb.uvScaleOffset[0] = _impl->uvScale.x();
  mb.uvScaleOffset[1] = _impl->uvScale.y();

  mb.specularParams[0] = _impl->specularWeight;
  mb.specularParams[1] = _impl->specularIor;
  mb.specularParams[2] = _impl->baseDiffuseRoughness;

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

// Fragment uniform block for the Lit shader, which is what the simple view
// draws PBR with. Must match surface.frag.hlsl under PH_SURFACE_LIT.
struct PbrAsLitBlock {
  float baseColor[4];
  float litParams[4]; // specular, shininess, emissionLuminance
  float cameraPos[4];
  float emissionColor[4];
  int32_t flags[4];       // useBaseColor, useNormal, useEmission
  float uvScaleOffset[4]; // xy=scale, zw=offset
};
static_assert(sizeof(PbrAsLitBlock) == 96, "PbrAsLitBlock must be 96 bytes");

void PhPbrMaterial3dResource::bindSimpleParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  // The Lit shader's three maps, in its order.
  bindTexture(cb, 0, _impl->baseColorMap.shared());
  bindTexture(cb, 1, _impl->normalMap.shared());
  bindTexture(cb, 2, _impl->emissionColorMap.shared());

  PbrAsLitBlock mb{};
  mb.baseColor[0] = _impl->baseColor.r;
  mb.baseColor[1] = _impl->baseColor.g;
  mb.baseColor[2] = _impl->baseColor.b;
  mb.baseColor[3] = _impl->baseColor.a;

  // Blinn-Phong has no metalness and no index of refraction, so the two
  // controls it does have are read off the ones that survive translation: a
  // metal reflects more, and a smooth surface reflects more tightly. Rough to
  // shininess is the usual reciprocal mapping.
  mb.litParams[0] =
      _impl->specularWeight * (0.25f + 0.75f * _impl->baseMetalness);
  mb.litParams[1] =
      2.0f /
      std::max(_impl->specularRoughness * _impl->specularRoughness, 1e-3f);
  mb.litParams[2] = _impl->emissionLuminance;

  mb.cameraPos[0] = ctx.cameraPosition.x();
  mb.cameraPos[1] = ctx.cameraPosition.y();
  mb.cameraPos[2] = ctx.cameraPosition.z();

  mb.emissionColor[0] = _impl->emissionColor.r;
  mb.emissionColor[1] = _impl->emissionColor.g;
  mb.emissionColor[2] = _impl->emissionColor.b;
  mb.emissionColor[3] = 1.0f;

  mb.flags[0] = 1;
  mb.flags[1] = _impl->normalMap ? 1 : 0;
  mb.flags[2] = _impl->emissionColorMap ? 1 : 0;

  mb.uvScaleOffset[0] = _impl->uvScale.x();
  mb.uvScaleOffset[1] = _impl->uvScale.y();

  PhByteArray data(reinterpret_cast<const uint8_t *>(&mb), sizeof(mb));
  cb.pushFragmentUniformData(0, data);
}

void PhPbrMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  bindTexture(cb, 0, _impl->baseColorMap.shared());
}

bool PhPbrMaterial3dResource::hasLiveTexture() const {
  for (const auto *map :
       {&_impl->baseColorMap, &_impl->normalMap, &_impl->metalnessRoughnessMap,
        &_impl->geometryOcclusionMap, &_impl->emissionColorMap})
    if (*map && (*map)->isLive())
      return true;
  return false;
}

void PhPbrMaterial3dResource::updateTextures() {
  for (auto *map :
       {&_impl->baseColorMap, &_impl->normalMap, &_impl->metalnessRoughnessMap,
        &_impl->geometryOcclusionMap, &_impl->emissionColorMap})
    if (*map)
      (*map)->update();
}

void PhPbrMaterial3dResource::onEnable() {
  _impl->active = true;
  _impl->baseColorMap.setActive(true);
  _impl->normalMap.setActive(true);
  _impl->metalnessRoughnessMap.setActive(true);
  _impl->geometryOcclusionMap.setActive(true);
  _impl->emissionColorMap.setActive(true);
}

void PhPbrMaterial3dResource::onDisable() {
  _impl->active = false;
  _impl->baseColorMap.setActive(false);
  _impl->normalMap.setActive(false);
  _impl->metalnessRoughnessMap.setActive(false);
  _impl->geometryOcclusionMap.setActive(false);
  _impl->emissionColorMap.setActive(false);
}

PH_REGISTRATION {
  PhType<PhPbrMaterial3dResource>("PbrMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhSurfaceMaterial3dResource>()
      .property("baseColor", &PhPbrMaterial3dResource::getBaseColor,
                &PhPbrMaterial3dResource::setBaseColor)
      .property("baseMetalness", &PhPbrMaterial3dResource::getBaseMetalness,
                &PhPbrMaterial3dResource::setBaseMetalness)
      .property("specularRoughness",
                &PhPbrMaterial3dResource::getSpecularRoughness,
                &PhPbrMaterial3dResource::setSpecularRoughness)
      .property("geometryOcclusion",
                &PhPbrMaterial3dResource::getGeometryOcclusion,
                &PhPbrMaterial3dResource::setGeometryOcclusion)
      .property("baseDiffuseRoughness",
                &PhPbrMaterial3dResource::getBaseDiffuseRoughness,
                &PhPbrMaterial3dResource::setBaseDiffuseRoughness)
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
      .property("emissionColor", &PhPbrMaterial3dResource::getEmissionColor,
                &PhPbrMaterial3dResource::setEmissionColor)
      .property("emissionLuminance",
                &PhPbrMaterial3dResource::getEmissionLuminance,
                &PhPbrMaterial3dResource::setEmissionLuminance)
      .property("baseColorMap", &PhPbrMaterial3dResource::getBaseColorMap,
                &PhPbrMaterial3dResource::setBaseColorMap)
      .property("normalMap", &PhPbrMaterial3dResource::getNormalMap,
                &PhPbrMaterial3dResource::setNormalMap)
      .property("metalnessRoughnessMap",
                &PhPbrMaterial3dResource::getMetalnessRoughnessMap,
                &PhPbrMaterial3dResource::setMetalnessRoughnessMap)
      .property("geometryOcclusionMap",
                &PhPbrMaterial3dResource::getGeometryOcclusionMap,
                &PhPbrMaterial3dResource::setGeometryOcclusionMap)
      .property("emissionColorMap",
                &PhPbrMaterial3dResource::getEmissionColorMap,
                &PhPbrMaterial3dResource::setEmissionColorMap);
}
