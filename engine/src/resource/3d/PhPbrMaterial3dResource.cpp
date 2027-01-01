#include "resource/3d/PhPbrMaterial3dResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "core/PhSnapshot.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhSceneColor.hpp"
#include "render/PhSceneDepth.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <span>
#include <utility>

// Fragment uniform block — must match surface.frag.hlsl MaterialBlock under
// PH_SURFACE_PBR (std140, 496 bytes). Scene lighting is a separate per-frame
// block at slot 1; this one is per-draw.
struct PbrMaterialBlock {
  float baseColor[4];      // rgb=colour, a=opacity
  float surfaceParams[4];  // baseMetalness, specularRoughness,
                           // geometryOcclusion, emissionLuminance
  float cameraPos[4];      // xyz=camera world position, w=facing()
  int32_t flags[4];        // useBaseColor, useNormal,
                           // useMetalnessRoughness, useGeometryOcclusion
  float emissionColor[4];  // rgb=emission, a=coatRoughnessAnisotropy times
                           // sine of geometryCoatTangentRotation
  int32_t flags2[4];       // x=emissionMapFlag, y=base colour map holds
                           // linear light, z=bySecondSet, w=which of the
                           // coat's maps there are, a bit for each
  float specularParams[4]; // specularWeight, specularIor, baseDiffuseRoughness
  float specularColor[4];  // rgb=specular tint, a=coatRoughnessAnisotropy
                           // times cosine of geometryCoatTangentRotation
  float coatParams[4];     // coatWeight, coatRoughness, coatIor,
                           // coatDarkening
  float fuzzColor[4];      // rgb=fuzz tint, a=fuzzWeight
  float detailParams[4];   // fuzzRoughness, specularRoughnessAnisotropy,
                           // cosine and sine of geometryTangentRotation
  int32_t flags3[4];       // useSpecularRoughnessAnisotropy, useFuzzColor,
                           // fuzz colour map holds linear light,
                           // useFuzzRoughness
  float coatColor[4];      // rgb=coat tint, a=thinFilmWeight
  float filmParams[4];     // thinFilmThickness in nanometres, thinFilmIor,
                       // specularRetroreflection, how much of what goes into
                       // something thin comes out on its far side
  float thinColor[4]; // rgb=subsurfaceColor, a=subsurfaceWeight; 0 unless
                      // geometryThinWalled
  float uvAxes[kPhPbrMaps][4];              // PhUvPlacement::axes of each map
  float uvOffsets[(kPhPbrMaps + 1) / 2][4]; // two to a vector
};
static_assert(sizeof(PbrMaterialBlock) == 512,
              "PbrMaterialBlock must be 512 bytes");

// The same with PH_SURFACE_TRANSMISSION (std140, 640 bytes).
struct PbrTransmissionBlock {
  PbrMaterialBlock surface;
  float transmissionParams[4]; // transmissionWeight, transmissionDepth,
                               // geometryThickness, 1 when what is behind is
                               // there
  float transmissionColor[4];  // rgb, 1 when the opacity counts
  float behindRows[4][4];      // the world to x, y and w of the view, and to
                               // metres along it
  float behindArea[4];         // where in the target it is, and how large
  float paneParams[4]; // 1 by the Abbe number, 1 when geometryThinWalled
};
static_assert(sizeof(PbrTransmissionBlock) == 640,
              "PbrTransmissionBlock must be 640 bytes");

// The same with PH_SURFACE_SUBSURFACE (std140, 640 bytes).
struct PbrSubsurfaceBlock {
  PbrMaterialBlock surface;
  float subsurfaceParams[4]; // subsurfaceWeight, how much of it comes out on
                             // the far side, geometryThickness, 1 when the
                             // light is there
  float subsurfaceColor[4];
  float subsurfaceRadius[4]; // rgb, metres
  float givenRows[4][4];     // as behindRows
  float givenArea[4];
};
static_assert(sizeof(PbrSubsurfaceBlock) == 640,
              "PbrSubsurfaceBlock must be 640 bytes");

// How many of the maps PH_SURFACE_PLAIN has, the first ones.
constexpr uint32_t kPlainPbrMaps =
    static_cast<uint32_t>(PhPbrMap::SpecularRoughnessAnisotropy);

// What a draw reads, written by the setters on the engine's thread. ⚠️ A
// setter that writes here calls publish(), or the change is never drawn.
struct PbrMaterialParams {
  PhColor baseColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float baseMetalness = 0.0f;
  float baseDiffuseRoughness = 0.0f;

  float specularRoughness = 0.5f;
  // 1.5 is the reflectance of common dielectrics (plastic, glass), and the
  // 0.04 that hardcoded PBR shaders use is exactly what it evaluates to.
  float specularWeight = 1.0f;
  float specularIor = 1.5f;
  PhColor specularColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float specularRoughnessAnisotropy = 0.0f;
  float geometryTangentRotation = 0.0f;
  float specularRetroreflection = 0.0f;

  float coatWeight = 0.0f;
  float coatRoughness = 0.1f;
  float coatIor = 1.5f;
  float coatDarkening = 0.0f;
  PhColor coatColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float coatRoughnessAnisotropy = 0.0f;
  float geometryCoatTangentRotation = 0.0f;

  float thinFilmWeight = 0.0f;
  float thinFilmThickness = 0.5f;
  float thinFilmIor = 1.4f;

  float fuzzWeight = 0.0f;
  PhColor fuzzColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float fuzzRoughness = 0.5f;

  float transmissionWeight = 0.0f;
  PhColor transmissionColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float transmissionDepth = 0.0f;
  float transmissionDispersionScale = 0.0f;
  float transmissionDispersionAbbeNumber = 20.0f;
  float geometryThickness = 0.1f;
  bool geometryThinWalled = false;

  float subsurfaceWeight = 0.0f;
  PhColor subsurfaceColor = PhColor(0.8f, 0.8f, 0.8f, 1.0f);
  float subsurfaceRadius = 0.01f;
  PhColor subsurfaceRadiusScale = PhColor(1.0f, 0.5f, 0.25f, 1.0f);
  float subsurfaceScatterAnisotropy = 0.0f;
  float subsurfaceTranslucency = 0.0f;

  PhColor emissionColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  float emissionLuminance = 0.0f;

  float geometryOcclusion = 1.0f;
  PhUvPlacement placement;
  std::vector<PhMapPlacement> mapPlacements;

  PhRef<PhTextureResource> baseColorMap;
  PhRef<PhTextureResource> normalMap;
  PhRef<PhTextureResource> metalnessRoughnessMap;
  PhRef<PhTextureResource> geometryOcclusionMap;
  PhRef<PhTextureResource> emissionColorMap;
  PhRef<PhTextureResource> specularRoughnessAnisotropyMap;
  PhRef<PhTextureResource> fuzzColorMap;
  PhRef<PhTextureResource> fuzzRoughnessMap;
  PhRef<PhTextureResource> coatWeightMap;
  PhRef<PhTextureResource> coatRoughnessMap;
  PhRef<PhTextureResource> coatNormalMap;

  // How much of what goes into something without thickness comes out on its far
  // side.
  float throughThin() const {
    return 0.5f + 0.5f * subsurfaceScatterAnisotropy;
  }

  // Whether PH_SURFACE_PLAIN has all there is of it.
  bool isPlain() const {
    return coatWeight <= 0.0f && thinFilmWeight <= 0.0f && fuzzWeight <= 0.0f &&
           specularRoughnessAnisotropy <= 0.0f &&
           specularRetroreflection <= 0.0f &&
           !(geometryThinWalled && subsurfaceWeight > 0.0f);
  }

