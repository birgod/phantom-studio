#include "PhUsdMaterialWriter.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhString.hpp"
#include "core/PhUvPlacement.hpp"
#include "os/PhFilePath.hpp"
#include "resource/3d/PhLitMaterial3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhUnlitMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "PhUsdMaterialXWriter.hpp"
#include "PhUsdNames.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <pxr/usd/usdGeom/scope.h>
#include <pxr/usd/usdShade/shader.h>

using namespace pxr;

// What a UsdPreviewSurface has a place for.
struct PhUsdMaterialWriter::Look {
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};
  float metalness = 0.0f;
  float roughness = 0.5f;
  float ior = 1.5f;
  float coat = 0.0f;
  float coatRoughness = 0.01f;
  PhColor emission{0.0f, 0.0f, 0.0f, 1.0f}; // as bright as it is
  float occlusion = 1.0f;
  float cutoff = 0.0f;
  bool seeThrough = false;
  // Its light is added to what is behind, which no preview surface does.
  bool addsLight = false;
  std::shared_ptr<PhTextureResource> colorMap;
  std::shared_ptr<PhTextureResource> surfaceMap; // G roughness, B metalness
  std::shared_ptr<PhTextureResource> normalMap;
  std::shared_ptr<PhTextureResource> occlusionMap;
  std::shared_ptr<PhTextureResource> emissionMap;
  std::shared_ptr<PhTextureResource> coatMap;          // R
  std::shared_ptr<PhTextureResource> coatRoughnessMap; // G
  PhUvPlacement colorPlace;
  PhUvPlacement surfacePlace;
  PhUvPlacement normalPlace;
  PhUvPlacement occlusionPlace;
  PhUvPlacement emissionPlace;
  PhUvPlacement coatPlace;
  PhUvPlacement coatRoughnessPlace;
  bool glowsOnly = false; // its colour is what it sends out
  bool isKnown = true;
};

PhUsdMaterialWriter::PhUsdMaterialWriter(UsdStageRefPtr stage, SdfPath scope,
                                         std::filesystem::path pictures,
                                         std::string from,
                                         std::map<std::string, int> &leftOut)
    : _stage(std::move(stage)), _scope(std::move(scope)),
      _pictures(std::move(pictures)), _from(std::move(from)),
      _leftOut(leftOut) {}

namespace {

PhColor times(const PhColor &color, float by) {
  return PhColor(color.r * by, color.g * by, color.b * by, 1.0f);
}

// An unlit material's colours are as they are seen.
PhColor lightOf(const PhColor &seen) {
  const auto light = [](float v) { return std::pow(std::max(v, 0.0f), 2.2f); };
  return PhColor(light(seen.r), light(seen.g), light(seen.b), seen.a);
}

GfVec3f rgb(const PhColor &color) { return GfVec3f(color.r, color.g, color.b); }

} // namespace

PhUsdMaterialWriter::Look
PhUsdMaterialWriter::lookOf(const PhMaterial3dResource &material) {
  Look look;
  if (const auto *surface =
          dynamic_cast<const PhSurfaceMaterial3dResource *>(&material)) {
    look.cutoff = surface->alphaCutoff();
    look.seeThrough = surface->transparent();
    look.addsLight = surface->additive();
  }
  if (const auto *pbr =
          dynamic_cast<const PhPbrMaterial3dResource *>(&material)) {
    look.color = pbr->baseColor();
    look.metalness = pbr->baseMetalness();
    look.roughness = pbr->specularRoughness();
    look.ior = pbr->specularIor();
    look.coat = pbr->coatWeight();
    look.coatRoughness = pbr->coatRoughness();
    look.emission = times(pbr->emissionColor(), pbr->emissionLuminance());
    look.occlusion = pbr->geometryOcclusion();
    look.colorMap = pbr->baseColorMap().shared();
    look.surfaceMap = pbr->metalnessRoughnessMap().shared();
    look.normalMap = pbr->normalMap().shared();
    look.occlusionMap = pbr->geometryOcclusionMap().shared();
    look.emissionMap = pbr->emissionColorMap().shared();
    look.colorPlace = pbr->placementOf(PhPbrMap::BaseColor);
    look.surfacePlace = pbr->placementOf(PhPbrMap::MetalnessRoughness);
    look.normalPlace = pbr->placementOf(PhPbrMap::Normal);
    look.occlusionPlace = pbr->placementOf(PhPbrMap::GeometryOcclusion);
    look.emissionPlace = pbr->placementOf(PhPbrMap::EmissionColor);
    look.coatMap = pbr->coatWeightMap().shared();
    look.coatRoughnessMap = pbr->coatRoughnessMap().shared();
    look.coatPlace = pbr->placementOf(PhPbrMap::CoatWeight);
    look.coatRoughnessPlace = pbr->placementOf(PhPbrMap::CoatRoughness);
  } else if (const auto *lit =
                 dynamic_cast<const PhLitMaterial3dResource *>(&material)) {
    look.color = lit->baseColor();
    // What a highlight this tight is as a roughness.
    look.roughness = std::pow(2.0f / (lit->shininess() + 2.0f), 0.25f);
    look.emission = times(lit->emissionColor(), lit->emissionLuminance());
    look.colorPlace = look.normalPlace = look.emissionPlace = {lit->uvScale()};
    look.colorMap = lit->baseColorMap().shared();
    look.normalMap = lit->normalMap().shared();
    look.emissionMap = lit->emissionColorMap().shared();
  } else if (const auto *unlit =
                 dynamic_cast<const PhUnlitMaterial3dResource *>(&material)) {
    // It is as bright as it is, and sends back nothing.
    look.color = PhColor(0.0f, 0.0f, 0.0f, unlit->baseColor().a);
    look.roughness = 1.0f;
    look.emission = times(lightOf(unlit->baseColor()), 1.0f);
    look.emissionMap = unlit->baseColorMap().shared();
    look.glowsOnly = true;
  } else {
    look.isKnown = false;
  }
  return look;
}

