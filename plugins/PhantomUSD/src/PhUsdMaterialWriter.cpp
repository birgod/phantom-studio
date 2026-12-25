#include "PhUsdMaterialWriter.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhString.hpp"
#include "os/PhFilePath.hpp"
#include "resource/3d/PhLitMaterial3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhUnlitMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "PhUsdNames.hpp"

#include <set>
#include <system_error>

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
  PhVector2f uvScale{1.0f, 1.0f};
  std::shared_ptr<PhTextureResource> colorMap;
  std::shared_ptr<PhTextureResource> surfaceMap; // G roughness, B metalness
  std::shared_ptr<PhTextureResource> normalMap;
  std::shared_ptr<PhTextureResource> occlusionMap;
  std::shared_ptr<PhTextureResource> emissionMap;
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
    look.uvScale = pbr->uvScale();
    look.colorMap = pbr->baseColorMap().shared();
    look.surfaceMap = pbr->metalnessRoughnessMap().shared();
    look.normalMap = pbr->normalMap().shared();
    look.occlusionMap = pbr->geometryOcclusionMap().shared();
    look.emissionMap = pbr->emissionColorMap().shared();
  } else if (const auto *lit =
                 dynamic_cast<const PhLitMaterial3dResource *>(&material)) {
    look.color = lit->baseColor();
    // What a highlight this tight is as a roughness.
    look.roughness = std::pow(2.0f / (lit->shininess() + 2.0f), 0.25f);
    look.emission = times(lit->emissionColor(), lit->emissionLuminance());
    look.uvScale = lit->uvScale();
    look.colorMap = lit->baseColorMap().shared();
    look.normalMap = lit->normalMap().shared();
    look.emissionMap = lit->emissionColorMap().shared();
  } else if (const auto *unlit =
                 dynamic_cast<const PhUnlitMaterial3dResource *>(&material)) {
    // It is as bright as it is, and sends back nothing.
    look.color = PhColor(0.0f, 0.0f, 0.0f, unlit->baseColor().a);
    look.roughness = 1.0f;
    look.emission = times(unlit->baseColor(), 1.0f);
    look.emissionMap = unlit->baseColorMap().shared();
    look.glowsOnly = true;
  } else {
    look.isKnown = false;
  }
  return look;
}

PhColor PhUsdMaterialWriter::tintOf(const PhMaterial3dResource *material) {
  if (!material)
    return PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  if (const auto *unlit =
          dynamic_cast<const PhUnlitMaterial3dResource *>(material))
    return unlit->baseColor();
  return lookOf(*material).color;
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

  // Where every picture is taken from the mesh.
  UsdShadeShader place;
  const auto textureAt = [&](const char *name,
                             const std::shared_ptr<PhTextureResource> &texture,
                             bool data) {
    UsdShadeShader shader;
    const std::string file = fileOf(texture);
    if (file.empty())
      return shader;
    if (!place) {
      place = shaderAt("Coordinates", "UsdPrimvarReader_float2");
      set(place, "varname", SdfValueTypeNames->String, std::string("st"));
      if (look.uvScale.x() != 1.0f || look.uvScale.y() != 1.0f) {
        UsdShadeShader scaled = shaderAt("Tiling", "UsdTransform2d");
        feed(scaled, "in", kFloat2, place, "result");
        set(scaled, "scale", kFloat2,
            GfVec2f(look.uvScale.x(), look.uvScale.y()));
        // The engine counts from the top, a stage from the bottom.
        set(scaled, "translation", kFloat2,
            GfVec2f(0.0f, 1.0f - look.uvScale.y()));
        place = scaled;
      }
    }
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
          textureAt("ColorTexture", look.colorMap, false)) {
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

  if (UsdShadeShader picture =
          textureAt("SurfaceTexture", look.surfaceMap, true)) {
    set(picture, "scale", kFloat4,
        GfVec4f(1.0f, look.roughness, look.metalness, 1.0f));
    feed(surface, "roughness", kFloat, picture, "g");
    feed(surface, "metallic", kFloat, picture, "b");
  } else {
    set(surface, "roughness", kFloat, look.roughness);
    set(surface, "metallic", kFloat, look.metalness);
  }
  if (UsdShadeShader picture =
          textureAt("NormalTexture", look.normalMap, true)) {
    set(picture, "scale", kFloat4, GfVec4f(2.0f, 2.0f, 2.0f, 1.0f));
    set(picture, "bias", kFloat4, GfVec4f(-1.0f, -1.0f, -1.0f, 0.0f));
    feed(surface, "normal", SdfValueTypeNames->Normal3f, picture, "rgb");
  }
  if (UsdShadeShader picture =
          textureAt("OcclusionTexture", look.occlusionMap, true))
    feed(surface, "occlusion", kFloat, picture, "r");
  else if (look.occlusion != 1.0f)
    set(surface, "occlusion", kFloat, look.occlusion);
  if (UsdShadeShader picture =
          textureAt("EmissionTexture", look.emissionMap, false)) {
    set(picture, "scale", kFloat4,
        GfVec4f(look.emission.r, look.emission.g, look.emission.b, 1.0f));
    feed(surface, "emissiveColor", kColor, picture, "rgb");
  } else if (rgb(look.emission) != GfVec3f(0.0f) &&
             !(colored && look.glowsOnly)) {
    set(surface, "emissiveColor", kColor, rgb(look.emission));
  }
  set(surface, "ior", kFloat, look.ior);
  if (look.coat > 0.0f) {
    set(surface, "clearcoat", kFloat, look.coat);
    set(surface, "clearcoatRoughness", kFloat, look.coatRoughness);
  }
  return at->second = material;
}