  // In PhPbrMap's order.
  std::array<const PhRef<PhTextureResource> *, kPhPbrMaps> maps() const {
    return {&baseColorMap,         &normalMap,
            &emissionColorMap,     &metalnessRoughnessMap,
            &geometryOcclusionMap, &specularRoughnessAnisotropyMap,
            &fuzzColorMap,         &fuzzRoughnessMap,
            &coatWeightMap,        &coatRoughnessMap,
            &coatNormalMap};
  }
  const PhUvPlacement &placementOf(PhPbrMap map) const {
    const auto own =
        std::ranges::find(mapPlacements, map, &PhMapPlacement::map);
    return own != mapPlacements.end() ? own->placement : placement;
  }
  bool isBySecondSet(size_t map) const {
    return placementOf(static_cast<PhPbrMap>(map)).uvSet == 1;
  }
  // Those there are on a mesh with a second set of texture coordinates, or on
  // one without.
  std::array<std::shared_ptr<PhTextureResource>, kPhPbrMaps>
  mapsOn(bool hasSecondSet) const {
    std::array<std::shared_ptr<PhTextureResource>, kPhPbrMaps> there;
    const auto all = maps();
    for (size_t i = 0; i < all.size(); ++i)
      if (*all[i] && (hasSecondSet || !isBySecondSet(i)))
        there[i] = all[i]->shared();
    return there;
  }
  // A bit for each map that lies by the second set.
  int bySecondSet() const {
    int which = 0;
    const auto all = maps();
    for (size_t i = 0; i < all.size(); ++i)
      if (*all[i] && isBySecondSet(i))
        which |= 1 << i;
    return which;
  }
  // As a uniform block has them, as many maps as it holds.
  void writePlacements(std::span<float[4]> axes,
                       std::span<float[4]> offsets) const {
    for (size_t i = 0; i < axes.size(); ++i) {
      const PhUvPlacement &lies = placementOf(static_cast<PhPbrMap>(i));
      std::ranges::copy(lies.axes(), axes[i]);
      offsets[i / 2][i % 2 * 2] = lies.offset.x();
      offsets[i / 2][i % 2 * 2 + 1] = lies.offset.y();
    }
  }
};

struct PhPbrMaterial3dResource::Impl : PbrMaterialParams {
  // The values as of the last setter, replaced whole: a draw on a scene's
  // thread reads one version from start to end.
  PhSnapshot<PbrMaterialParams> drawn{
      std::make_shared<const PbrMaterialParams>()};
  void publish() {
    drawn.set(std::make_shared<const PbrMaterialParams>(
        static_cast<const PbrMaterialParams &>(*this)));
  }
  // Whether the draw being made is with the shader of what is seen through; a
  // draw's alone, under the GPU lock.
  bool letsLightPass = false;
  // Or of what light goes into.
  bool scatters = false;
  // Or of what has none of all that is on top or beside.
  bool isPlain = false;
};

PhPbrMaterial3dResource::PhPbrMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhPbrMaterial3dResource::~PhPbrMaterial3dResource() = default;

std::shared_ptr<PhPbrMaterial3dResource> PhPbrMaterial3dResource::plain() {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  if (!resources)
    return nullptr;
  // Saved in scenes: never another.
  return std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      resources->createInternal("builtin:plain-material", [] {
        auto made = std::make_shared<PhPbrMaterial3dResource>();
        made->setName("Plain");
        return made;
      }));
}

// ── Scalar properties ────────────────────────────────────────────────────────

PhColor PhPbrMaterial3dResource::baseColor() const { return _impl->baseColor; }
void PhPbrMaterial3dResource::setBaseColor(const PhColor &c) {
  if (_impl->baseColor == c)
    return;
  _impl->baseColor = c;
  _impl->publish();
  notifyPropertyChanged("baseColor");
}

float PhPbrMaterial3dResource::baseMetalness() const {
  return _impl->baseMetalness;
}
void PhPbrMaterial3dResource::setBaseMetalness(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->baseMetalness == v)
    return;
  _impl->baseMetalness = v;
  _impl->publish();
  notifyPropertyChanged("baseMetalness");
}

float PhPbrMaterial3dResource::specularRoughness() const {
  return _impl->specularRoughness;
}
void PhPbrMaterial3dResource::setSpecularRoughness(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->specularRoughness == v)
    return;
  _impl->specularRoughness = v;
  _impl->publish();
  notifyPropertyChanged("specularRoughness");
}

float PhPbrMaterial3dResource::geometryOcclusion() const {
  return _impl->geometryOcclusion;
}
void PhPbrMaterial3dResource::setGeometryOcclusion(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->geometryOcclusion == v)
    return;
  _impl->geometryOcclusion = v;
  _impl->publish();
  notifyPropertyChanged("geometryOcclusion");
}

float PhPbrMaterial3dResource::baseDiffuseRoughness() const {
  return _impl->baseDiffuseRoughness;
}
void PhPbrMaterial3dResource::setBaseDiffuseRoughness(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->baseDiffuseRoughness == v)
    return;
  _impl->baseDiffuseRoughness = v;
  _impl->publish();
  notifyPropertyChanged("baseDiffuseRoughness");
}

float PhPbrMaterial3dResource::specularWeight() const {
  return _impl->specularWeight;
}
void PhPbrMaterial3dResource::setSpecularWeight(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->specularWeight == v)
    return;
  _impl->specularWeight = v;
  _impl->publish();
  notifyPropertyChanged("specularWeight");
}

float PhPbrMaterial3dResource::specularIor() const {
  return _impl->specularIor;
}
void PhPbrMaterial3dResource::setSpecularIor(float v) {
  // Below 1 there is no boundary to reflect off; the shader would produce a
  // negative reflectance.
  v = std::clamp(v, 1.0f, 5.0f);
  if (_impl->specularIor == v)
    return;
  _impl->specularIor = v;
  _impl->publish();
  notifyPropertyChanged("specularIor");
}

PhColor PhPbrMaterial3dResource::specularColor() const {
  return _impl->specularColor;
}
void PhPbrMaterial3dResource::setSpecularColor(const PhColor &c) {
  if (_impl->specularColor == c)
    return;
  _impl->specularColor = c;
  _impl->publish();
  notifyPropertyChanged("specularColor");
}

float PhPbrMaterial3dResource::coatWeight() const { return _impl->coatWeight; }
void PhPbrMaterial3dResource::setCoatWeight(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->coatWeight == v)
    return;
  _impl->coatWeight = v;
  _impl->publish();
  notifyPropertyChanged("coatWeight");
}

float PhPbrMaterial3dResource::coatRoughness() const {
  return _impl->coatRoughness;
}
void PhPbrMaterial3dResource::setCoatRoughness(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->coatRoughness == v)
    return;
  _impl->coatRoughness = v;
  _impl->publish();
  notifyPropertyChanged("coatRoughness");
}

float PhPbrMaterial3dResource::coatIor() const { return _impl->coatIor; }
void PhPbrMaterial3dResource::setCoatIor(float v) {
  v = std::clamp(v, 1.0f, 5.0f);
  if (_impl->coatIor == v)
    return;
  _impl->coatIor = v;
  _impl->publish();
  notifyPropertyChanged("coatIor");
}

float PhPbrMaterial3dResource::coatDarkening() const {
  return _impl->coatDarkening;
}
void PhPbrMaterial3dResource::setCoatDarkening(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->coatDarkening == v)
    return;
  _impl->coatDarkening = v;
  _impl->publish();
  notifyPropertyChanged("coatDarkening");
}

PhColor PhPbrMaterial3dResource::coatColor() const { return _impl->coatColor; }
void PhPbrMaterial3dResource::setCoatColor(const PhColor &color) {
  if (_impl->coatColor == color)
    return;
  _impl->coatColor = color;
  _impl->publish();
  notifyPropertyChanged("coatColor");
}

float PhPbrMaterial3dResource::coatRoughnessAnisotropy() const {
  return _impl->coatRoughnessAnisotropy;
}
void PhPbrMaterial3dResource::setCoatRoughnessAnisotropy(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->coatRoughnessAnisotropy == v)
    return;
  _impl->coatRoughnessAnisotropy = v;
  _impl->publish();
  notifyPropertyChanged("coatRoughnessAnisotropy");
}