GfVec3f PhUsdTint::of(const PhColor &vertex) const {
  return GfCompMult(rgb(isOfSeen ? lightOf(vertex) : vertex), color);
}

PhUsdTint PhUsdMaterialWriter::tintOf(const PhMaterial3dResource *material) {
  if (!material)
    return {};
  if (const auto *unlit =
          dynamic_cast<const PhUnlitMaterial3dResource *>(material))
    return {rgb(lightOf(unlit->baseColor())), true};
  return {rgb(lookOf(*material).color)};
}

bool PhUsdMaterialWriter::hasColorMap(const PhMaterial3dResource *material) {
  if (!material)
    return false;
  const Look look = lookOf(*material);
  return look.colorMap ||
         (look.emissionMap &&
          dynamic_cast<const PhUnlitMaterial3dResource *>(material));
}

std::string
PhUsdMaterialWriter::fileOf(const std::shared_ptr<PhTextureResource> &texture) {
  if (!texture)
    return {};
  const auto [at, fresh] = _files.emplace(texture, std::string());
  if (!fresh)
    return at->second;
  std::shared_ptr<const PhImage> image = texture->acquireImage();
  if (!image || !image->isValid()) {
    ++_leftOut["picture that is only on the GPU"];
    return {};
  }
  // As PhEncodeImage takes them.
  if (const int channels = image->channels();
      phBytesPerChannel(image->format()) != 1 ||
      (channels != 1 && channels != 3 && channels != 4))
    image = PhImageOps::convert(*image, PhPixelFormat::RGBA8);
  std::error_code error;
  std::filesystem::create_directories(_pictures, error);
  // Names that differ in their capitals alone are one file on some systems.
  std::set<std::string> taken;
  for (const auto &[other, file] : _files)
    taken.insert(PhString::toLower(file));
  const std::string base = phUsdNameOf(texture->name());
  std::string name = base + ".png";
  for (int n = 1; taken.contains(PhString::toLower(_from + "/" + name)); ++n)
    name = base + "_" + std::to_string(n) + ".png";
  if (!image ||
      !PhWriteImage(PhFilePath::toUtf8(_pictures / PhFilePath::fromUtf8(name)),
                    *image)) {
    ++_leftOut["picture that cannot be written"];
    return {};
  }
  return at->second = _from + "/" + name;
}