float PhPbrMaterial3dResource::geometryCoatTangentRotation() const {
  return _impl->geometryCoatTangentRotation;
}
void PhPbrMaterial3dResource::setGeometryCoatTangentRotation(float v) {
  if (_impl->geometryCoatTangentRotation == v)
    return;
  _impl->geometryCoatTangentRotation = v;
  _impl->publish();
  notifyPropertyChanged("geometryCoatTangentRotation");
}

float PhPbrMaterial3dResource::thinFilmWeight() const {
  return _impl->thinFilmWeight;
}
void PhPbrMaterial3dResource::setThinFilmWeight(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->thinFilmWeight == v)
    return;
  _impl->thinFilmWeight = v;
  _impl->publish();
  notifyPropertyChanged("thinFilmWeight");
}

float PhPbrMaterial3dResource::thinFilmThickness() const {
  return _impl->thinFilmThickness;
}
void PhPbrMaterial3dResource::setThinFilmThickness(float v) {
  v = std::max(v, 0.0f);
  if (_impl->thinFilmThickness == v)
    return;
  _impl->thinFilmThickness = v;
  _impl->publish();
  notifyPropertyChanged("thinFilmThickness");
}

float PhPbrMaterial3dResource::thinFilmIor() const {
  return _impl->thinFilmIor;
}
void PhPbrMaterial3dResource::setThinFilmIor(float v) {
  v = std::clamp(v, 1.0f, 5.0f);
  if (_impl->thinFilmIor == v)
    return;
  _impl->thinFilmIor = v;
  _impl->publish();
  notifyPropertyChanged("thinFilmIor");
}

float PhPbrMaterial3dResource::specularRoughnessAnisotropy() const {
  return _impl->specularRoughnessAnisotropy;
}
void PhPbrMaterial3dResource::setSpecularRoughnessAnisotropy(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->specularRoughnessAnisotropy == v)
    return;
  _impl->specularRoughnessAnisotropy = v;
  _impl->publish();
  notifyPropertyChanged("specularRoughnessAnisotropy");
}

float PhPbrMaterial3dResource::geometryTangentRotation() const {
  return _impl->geometryTangentRotation;
}
void PhPbrMaterial3dResource::setGeometryTangentRotation(float v) {
  if (_impl->geometryTangentRotation == v)
    return;
  _impl->geometryTangentRotation = v;
  _impl->publish();
  notifyPropertyChanged("geometryTangentRotation");
}

float PhPbrMaterial3dResource::fuzzWeight() const { return _impl->fuzzWeight; }
void PhPbrMaterial3dResource::setFuzzWeight(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->fuzzWeight == v)
    return;
  _impl->fuzzWeight = v;
  _impl->publish();
  notifyPropertyChanged("fuzzWeight");
}

PhColor PhPbrMaterial3dResource::fuzzColor() const { return _impl->fuzzColor; }
void PhPbrMaterial3dResource::setFuzzColor(const PhColor &v) {
  if (_impl->fuzzColor == v)
    return;
  _impl->fuzzColor = v;
  _impl->publish();
  notifyPropertyChanged("fuzzColor");
}

float PhPbrMaterial3dResource::fuzzRoughness() const {
  return _impl->fuzzRoughness;
}
void PhPbrMaterial3dResource::setFuzzRoughness(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->fuzzRoughness == v)
    return;
  _impl->fuzzRoughness = v;
  _impl->publish();
  notifyPropertyChanged("fuzzRoughness");
}

PhVector2f PhPbrMaterial3dResource::uvScale() const {
  return _impl->placement.scale;
}
void PhPbrMaterial3dResource::setUvScale(const PhVector2f &s) {
  if (_impl->placement.scale == s)
    return;
  _impl->placement.scale = s;
  _impl->publish();
  notifyPropertyChanged("uvScale");
}

PhVector2f PhPbrMaterial3dResource::uvOffset() const {
  return _impl->placement.offset;
}
void PhPbrMaterial3dResource::setUvOffset(const PhVector2f &v) {
  if (_impl->placement.offset == v)
    return;
  _impl->placement.offset = v;
  _impl->publish();
  notifyPropertyChanged("uvOffset");
}

float PhPbrMaterial3dResource::uvRotation() const {
  return _impl->placement.rotation;
}
void PhPbrMaterial3dResource::setUvRotation(float v) {
  if (_impl->placement.rotation == v)
    return;
  _impl->placement.rotation = v;
  _impl->publish();
  notifyPropertyChanged("uvRotation");
}

int PhPbrMaterial3dResource::uvSet() const { return _impl->placement.uvSet; }
void PhPbrMaterial3dResource::setUvSet(int v) {
  v = std::clamp(v, 0, 1);
  if (_impl->placement.uvSet == v)
    return;
  _impl->placement.uvSet = v;
  _impl->publish();
  notifyPropertyChanged("uvSet");
}

std::vector<PhMapPlacement> PhPbrMaterial3dResource::mapPlacements() const {
  return _impl->mapPlacements;
}
void PhPbrMaterial3dResource::setMapPlacements(std::vector<PhMapPlacement> v) {
  if (_impl->mapPlacements == v)
    return;
  _impl->mapPlacements = std::move(v);
  _impl->publish();
  notifyPropertyChanged("mapPlacements");
}

PhUvPlacement PhPbrMaterial3dResource::placementOf(PhPbrMap map) const {
  return _impl->placementOf(map);
}

float PhPbrMaterial3dResource::transmissionWeight() const {
  return _impl->transmissionWeight;
}
void PhPbrMaterial3dResource::setTransmissionWeight(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->transmissionWeight == v)
    return;
  _impl->transmissionWeight = v;
  _impl->publish();
  notifyPropertyChanged("transmissionWeight");
}

PhColor PhPbrMaterial3dResource::transmissionColor() const {
  return _impl->transmissionColor;
}
void PhPbrMaterial3dResource::setTransmissionColor(const PhColor &c) {
  if (_impl->transmissionColor == c)
    return;
  _impl->transmissionColor = c;
  _impl->publish();
  notifyPropertyChanged("transmissionColor");
}

float PhPbrMaterial3dResource::transmissionDepth() const {
  return _impl->transmissionDepth;
}
void PhPbrMaterial3dResource::setTransmissionDepth(float v) {
  v = std::max(v, 0.0f);
  if (_impl->transmissionDepth == v)
    return;
  _impl->transmissionDepth = v;
  _impl->publish();
  notifyPropertyChanged("transmissionDepth");
}

float PhPbrMaterial3dResource::geometryThickness() const {
  return _impl->geometryThickness;
}
void PhPbrMaterial3dResource::setGeometryThickness(float v) {
  v = std::max(v, 0.0f);
  if (_impl->geometryThickness == v)
    return;
  _impl->geometryThickness = v;
  _impl->publish();
  notifyPropertyChanged("geometryThickness");
}

float PhPbrMaterial3dResource::subsurfaceWeight() const {
  return _impl->subsurfaceWeight;
}
void PhPbrMaterial3dResource::setSubsurfaceWeight(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->subsurfaceWeight == v)
    return;
  _impl->subsurfaceWeight = v;
  _impl->publish();
  notifyPropertyChanged("subsurfaceWeight");
}

PhColor PhPbrMaterial3dResource::subsurfaceColor() const {
  return _impl->subsurfaceColor;
}
void PhPbrMaterial3dResource::setSubsurfaceColor(const PhColor &c) {
  if (_impl->subsurfaceColor == c)
    return;
  _impl->subsurfaceColor = c;
  _impl->publish();
  notifyPropertyChanged("subsurfaceColor");
}

float PhPbrMaterial3dResource::subsurfaceRadius() const {
  return _impl->subsurfaceRadius;
}
void PhPbrMaterial3dResource::setSubsurfaceRadius(float v) {
  v = std::max(v, 0.0f);
  if (_impl->subsurfaceRadius == v)
    return;
  _impl->subsurfaceRadius = v;
  _impl->publish();
  notifyPropertyChanged("subsurfaceRadius");
}

PhColor PhPbrMaterial3dResource::subsurfaceRadiusScale() const {
  return _impl->subsurfaceRadiusScale;
}
void PhPbrMaterial3dResource::setSubsurfaceRadiusScale(const PhColor &c) {
  if (_impl->subsurfaceRadiusScale == c)
    return;
  _impl->subsurfaceRadiusScale = c;
  _impl->publish();
  notifyPropertyChanged("subsurfaceRadiusScale");
}

float PhPbrMaterial3dResource::specularRetroreflection() const {
  return _impl->specularRetroreflection;
}
void PhPbrMaterial3dResource::setSpecularRetroreflection(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->specularRetroreflection == v)
    return;
  _impl->specularRetroreflection = v;
  _impl->publish();
  notifyPropertyChanged("specularRetroreflection");
}

float PhPbrMaterial3dResource::transmissionDispersionScale() const {
  return _impl->transmissionDispersionScale;
}
void PhPbrMaterial3dResource::setTransmissionDispersionScale(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->transmissionDispersionScale == v)
    return;
  _impl->transmissionDispersionScale = v;
  _impl->publish();
  notifyPropertyChanged("transmissionDispersionScale");
}

float PhPbrMaterial3dResource::transmissionDispersionAbbeNumber() const {
  return _impl->transmissionDispersionAbbeNumber;
}
void PhPbrMaterial3dResource::setTransmissionDispersionAbbeNumber(float v) {
  // Nothing real is below 9.
  v = std::max(v, 1.0f);
  if (_impl->transmissionDispersionAbbeNumber == v)
    return;
  _impl->transmissionDispersionAbbeNumber = v;
  _impl->publish();
  notifyPropertyChanged("transmissionDispersionAbbeNumber");
}

bool PhPbrMaterial3dResource::geometryThinWalled() const {
  return _impl->geometryThinWalled;
}
void PhPbrMaterial3dResource::setGeometryThinWalled(bool v) {
  if (_impl->geometryThinWalled == v)
    return;
  _impl->geometryThinWalled = v;
  _impl->publish();
  notifyPropertyChanged("geometryThinWalled");
}

float PhPbrMaterial3dResource::subsurfaceScatterAnisotropy() const {
  return _impl->subsurfaceScatterAnisotropy;
}
void PhPbrMaterial3dResource::setSubsurfaceScatterAnisotropy(float v) {
  v = std::clamp(v, -1.0f, 1.0f);
  if (_impl->subsurfaceScatterAnisotropy == v)
    return;
  _impl->subsurfaceScatterAnisotropy = v;
  _impl->publish();
  notifyPropertyChanged("subsurfaceScatterAnisotropy");
}

float PhPbrMaterial3dResource::subsurfaceTranslucency() const {
  return _impl->subsurfaceTranslucency;
}
void PhPbrMaterial3dResource::setSubsurfaceTranslucency(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (_impl->subsurfaceTranslucency == v)
    return;
  _impl->subsurfaceTranslucency = v;
  _impl->publish();
  notifyPropertyChanged("subsurfaceTranslucency");
}

PhColor PhPbrMaterial3dResource::emissionColor() const {
  return _impl->emissionColor;
}
void PhPbrMaterial3dResource::setEmissionColor(const PhColor &c) {
  if (_impl->emissionColor == c)
    return;
  _impl->emissionColor = c;
  _impl->publish();
  notifyPropertyChanged("emissionColor");
}

float PhPbrMaterial3dResource::emissionLuminance() const {
  return _impl->emissionLuminance;
}
void PhPbrMaterial3dResource::setEmissionLuminance(float v) {
  if (_impl->emissionLuminance == v)
    return;
  _impl->emissionLuminance = v;
  _impl->publish();
  notifyPropertyChanged("emissionLuminance");
}

// ── Texture maps ─────────────────────────────────────────────────────────────

void PhPbrMaterial3dResource::setBaseColorMap(PhRef<PhTextureResource> t) {
  if (_impl->baseColorMap.shared() == t.shared())
    return;
  _impl->baseColorMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("baseColorMap");
}
void PhPbrMaterial3dResource::setNormalMap(PhRef<PhTextureResource> t) {
  if (_impl->normalMap.shared() == t.shared())
    return;
  _impl->normalMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("normalMap");
}
void PhPbrMaterial3dResource::setMetalnessRoughnessMap(
    PhRef<PhTextureResource> t) {
  if (_impl->metalnessRoughnessMap.shared() == t.shared())
    return;
  _impl->metalnessRoughnessMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("metalnessRoughnessMap");
}
void PhPbrMaterial3dResource::setGeometryOcclusionMap(
    PhRef<PhTextureResource> t) {
  if (_impl->geometryOcclusionMap.shared() == t.shared())
    return;
  _impl->geometryOcclusionMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("geometryOcclusionMap");
}
void PhPbrMaterial3dResource::setEmissionColorMap(PhRef<PhTextureResource> t) {
  if (_impl->emissionColorMap.shared() == t.shared())
    return;
  _impl->emissionColorMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("emissionColorMap");
}
void PhPbrMaterial3dResource::setSpecularRoughnessAnisotropyMap(
    PhRef<PhTextureResource> t) {
  if (_impl->specularRoughnessAnisotropyMap.shared() == t.shared())
    return;
  _impl->specularRoughnessAnisotropyMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("specularRoughnessAnisotropyMap");
}
void PhPbrMaterial3dResource::setFuzzColorMap(PhRef<PhTextureResource> t) {
  if (_impl->fuzzColorMap.shared() == t.shared())
    return;
  _impl->fuzzColorMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("fuzzColorMap");
}
void PhPbrMaterial3dResource::setFuzzRoughnessMap(PhRef<PhTextureResource> t) {
  if (_impl->fuzzRoughnessMap.shared() == t.shared())
    return;
  _impl->fuzzRoughnessMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("fuzzRoughnessMap");
}

void PhPbrMaterial3dResource::setCoatWeightMap(PhRef<PhTextureResource> t) {
  if (_impl->coatWeightMap.shared() == t.shared())
    return;
  _impl->coatWeightMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("coatWeightMap");
}
void PhPbrMaterial3dResource::setCoatRoughnessMap(PhRef<PhTextureResource> t) {
  if (_impl->coatRoughnessMap.shared() == t.shared())
    return;
  _impl->coatRoughnessMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("coatRoughnessMap");
}
void PhPbrMaterial3dResource::setCoatNormalMap(PhRef<PhTextureResource> t) {
  if (_impl->coatNormalMap.shared() == t.shared())
    return;
  _impl->coatNormalMap = t.shared();
  _impl->publish();
  notifyPropertyChanged("coatNormalMap");
}

PhRef<PhTextureResource> PhPbrMaterial3dResource::baseColorMap() const {
  return _impl->baseColorMap.shared();
}
PhRef<PhTextureResource> PhPbrMaterial3dResource::normalMap() const {
  return _impl->normalMap.shared();
}
PhRef<PhTextureResource>
PhPbrMaterial3dResource::metalnessRoughnessMap() const {
  return _impl->metalnessRoughnessMap.shared();
}
PhRef<PhTextureResource> PhPbrMaterial3dResource::geometryOcclusionMap() const {
  return _impl->geometryOcclusionMap.shared();
}
PhRef<PhTextureResource> PhPbrMaterial3dResource::emissionColorMap() const {
  return _impl->emissionColorMap.shared();
}
PhRef<PhTextureResource>
PhPbrMaterial3dResource::specularRoughnessAnisotropyMap() const {
  return _impl->specularRoughnessAnisotropyMap.shared();
}
PhRef<PhTextureResource> PhPbrMaterial3dResource::fuzzColorMap() const {
  return _impl->fuzzColorMap.shared();
}
PhRef<PhTextureResource> PhPbrMaterial3dResource::fuzzRoughnessMap() const {
  return _impl->fuzzRoughnessMap.shared();
}
PhRef<PhTextureResource> PhPbrMaterial3dResource::coatWeightMap() const {
  return _impl->coatWeightMap.shared();
}
PhRef<PhTextureResource> PhPbrMaterial3dResource::coatRoughnessMap() const {
  return _impl->coatRoughnessMap.shared();
}
PhRef<PhTextureResource> PhPbrMaterial3dResource::coatNormalMap() const {
  return _impl->coatNormalMap.shared();
}