UsdShadeMaterial
PhUsdMaterialWriter::write(const std::shared_ptr<PhMaterial3dResource> &from,
                           bool colored) {
  if (!from)
    return UsdShadeMaterial();
  const auto [at, fresh] =
      _made.emplace(std::pair(from, colored), UsdShadeMaterial());
  if (!fresh)
    return at->second;
  const Look look = lookOf(*from);
  if (!look.isKnown)
    ++_leftOut[from->typeInfo() ? from->typeInfo()->name()
                                : std::string("material of its own kind")];
  if (look.addsLight)
    ++_leftOut["light a material adds to what is behind it"];
  if (const auto *pbr =
          dynamic_cast<const PhPbrMaterial3dResource *>(from.get());
      pbr && pbr->specularRetroreflection() > 0.0f)
    ++_leftOut["light a material sends back to where it came from"];

  UsdGeomScope::Define(_stage, _scope);
  const SdfPath path = phUsdFreePath(_stage, _scope, from->name());
  const auto material = UsdShadeMaterial::Define(_stage, path);
  const auto shaderAt = [&](const char *name, const char *id) {
    auto shader =
        UsdShadeShader::Define(_stage, path.AppendChild(TfToken(name)));
    shader.CreateIdAttr().Set(TfToken(id));
    return shader;
  };
  const auto set = [](UsdShadeShader &shader, const char *name,
                      const SdfValueTypeName &type, const auto &value) {
    shader.CreateInput(TfToken(name), type).Set(value);
  };
  const auto feed = [](UsdShadeShader &shader, const char *name,
                       const SdfValueTypeName &type, UsdShadeShader &by,
                       const char *output) {
    shader.CreateInput(TfToken(name), type)
        .ConnectToSource(by.CreateOutput(TfToken(output), type));
  };
  const auto &kFloat = SdfValueTypeNames->Float;
  const auto &kFloat2 = SdfValueTypeNames->Float2;
  const auto &kFloat3 = SdfValueTypeNames->Float3;
  const auto &kFloat4 = SdfValueTypeNames->Float4;
  const auto &kColor = SdfValueTypeNames->Color3f;
  const auto &kToken = SdfValueTypeNames->Token;

  UsdShadeShader surface = shaderAt("Surface", "UsdPreviewSurface");
  material.CreateSurfaceOutput().ConnectToSource(
      surface.CreateOutput(TfToken("surface"), kToken));

  // Where the pictures are taken from the mesh: its coordinates, and a step
  // for each way they lie on it.
  UsdShadeShader coordinatesOf[2]; // PhUvPlacement::uvSet
  std::vector<std::pair<PhUvPlacement, UsdShadeShader>> places;
  const auto placeAt = [&](const PhUvPlacement &lies) {
    const bool second = lies.uvSet == 1;
    UsdShadeShader &coordinates = coordinatesOf[second];
    if (!coordinates) {
      coordinates = shaderAt(second ? "Coordinates_1" : "Coordinates",
                             "UsdPrimvarReader_float2");
      set(coordinates, "varname", SdfValueTypeNames->String,
          std::string(second ? "st1" : "st"));
    }
    PhUvPlacement asItIs;
    asItIs.uvSet = lies.uvSet;
    if (lies == asItIs)
      return coordinates;
    for (const auto &[made, shader] : places)
      if (made == lies)
        return shader;
    UsdShadeShader step = shaderAt(
        places.empty() ? "Tiling"
                       : ("Tiling_" + std::to_string(places.size())).c_str(),
        "UsdTransform2d");
    feed(step, "in", kFloat2, coordinates, "result");
    set(step, "scale", kFloat2, GfVec2f(lies.scale.x(), lies.scale.y()));
    if (lies.rotation != 0.0f)
      set(step, "rotation", kFloat, lies.rotation);
    // The engine counts from the top, a stage from the bottom.
    const PhVector2f bottom = lies.at(PhVector2f(0.0f, 1.0f));
    set(step, "translation", kFloat2, GfVec2f(bottom.x(), 1.0f - bottom.y()));
    places.emplace_back(lies, step);
    return step;
  };
  const auto textureAt = [&](const char *name,
                             const std::shared_ptr<PhTextureResource> &texture,
                             const PhUvPlacement &lies, bool data) {
    UsdShadeShader shader;
    const std::string file = fileOf(texture);
    if (file.empty())
      return shader;
    UsdShadeShader place = placeAt(lies);
    shader = shaderAt(name, "UsdUVTexture");
    set(shader, "file", SdfValueTypeNames->Asset, SdfAssetPath(file));
    set(shader, "sourceColorSpace", kToken, TfToken(data ? "raw" : "sRGB"));
    const auto wrap = [](PhTextureWrap mode) {
      return TfToken(mode == PhTextureWrap::ClampToEdge      ? "clamp"
                     : mode == PhTextureWrap::MirroredRepeat ? "mirror"
                                                             : "repeat");
    };
    set(shader, "wrapS", kToken, wrap(texture->wrapU()));
    set(shader, "wrapT", kToken, wrap(texture->wrapV()));
    feed(shader, "st", kFloat2, place, "result");
    return shader;
  };

  const bool blends = look.seeThrough || look.cutoff > 0.0f;
  if (UsdShadeShader picture =
          textureAt("ColorTexture", look.colorMap, look.colorPlace, false)) {
    set(picture, "scale", kFloat4,
        GfVec4f(look.color.r, look.color.g, look.color.b, look.color.a));
    feed(surface, "diffuseColor", kColor, picture, "rgb");
    if (blends)
      feed(surface, "opacity", kFloat, picture, "a");
  } else {
    if (colored) {
      UsdShadeShader reader = shaderAt("Color", "UsdPrimvarReader_float3");
      set(reader, "varname", SdfValueTypeNames->String,
          std::string("displayColor"));
      set(reader, "fallback", kFloat3,
          rgb(look.glowsOnly ? look.emission : look.color));
      feed(surface, look.glowsOnly ? "emissiveColor" : "diffuseColor", kColor,
           reader, "result");
    }
    if (!colored || look.glowsOnly) {
      set(surface, "diffuseColor", kColor, rgb(look.color));
    }
    if (blends)
      set(surface, "opacity", kFloat, look.color.a);
  }
  if (look.cutoff > 0.0f)
    set(surface, "opacityThreshold", kFloat, look.cutoff);

  if (UsdShadeShader picture = textureAt("SurfaceTexture", look.surfaceMap,
                                         look.surfacePlace, true)) {
    set(picture, "scale", kFloat4,
        GfVec4f(1.0f, look.roughness, look.metalness, 1.0f));
    feed(surface, "roughness", kFloat, picture, "g");
    feed(surface, "metallic", kFloat, picture, "b");
  } else {
    set(surface, "roughness", kFloat, look.roughness);
    set(surface, "metallic", kFloat, look.metalness);
  }
  if (UsdShadeShader picture =
          textureAt("NormalTexture", look.normalMap, look.normalPlace, true)) {
    set(picture, "scale", kFloat4, GfVec4f(2.0f, 2.0f, 2.0f, 1.0f));
    set(picture, "bias", kFloat4, GfVec4f(-1.0f, -1.0f, -1.0f, 0.0f));
    feed(surface, "normal", SdfValueTypeNames->Normal3f, picture, "rgb");
  }
  if (UsdShadeShader picture = textureAt("OcclusionTexture", look.occlusionMap,
                                         look.occlusionPlace, true))
    feed(surface, "occlusion", kFloat, picture, "r");
  else if (look.occlusion != 1.0f)
    set(surface, "occlusion", kFloat, look.occlusion);
  if (UsdShadeShader picture = textureAt("EmissionTexture", look.emissionMap,
                                         look.emissionPlace, false)) {
    set(picture, "scale", kFloat4,
        GfVec4f(look.emission.r, look.emission.g, look.emission.b, 1.0f));
    feed(surface, "emissiveColor", kColor, picture, "rgb");
  } else if (rgb(look.emission) != GfVec3f(0.0f) &&
             !(colored && look.glowsOnly)) {
    set(surface, "emissiveColor", kColor, rgb(look.emission));
  }
  set(surface, "ior", kFloat, look.ior);
  if (look.coat > 0.0f) {
    if (UsdShadeShader picture =
            textureAt("CoatTexture", look.coatMap, look.coatPlace, true)) {
      set(picture, "scale", kFloat4, GfVec4f(look.coat, 1.0f, 1.0f, 1.0f));
      feed(surface, "clearcoat", kFloat, picture, "r");
    } else {
      set(surface, "clearcoat", kFloat, look.coat);
    }
    if (UsdShadeShader picture =
            textureAt("CoatRoughnessTexture", look.coatRoughnessMap,
                      look.coatRoughnessPlace, true)) {
      set(picture, "scale", kFloat4,
          GfVec4f(1.0f, look.coatRoughness, 1.0f, 1.0f));
      feed(surface, "clearcoatRoughness", kFloat, picture, "g");
    } else {
      set(surface, "clearcoatRoughness", kFloat, look.coatRoughness);
    }
  }
  if (const auto *pbr =
          dynamic_cast<const PhPbrMaterial3dResource *>(from.get());
      pbr && phUsdNeedsMaterialX(*pbr))
    phUsdWriteMaterialX(
        material, *pbr, colored,
        [this](const std::shared_ptr<PhTextureResource> &texture) {
          return fileOf(texture);
        });
  return at->second = material;
}