// ── Binding ──────────────────────────────────────────────────────────────────

// Light added to what is behind has nothing to show of it.
bool PhPbrMaterial3dResource::replacesWhatIsBehind() const {
  return coversWhatIsBehind() && _impl->drawn.get()->transmissionWeight > 0.0f;
}
float PhPbrMaterial3dResource::lightThrough() const {
  const auto drawn = _impl->drawn.get();
  return drawn->transmissionWeight * (1.0f - drawn->baseMetalness);
}
bool PhPbrMaterial3dResource::isTransparent() const {
  return PhSurfaceMaterial3dResource::isTransparent() || replacesWhatIsBehind();
}
bool PhPbrMaterial3dResource::readsSceneDepth() const {
  return replacesWhatIsBehind();
}
bool PhPbrMaterial3dResource::readsSceneColor() const {
  return replacesWhatIsBehind();
}
bool PhPbrMaterial3dResource::scattersLight() const {
  // Of one that is thin nothing comes out beside.
  const auto drawn = _impl->drawn.get();
  return drawn->subsurfaceWeight > 0.0f && !drawn->geometryThinWalled &&
         !isTransparent();
}
void PhPbrMaterial3dResource::beginDraw() {
  // As replacesWhatIsBehind() and scattersLight(), of one version of it.
  const auto drawn = _impl->drawn.get();
  _impl->letsLightPass =
      drawn->transmissionWeight > 0.0f && coversWhatIsBehind();
  _impl->scatters = !_impl->letsLightPass && drawn->subsurfaceWeight > 0.0f &&
                    !drawn->geometryThinWalled &&
                    !PhSurfaceMaterial3dResource::isTransparent();
  _impl->isPlain =
      !_impl->letsLightPass && !_impl->scatters && drawn->isPlain();
}
const char *PhPbrMaterial3dResource::fragmentShaderName() const {
  return _impl->letsLightPass ? "surface_pbr_transmission"
         : _impl->scatters    ? "surface_pbr_subsurface"
         : _impl->isPlain     ? "surface_pbr_plain"
                              : "surface_pbr";
}
uint32_t PhPbrMaterial3dResource::environmentSamplerSlot() const {
  return _impl->isPlain ? kPlainPbrMaps : static_cast<uint32_t>(kPhPbrMaps);
}
uint32_t PhPbrMaterial3dResource::fragmentSamplerCount() const {
  return environmentSamplerSlot() + 5u;
}

void PhPbrMaterial3dResource::bindParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  const auto p = _impl->drawn.get();
  const auto maps = p->mapsOn(ctx.secondTexCoords != nullptr);
  for (uint32_t i = 0; i < environmentSamplerSlot(); ++i)
    bindTexture(cb, i, maps[i]);
  const auto of = [&](PhPbrMap map) -> const auto & {
    return maps[static_cast<size_t>(map)];
  };

  PbrMaterialBlock mb{};
  mb.baseColor[0] = p->baseColor.r;
  mb.baseColor[1] = p->baseColor.g;
  mb.baseColor[2] = p->baseColor.b;
  mb.baseColor[3] = p->baseColor.a;

  mb.surfaceParams[0] = p->baseMetalness;
  mb.surfaceParams[1] = p->specularRoughness;
  mb.surfaceParams[2] = p->geometryOcclusion;
  mb.surfaceParams[3] = p->emissionLuminance;

  mb.cameraPos[0] = ctx.cameraPosition.x();
  mb.cameraPos[1] = ctx.cameraPosition.y();
  mb.cameraPos[2] = ctx.cameraPosition.z();
  mb.cameraPos[3] = ctx.facing();

  // The base colour slot always samples: the shared white texture stands in
  // when no map is set, so there is no branch to take.
  mb.flags[0] = 1;
  mb.flags[1] = of(PhPbrMap::Normal) ? 1 : 0;
  mb.flags[2] = of(PhPbrMap::MetalnessRoughness) ? 1 : 0;
  mb.flags[3] = of(PhPbrMap::GeometryOcclusion) ? 1 : 0;

  mb.emissionColor[0] = p->emissionColor.r;
  mb.emissionColor[1] = p->emissionColor.g;
  mb.emissionColor[2] = p->emissionColor.b;
  const float coatTurn =
      p->geometryCoatTangentRotation * std::numbers::pi_v<float> / 180.0f;
  mb.emissionColor[3] = p->coatRoughnessAnisotropy * std::sin(coatTurn);

  mb.flags2[0] = emissionMapFlag(of(PhPbrMap::EmissionColor));
  mb.flags2[1] = bindsLinearLight(of(PhPbrMap::BaseColor)) ? 1 : 0;
  mb.flags2[2] = p->bySecondSet();
  mb.flags2[3] = (of(PhPbrMap::CoatWeight) ? 1 : 0) |
                 (of(PhPbrMap::CoatRoughness) ? 2 : 0) |
                 (of(PhPbrMap::CoatNormal) ? 4 : 0);

  mb.specularParams[0] = p->specularWeight;
  mb.specularParams[1] = p->specularIor;
  mb.specularParams[2] = p->baseDiffuseRoughness;
  mb.specularParams[3] = alphaCutoff();

  mb.specularColor[0] = p->specularColor.r;
  mb.specularColor[1] = p->specularColor.g;
  mb.specularColor[2] = p->specularColor.b;
  mb.specularColor[3] = p->coatRoughnessAnisotropy * std::cos(coatTurn);

  mb.coatParams[0] = p->coatWeight;
  mb.coatParams[1] = p->coatRoughness;
  mb.coatParams[2] = p->coatIor;
  mb.coatParams[3] = p->coatDarkening;

  mb.coatColor[0] = p->coatColor.r;
  mb.coatColor[1] = p->coatColor.g;
  mb.coatColor[2] = p->coatColor.b;
  mb.coatColor[3] = p->thinFilmWeight;
  mb.filmParams[0] = p->thinFilmThickness * 1000.0f;
  mb.filmParams[1] = p->thinFilmIor;
  mb.filmParams[2] = p->specularRetroreflection;
  mb.filmParams[3] = p->throughThin();
  if (p->geometryThinWalled) {
    mb.thinColor[0] = p->subsurfaceColor.r;
    mb.thinColor[1] = p->subsurfaceColor.g;
    mb.thinColor[2] = p->subsurfaceColor.b;
    mb.thinColor[3] = p->subsurfaceWeight;
  }

  mb.fuzzColor[0] = p->fuzzColor.r;
  mb.fuzzColor[1] = p->fuzzColor.g;
  mb.fuzzColor[2] = p->fuzzColor.b;
  mb.fuzzColor[3] = p->fuzzWeight;

  const float turn =
      p->geometryTangentRotation * std::numbers::pi_v<float> / 180.0f;
  mb.detailParams[0] = p->fuzzRoughness;
  mb.detailParams[1] = p->specularRoughnessAnisotropy;
  mb.detailParams[2] = std::cos(turn);
  mb.detailParams[3] = std::sin(turn);

  mb.flags3[0] = of(PhPbrMap::SpecularRoughnessAnisotropy) ? 1 : 0;
  mb.flags3[1] = of(PhPbrMap::FuzzColor) ? 1 : 0;
  mb.flags3[2] = bindsLinearLight(of(PhPbrMap::FuzzColor)) ? 1 : 0;
  mb.flags3[3] = of(PhPbrMap::FuzzRoughness) ? 1 : 0;

  p->writePlacements(mb.uvAxes, mb.uvOffsets);

  if (_impl->scatters) {
    PbrSubsurfaceBlock sb{};
    sb.surface = mb;
    // In place of the fuzz's colour map.
    constexpr uint32_t kGiven = static_cast<uint32_t>(PhPbrMap::FuzzColor);
    auto *const sampler = PhSceneDepth::sampler();
    const bool hasRows = ctx.spotRows(sb.givenRows);
    const bool isThere = ctx.given && sampler && hasRows;
    if (isThere)
      cb.bindFragmentSampler(kGiven, *ctx.given, *sampler);
    else
      bindTexture(cb, kGiven, nullptr);
    sb.givenArea[2] = ctx.viewport.z();
    sb.givenArea[3] = ctx.viewport.w();
    sb.subsurfaceParams[0] = p->subsurfaceWeight;
    sb.subsurfaceParams[1] = p->subsurfaceTranslucency * p->throughThin();
    sb.subsurfaceParams[2] = p->geometryThickness;
    sb.subsurfaceParams[3] = isThere ? 1.0f : 0.0f;
    sb.subsurfaceColor[0] = p->subsurfaceColor.r;
    sb.subsurfaceColor[1] = p->subsurfaceColor.g;
    sb.subsurfaceColor[2] = p->subsurfaceColor.b;
    sb.subsurfaceRadius[0] = p->subsurfaceRadius * p->subsurfaceRadiusScale.r;
    sb.subsurfaceRadius[1] = p->subsurfaceRadius * p->subsurfaceRadiusScale.g;
    sb.subsurfaceRadius[2] = p->subsurfaceRadius * p->subsurfaceRadiusScale.b;
    cb.pushFragmentUniformData(0, bytesOf(sb));
    return;
  }
  if (!_impl->letsLightPass) {
    cb.pushFragmentUniformData(0, bytesOf(mb));
    return;
  }

  PbrTransmissionBlock tb{};
  tb.surface = mb;
  // In place of the fuzz's maps.
  constexpr uint32_t kColor = static_cast<uint32_t>(PhPbrMap::FuzzColor);
  constexpr uint32_t kDepth = static_cast<uint32_t>(PhPbrMap::FuzzRoughness);
  auto *const colorSampler = PhSceneColor::sampler();
  auto *const depthSampler = PhSceneDepth::sampler();
  const bool isThere = ctx.sceneColor && ctx.sceneDepth && colorSampler &&
                       depthSampler && ctx.spotRows(tb.behindRows);
  if (isThere) {
    cb.bindFragmentSampler(kColor, *ctx.sceneColor, *colorSampler);
    cb.bindFragmentSampler(kDepth, *ctx.sceneDepth, *depthSampler);
    std::ranges::copy_n(ctx.viewport.data(), 4, tb.behindArea);
  } else {
    bindTexture(cb, kColor, nullptr);
    bindTexture(cb, kDepth, nullptr);
  }
  tb.transmissionParams[0] = p->transmissionWeight;
  tb.transmissionParams[1] = p->transmissionDepth;
  tb.transmissionParams[2] = p->geometryThickness;
  tb.transmissionParams[3] = isThere ? 1.0f : 0.0f;
  tb.transmissionColor[0] = p->transmissionColor.r;
  tb.transmissionColor[1] = p->transmissionColor.g;
  tb.transmissionColor[2] = p->transmissionColor.b;
  tb.transmissionColor[3] = transparent() ? 1.0f : 0.0f;
  tb.paneParams[0] =
      p->transmissionDispersionScale / p->transmissionDispersionAbbeNumber;
  tb.paneParams[1] = p->geometryThinWalled ? 1.0f : 0.0f;
  cb.pushFragmentUniformData(0, bytesOf(tb));
}

// Fragment uniform block for the Lit shader, which is what the simple view
// draws PBR with. Must match surface.frag.hlsl under PH_SURFACE_LIT.
struct PbrAsLitBlock {
  float baseColor[4];
  float litParams[4]; // specular, shininess, emissionLuminance
  float cameraPos[4];
  float emissionColor[4];
  int32_t flags[4];      // useBaseColor, useNormal, emissionMapFlag,
                         // base colour map holds linear light
  float uvAxes[3][4];    // PhUvPlacement::axes of each map
  float uvOffsets[2][4]; // two to a vector; the last is bySecondSet
};
static_assert(sizeof(PbrAsLitBlock) == 160, "PbrAsLitBlock must be 160 bytes");

void PhPbrMaterial3dResource::bindSimpleParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  const auto p = _impl->drawn.get();
  // The Lit shader's three maps, in its order.
  const auto maps = p->mapsOn(ctx.secondTexCoords != nullptr);
  for (uint32_t i = 0; i < 3; ++i)
    bindTexture(cb, i, maps[i]);

  PbrAsLitBlock mb{};
  mb.baseColor[0] = p->baseColor.r;
  mb.baseColor[1] = p->baseColor.g;
  mb.baseColor[2] = p->baseColor.b;
  mb.baseColor[3] = p->baseColor.a;

  // It bends nothing, so what is seen through is as thin as it may be.
  mb.baseColor[3] *=
      1.0f - 0.75f * p->transmissionWeight * (1.0f - p->baseMetalness);

  // Blinn-Phong has no metalness and no index of refraction, so the two
  // controls it does have are read off the ones that survive translation: a
  // metal reflects more, and a smooth surface reflects more tightly. Rough to
  // shininess is the usual reciprocal mapping.
  mb.litParams[0] = p->specularWeight * (0.25f + 0.75f * p->baseMetalness);
  mb.litParams[1] =
      2.0f / std::max(p->specularRoughness * p->specularRoughness, 1e-3f);
  mb.litParams[2] = p->emissionLuminance;
  mb.litParams[3] = alphaCutoff();

  mb.cameraPos[0] = ctx.cameraPosition.x();
  mb.cameraPos[1] = ctx.cameraPosition.y();
  mb.cameraPos[2] = ctx.cameraPosition.z();
  mb.cameraPos[3] = ctx.facing();

  mb.emissionColor[0] = p->emissionColor.r;
  mb.emissionColor[1] = p->emissionColor.g;
  mb.emissionColor[2] = p->emissionColor.b;
  mb.emissionColor[3] = 1.0f;

  mb.flags[0] = 1;
  mb.flags[1] = maps[1] ? 1 : 0;
  mb.flags[2] = emissionMapFlag(maps[2]);
  mb.flags[3] = bindsLinearLight(maps[0]) ? 1 : 0;

  p->writePlacements(mb.uvAxes, mb.uvOffsets);
  mb.uvOffsets[1][3] = static_cast<float>(p->bySecondSet() & 7);

  cb.pushFragmentUniformData(0, bytesOf(mb));
}

void PhPbrMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  const auto p = _impl->drawn.get();
  bindTexture(cb, 0, p->baseColorMap.shared());
}

bool PhPbrMaterial3dResource::hasLiveTexture() const {
  const auto p = _impl->drawn.get();
  for (const auto *map : p->maps())
    if (*map && (*map)->isDrawnAnew())
      return true;
  return false;
}

void PhPbrMaterial3dResource::updateTextures() {
  const auto p = _impl->drawn.get();
  for (const auto *map : p->maps())
    if (*map)
      (*map)->update();
}

bool PhPbrMaterial3dResource::readsSecondTexCoords() const {
  return _impl->drawn.get()->bySecondSet() != 0;
}

std::optional<PhMaterial3dResource::ShadowCutout>
PhPbrMaterial3dResource::alphaSource() const {
  ShadowCutout out;
  out.texture = baseColorMap().shared();
  out.alpha = baseColor().a;
  out.placement = placementOf(PhPbrMap::BaseColor);
  return out;
}

PH_REGISTRATION {
  PhType<PhPbrMaterial3dResource>("PbrMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base<PhSurfaceMaterial3dResource>()
      .property("baseColor", &PhPbrMaterial3dResource::baseColor,
                &PhPbrMaterial3dResource::setBaseColor)
      .property("baseMetalness", &PhPbrMaterial3dResource::baseMetalness,
                &PhPbrMaterial3dResource::setBaseMetalness)
      .property("specularRoughness",
                &PhPbrMaterial3dResource::specularRoughness,
                &PhPbrMaterial3dResource::setSpecularRoughness)
      .property("geometryOcclusion",
                &PhPbrMaterial3dResource::geometryOcclusion,
                &PhPbrMaterial3dResource::setGeometryOcclusion)
      .property("baseDiffuseRoughness",
                &PhPbrMaterial3dResource::baseDiffuseRoughness,
                &PhPbrMaterial3dResource::setBaseDiffuseRoughness)
      .property("specularWeight", &PhPbrMaterial3dResource::specularWeight,
                &PhPbrMaterial3dResource::setSpecularWeight)
      .property("specularIor", &PhPbrMaterial3dResource::specularIor,
                &PhPbrMaterial3dResource::setSpecularIor)
      .property("specularColor", &PhPbrMaterial3dResource::specularColor,
                &PhPbrMaterial3dResource::setSpecularColor)
      .meta(PhMeta::Description,
            "Tints what a surface that is no metal mirrors. A metal's has the "
            "base colour, and this towards its edges.")
      .property("specularRoughnessAnisotropy",
                &PhPbrMaterial3dResource::specularRoughnessAnisotropy,
                &PhPbrMaterial3dResource::setSpecularRoughnessAnisotropy)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Draws highlights and reflections out along the surface's tangent, "
            "as on brushed metal, hair and satin: the higher, the longer and "
            "the thinner. The coat has its own.")
      .property("geometryTangentRotation",
                &PhPbrMaterial3dResource::geometryTangentRotation,
                &PhPbrMaterial3dResource::setGeometryTangentRotation)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Which way they are drawn out: at 0 the way the mesh's texture "
            "coordinates go to the right, at 90 the way they go up.")
      .property("specularRetroreflection",
                &PhPbrMaterial3dResource::specularRetroreflection,
                &PhPbrMaterial3dResource::setSpecularRetroreflection)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of what it mirrors goes back to where the light came "
            "from: road signs, safety vests, marking tape. Bright to an eye "
            "beside the lamp and dark to all others. With a high specularIor "
            "or a metal there is more of it.")
      .property("coatWeight", &PhPbrMaterial3dResource::coatWeight,
                &PhPbrMaterial3dResource::setCoatWeight)
      .property("coatRoughness", &PhPbrMaterial3dResource::coatRoughness,
                &PhPbrMaterial3dResource::setCoatRoughness)
      .property("coatIor", &PhPbrMaterial3dResource::coatIor,
                &PhPbrMaterial3dResource::setCoatIor)
      .meta(PhMeta::Description,
            "The coat's index of refraction: the higher, the more it mirrors. "
            "The nearer specularIor is to it, the less shows of the highlight "
            "below.")
      .property("coatDarkening", &PhPbrMaterial3dResource::coatDarkening,
                &PhPbrMaterial3dResource::setCoatDarkening)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much darker and deeper in colour what is below the coat is, "
            "as wood that is varnished: the coat throws light back down at it. "
            "1 is as it is in nature.")
      .property("coatColor", &PhPbrMaterial3dResource::coatColor,
                &PhPbrMaterial3dResource::setCoatColor)
      .meta(PhMeta::Description,
            "Tints what is seen through the coat, as candy paint and varnish "
            "do; more so towards the edges. What the coat mirrors stays "
            "white.")
      .property("coatRoughnessAnisotropy",
                &PhPbrMaterial3dResource::coatRoughnessAnisotropy,
                &PhPbrMaterial3dResource::setCoatRoughnessAnisotropy)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Draws out what the coat mirrors, as on brushed lacquer and "
            "polished floors: the higher, the longer and the thinner.")
      .property("geometryCoatTangentRotation",
                &PhPbrMaterial3dResource::geometryCoatTangentRotation,
                &PhPbrMaterial3dResource::setGeometryCoatTangentRotation)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Which way that is drawn out: at 0 the way the mesh's texture "
            "coordinates go to the right, at 90 the way they go up.")
      .property("thinFilmWeight", &PhPbrMaterial3dResource::thinFilmWeight,
                &PhPbrMaterial3dResource::setThinFilmWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of the surface a film covers that is about as thin as "
            "light's waves are long: soap, oil on water, tempered steel. Its "
            "colours change with the angle. It lies below the coat.")
      .property("thinFilmThickness",
                &PhPbrMaterial3dResource::thinFilmThickness,
                &PhPbrMaterial3dResource::setThinFilmThickness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "um")
      .meta(PhMeta::Description,
            "In thousandths of a millimetre. The colours are strongest from "
            "about 0.1 to 0.8 and fade as it gets thicker.")
      .property("thinFilmIor", &PhPbrMaterial3dResource::thinFilmIor,
                &PhPbrMaterial3dResource::setThinFilmIor)
      .meta(PhMeta::Description,
            "The film's index of refraction: the further from that of what is "
            "below it, the stronger the colours.")
      .property("fuzzWeight", &PhPbrMaterial3dResource::fuzzWeight,
                &PhPbrMaterial3dResource::setFuzzWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of the surface short fibres cover, as on velvet and "
            "felt, or dust. They catch the light where it turns away.")
      .property("fuzzColor", &PhPbrMaterial3dResource::fuzzColor,
                &PhPbrMaterial3dResource::setFuzzColor)
      .property("fuzzRoughness", &PhPbrMaterial3dResource::fuzzRoughness,
                &PhPbrMaterial3dResource::setFuzzRoughness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far in from the edges the fibres are seen: low for the thin "
            "rim of satin, high for felt.")
      .property("transmissionWeight",
                &PhPbrMaterial3dResource::transmissionWeight,
                &PhPbrMaterial3dResource::setTransmissionWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much light the surface lets through, as glass, water and ice "
            "do. What is behind shows, bent by specularIor and blurred by "
            "specularRoughness; other things that are seen through do not.")
      .property("transmissionColor",
                &PhPbrMaterial3dResource::transmissionColor,
                &PhPbrMaterial3dResource::setTransmissionColor)
      .meta(PhMeta::Description, "The colour of the light that comes through.")
      .property("transmissionDepth",
                &PhPbrMaterial3dResource::transmissionDepth,
                &PhPbrMaterial3dResource::setTransmissionDepth)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "After how far inside the light has that colour: what is thicker "
            "is darker. 0 gives it the colour however thick it is.")
      .property("transmissionDispersionScale",
                &PhPbrMaterial3dResource::transmissionDispersionScale,
                &PhPbrMaterial3dResource::setTransmissionDispersionScale)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far red, green and blue go apart as the light is bent, which "
            "gives what is behind coloured rims: prisms, crystal, gems. 0 "
            "keeps them together.")
      .property("transmissionDispersionAbbeNumber",
                &PhPbrMaterial3dResource::transmissionDispersionAbbeNumber,
                &PhPbrMaterial3dResource::setTransmissionDispersionAbbeNumber)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "What the material is made of: the lower, the further apart they "
            "go. Window glass has about 60, diamond 55, flint glass 30.")
      .property("geometryThickness",
                &PhPbrMaterial3dResource::geometryThickness,
                &PhPbrMaterial3dResource::setGeometryThickness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far light goes inside a surface that lets it through. The "
            "further, the more what is behind is moved; 0 is a pane, which "
            "moves nothing. Also how thick what light goes into is, where no "
            "shadow of the light says it.")
      .property("geometryThinWalled",
                &PhPbrMaterial3dResource::geometryThinWalled,
                &PhPbrMaterial3dResource::setGeometryThinWalled)
      .meta(PhMeta::Description,
            "The mesh is a sheet with air behind it: a leaf, paper, a curtain, "
            "a window, a bubble. With a subsurfaceWeight light from behind "
            "shines through it; with a transmissionWeight it bends nothing and "
            "mirrors on both its sides. Usually doubleSided as well.")
      .property("subsurfaceWeight", &PhPbrMaterial3dResource::subsurfaceWeight,
                &PhPbrMaterial3dResource::setSubsurfaceWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of the surface light goes into, to come out beside, as "
            "of skin, wax and marble: shadows on it get soft, each colour by "
            "its own. The base colour is what the rest has. Where "
            "geometryThinWalled is on, how much of the light shines through "
            "the sheet or is thrown back by it.")
      .property("subsurfaceColor", &PhPbrMaterial3dResource::subsurfaceColor,
                &PhPbrMaterial3dResource::setSubsurfaceColor)
      .meta(PhMeta::Description,
            "The colour of the light that comes out. Where geometryThinWalled "
            "is on, the base colour's map colours it too.")
      .property("subsurfaceRadius", &PhPbrMaterial3dResource::subsurfaceRadius,
                &PhPbrMaterial3dResource::setSubsurfaceRadius)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far light goes inside before it is turned. About a "
            "millimetre for skin, a centimetre for wax.")
      .property("subsurfaceRadiusScale",
                &PhPbrMaterial3dResource::subsurfaceRadiusScale,
                &PhPbrMaterial3dResource::setSubsurfaceRadiusScale)
      .meta(PhMeta::Description,
            "How much of that each colour goes. With the most red, the edges "
            "of shadows glow red, as on skin.")
      .property("subsurfaceScatterAnisotropy",
                &PhPbrMaterial3dResource::subsurfaceScatterAnisotropy,
                &PhPbrMaterial3dResource::setSubsurfaceScatterAnisotropy)
      .meta(PhMeta::Min, -1.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Which way light goes on inside: at 1 all of it on to the far "
            "side, at -1 all of it back, at 0 half and half. Seen where "
            "geometryThinWalled is on or there is a subsurfaceTranslucency.")
      .property("subsurfaceTranslucency",
                &PhPbrMaterial3dResource::subsurfaceTranslucency,
                &PhPbrMaterial3dResource::setSubsurfaceTranslucency)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much a light behind it glows through, as through ears, wax "
            "and grapes. The thinner it is against the subsurfaceRadius, the "
            "more: a light that casts shadows knows how thick it is, for all "
            "others geometryThickness says it.")
      .property("uvScale", &PhPbrMaterial3dResource::uvScale,
                &PhPbrMaterial3dResource::setUvScale)
      .meta(PhMeta::Description,
            "How often the maps' pictures are there each way.")
      .property("uvOffset", &PhPbrMaterial3dResource::uvOffset,
                &PhPbrMaterial3dResource::setUvOffset)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Moves where on the pictures the surface begins, by parts of a "
            "picture: they go to the left and up.")
      .property("uvRotation", &PhPbrMaterial3dResource::uvRotation,
                &PhPbrMaterial3dResource::setUvRotation)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Turns the pictures clockwise, about the corner the texture "
            "coordinates begin at.")
      .property("uvSet", &PhPbrMaterial3dResource::uvSet,
                &PhPbrMaterial3dResource::setUvSet)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "Which of the mesh's texture coordinates the maps go by: 0 the "
            "first, 1 the second, which only some models have. Without them "
            "the maps are not there.")
      .property("mapPlacements", &PhPbrMaterial3dResource::mapPlacements,
                &PhPbrMaterial3dResource::setMapPlacements)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::OmitWhen, "empty")
      .meta(PhMeta::Description,
            "The maps that lie another way than uvScale, uvOffset, "
            "uvRotation and uvSet say, each with its own of the four. A "
            "model's file may have them.")
      .property("emissionColor", &PhPbrMaterial3dResource::emissionColor,
                &PhPbrMaterial3dResource::setEmissionColor)
      .property("emissionLuminance",
                &PhPbrMaterial3dResource::emissionLuminance,
                &PhPbrMaterial3dResource::setEmissionLuminance)
      .property("baseColorMap", &PhPbrMaterial3dResource::baseColorMap,
                &PhPbrMaterial3dResource::setBaseColorMap)
      .meta(PhMeta::PictureUse, "Color")
      .property("normalMap", &PhPbrMaterial3dResource::normalMap,
                &PhPbrMaterial3dResource::setNormalMap)
      .meta(PhMeta::PictureUse, "Normal")
      .property("metalnessRoughnessMap",
                &PhPbrMaterial3dResource::metalnessRoughnessMap,
                &PhPbrMaterial3dResource::setMetalnessRoughnessMap)
      .meta(PhMeta::PictureUse, "Data")
      .property("geometryOcclusionMap",
                &PhPbrMaterial3dResource::geometryOcclusionMap,
                &PhPbrMaterial3dResource::setGeometryOcclusionMap)
      .meta(PhMeta::PictureUse, "Data")
      .property("emissionColorMap", &PhPbrMaterial3dResource::emissionColorMap,
                &PhPbrMaterial3dResource::setEmissionColorMap)
      .meta(PhMeta::PictureUse, "Color")
      .property("specularRoughnessAnisotropyMap",
                &PhPbrMaterial3dResource::specularRoughnessAnisotropyMap,
                &PhPbrMaterial3dResource::setSpecularRoughnessAnisotropyMap)
      .meta(PhMeta::PictureUse, "Data")
      .meta(PhMeta::Description,
            "Red and green are which way highlights are drawn out, to the "
            "right and up, with none at half; the rotation turns that. Blue "
            "multiplies the anisotropy.")
      .property("fuzzColorMap", &PhPbrMaterial3dResource::fuzzColorMap,
                &PhPbrMaterial3dResource::setFuzzColorMap)
      .meta(PhMeta::PictureUse, "Color")
      .meta(PhMeta::Description,
            "Multiplies the fuzz's colour. Where it is dark there are fewer "
            "fibres, and where it is black there are none.")
      .property("fuzzRoughnessMap", &PhPbrMaterial3dResource::fuzzRoughnessMap,
                &PhPbrMaterial3dResource::setFuzzRoughnessMap)
      .meta(PhMeta::PictureUse, "Data")
      .meta(PhMeta::Description,
            "Its opacity multiplies the fuzz's roughness; the picture of the "
            "fuzz's colour may have it.")
      .property("coatWeightMap", &PhPbrMaterial3dResource::coatWeightMap,
                &PhPbrMaterial3dResource::setCoatWeightMap)
      .meta(PhMeta::PictureUse, "Data")
      .meta(PhMeta::Description,
            "Its red multiplies the coat's weight: where the coat is and where "
            "it is worn off.")
      .property("coatRoughnessMap", &PhPbrMaterial3dResource::coatRoughnessMap,
                &PhPbrMaterial3dResource::setCoatRoughnessMap)
      .meta(PhMeta::PictureUse, "Data")
      .meta(PhMeta::Description,
            "Its green multiplies the coat's roughness; the picture of the "
            "coat's weight may have it.")
      .property("coatNormalMap", &PhPbrMaterial3dResource::coatNormalMap,
                &PhPbrMaterial3dResource::setCoatNormalMap)
      .meta(PhMeta::PictureUse, "Normal")
      .meta(PhMeta::Description,
            "The unevenness of the coat itself. Without one it is as smooth as "
            "the mesh, whatever the normal map does below it.");
}
