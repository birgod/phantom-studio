#include "PhUsdMaterials.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <numbers>
#include <tuple>
#include <utility>

#include <pxr/base/gf/half.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/ar/resolvedPath.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usdShade/shader.h>
#include <pxr/usd/usdShade/udimUtils.h>

using namespace pxr;

// 8 bits a channel: grey, RGB or RGBA.
struct PhUsdMaterials::Image {
  int width = 0;
  int height = 0;
  int channels = 0;
  PhByteArray pixels;
  bool fromLight = false; // it was floats
};

// One channel of a texture made here: a component of an image through a table,
// or without an image, one value.
struct PhUsdMaterials::Channel {
  std::shared_ptr<const Image> image;
  int component = 0;
  std::array<uint8_t, 256> table{};

  static Channel of(uint8_t value) {
    Channel channel;
    channel.table.fill(value);
    return channel;
  }
  bool isPlain() const {
    for (int i = 0; i < 256; ++i)
      if (table[i] != i)
        return false;
    return image != nullptr;
  }
};

namespace {

// What the engine's shaders decode a colour map with.
constexpr float Gamma = 2.2f;

} // namespace

std::string phUsdKey(const SdfPath &path) {
  return path.GetString().substr(path.IsAbsolutePath() ? 1 : 0);
}

PhUsdMaterials::PhUsdMaterials(std::string filepath, UsdTimeCode time,
                               double metres, Ph3dDecodeResult &out)
    : _filepath(std::move(filepath)), _time(time),
      _metres(static_cast<float>(metres)), _out(out),
      _materialX(time, [this](const UsdShadeShader &shader) {
        return fileOf(shader);
      }) {}

PhUsdMaterials::~PhUsdMaterials() = default;

const PhUsdSurface &
PhUsdMaterials::surfaceOf(const UsdShadeMaterial &material) {
  // Every instance's copy is one material.
  UsdPrim prim = material.GetPrim();
  if (prim.IsInstanceProxy())
    prim = prim.GetPrimInPrototype();
  const auto found = _surfaces.find(prim.GetPath());
  if (found != _surfaces.end())
    return found->second;
  return _surfaces.emplace(prim.GetPath(), read(material)).first->second;
}

namespace {

std::string listed(const std::vector<std::string> &names) {
  std::string list;
  for (const std::string &name : names)
    list += (list.empty() ? "" : ", ") + name;
  return list;
}

} // namespace

PhUsdSurface PhUsdMaterials::read(const UsdShadeMaterial &material) {
  const std::string path = material.GetPath().GetString();
  const UsdShadeShader shader = material.ComputeSurfaceSource();
  TfToken id;
  if (shader)
    shader.GetShaderId(&id);
  const bool preview = id == "UsdPreviewSurface";

  // MaterialX's says more, and stands before the other -- unless a part of it
  // cannot be read, and the other is made to look like it as it is.
  auto rich = _materialX.read(
      material.ComputeSurfaceSource(TfTokenVector{TfToken("mtlx")}));
  if (rich && (rich->unread.empty() || !preview)) {
    if (!rich->unread.empty())
      PH_LOG_WARN("PhUsdReader: '{}' in '{}' is made without what is not read "
                  "of it: {}",
                  path, _filepath, listed(rich->unread));
    if (!rich->missing.empty())
      PH_LOG_INFO("PhUsdReader: '{}' in '{}' has what a material here has not: "
                  "{}",
                  path, _filepath, listed(rich->missing));
    // Most of them have no place for it.
    if (preview && rich->occlusion.isValue() && !rich->occlusion.value)
      rich->occlusion = inputOf(shader, "occlusion");
    return make(material, *rich);
  }
  if (preview) {
    if (rich)
      PH_LOG_INFO("PhUsdReader: '{}' in '{}' is its UsdPreviewSurface, for "
                  "these of its MaterialX nodes are not read: {}",
                  path, _filepath, listed(rich->unread));
    return make(material, previewSurface(shader));
  }

  PH_LOG_WARN("PhUsdReader: '{}' in '{}' has no surface that is read{}, so it "
              "is plain",
              path, _filepath,
              id.IsEmpty() ? std::string() : " but a " + id.GetString());
  PhUsdSurface surface;
  surface.colorSet = TfToken("displayColor");
  surface.material = static_cast<int>(_out.materials.size());
  Ph3dDecodeMaterial plain;
  plain.name = material.GetPrim().GetName().GetString();
  plain.key = phUsdKey(material.GetPath());
  _out.materials.push_back(std::move(plain));
  return surface;
}

PhUsdShaded PhUsdMaterials::previewSurface(const UsdShadeShader &shader) {
  const PhColor black(0.0f, 0.0f, 0.0f, 1.0f);
  PhUsdShaded made;
  made.color = inputOf(shader, "diffuseColor");
  if (made.color.isValue() && !made.color.value)
    made.color.value = GfVec4f(0.18f, 0.18f, 0.18f, 1.0f);
  made.opacity = inputOf(shader, "opacity");
  made.metalness = inputOf(shader, "metallic");
  made.roughness = inputOf(shader, "roughness");
  if (made.roughness.isValue() && !made.roughness.value)
    made.roughness.value = GfVec4f(0.5f);
  made.normal = inputOf(shader, "normal");
  made.occlusion = inputOf(shader, "occlusion");
  made.emission = inputOf(shader, "emissiveColor");
  made.cutoff = inputOf(shader, "opacityThreshold").number(0.0f);
  made.ior = inputOf(shader, "ior").number(1.5f);
  if (inputOf(shader, "useSpecularWorkflow").number(0.0f) != 0.0f)
    made.head = inputOf(shader, "specularColor").color(black);
  made.coatWeight = inputOf(shader, "clearcoat");
  made.coatRoughness = inputOf(shader, "clearcoatRoughness");
  if (made.coatRoughness.isValue() && !made.coatRoughness.value)
    made.coatRoughness.value = GfVec4f(0.01f);
  made.isCoatAsBelow = true;
  return made;
}

PhUsdSurface PhUsdMaterials::make(const UsdShadeMaterial &material,
                                  const PhUsdShaded &shaded) {
  Ph3dDecodeMaterial made;
  made.name = material.GetPrim().GetName().GetString();
  made.key = phUsdKey(material.GetPath());
  PhUsdSurface surface;
  const auto &[color, opacity, metalness, roughness, normal, occlusion,
               emission] =
      std::tie(shaded.color, shaded.opacity, shaded.metalness, shaded.roughness,
               shaded.normal, shaded.occlusion, shaded.emission);

  made.baseColor = color.color({1.0f, 1.0f, 1.0f, 1.0f});
  if (!color.primvar.IsEmpty()) {
    surface.colorSet = color.primvar;
    made.baseColor = PhColor(color.tint[0], color.tint[1], color.tint[2], 1.0f);
  }
  const float alpha = std::clamp(opacity.number(1.0f), 0.0f, 1.0f);
  const float threshold = shaded.cutoff;
  const bool seeThrough = opacity.texture || alpha < 1.0f;
  if (threshold > 0.0f)
    made.alphaCutoff = threshold;
  else
    made.transparent = seeThrough;
  made.baseColorMap = baseColorMap(color, opacity, seeThrough || threshold > 0,
                                   made.key + ".baseColor", made.baseColor);
  made.baseColor.a = alpha;

  made.baseMetalness = metalness.number(0.0f);
  made.specularRoughness = roughness.number(0.5f);
  setStretch(shaded, made);
  if (made.metalnessRoughnessMap < 0) {
    PhUsdInput rough = roughness;
    if (rough.isValue())
      rough.value = GfVec4f(made.specularRoughness);
    made.metalnessRoughnessMap = metalnessRoughnessMap(
        metalness, rough, made.key + ".metalnessRoughness");
  }
  if (made.metalnessRoughnessMap >= 0) {
    if (metalness.texture)
      made.baseMetalness = 1.0f;
    if (roughness.texture)
      made.specularRoughness = 1.0f;
  }

  made.baseDiffuseRoughness = shaded.diffuseRoughness;
  made.specularIor = shaded.ior;
  made.specularWeight = shaded.specularWeight;
  made.specularColor = shaded.specularColor;
  if (shaded.head) {
    // It says what is reflected head on, where the engine derives that from
    // the index of refraction: 4% at 1.5. Far above it, it is a metal.
    const PhColor head = *shaded.head;
    const float most = std::max({head.r, head.g, head.b});
    made.specularIor = 1.5f;
    if (most > 0.2f) {
      made.baseMetalness = 1.0f;
      made.baseColor = PhColor(head.r, head.g, head.b, made.baseColor.a);
    } else {
      made.baseMetalness = 0.0f;
      made.specularWeight = std::min(most / 0.04f, 1.0f);
      if (most > 0.0f)
        made.specularColor =
            PhColor(head.r / most, head.g / most, head.b / most, 1.0f);
    }
  }
  made.coatWeightMap =
      numberMap(shaded.coatWeight, 0, made.key + ".coatWeight");
  made.coatWeight =
      made.coatWeightMap >= 0 ? 1.0f : shaded.coatWeight.number(0.0f);
  made.coatRoughness = shaded.coatRoughness.number(0.0f);
  if (made.coatWeight > 0.0f) {
    made.coatRoughnessMap =
        numberMap(shaded.coatRoughness, 1, made.key + ".coatRoughness");
    if (made.coatRoughnessMap >= 0)
      made.coatRoughness = 1.0f;
  }
  made.coatIor = shaded.coatIor;
  made.coatDarkening = shaded.coatDarkening;
  made.coatColor = shaded.coatColor;
  setCoatStretch(shaded, made);
  made.thinFilmWeight = shaded.filmWeight;
  made.thinFilmThickness = shaded.filmThickness;
  made.thinFilmIor = shaded.filmIor;
  made.fuzzWeight =
      shaded.fuzzWeight.texture ? 1.0f : shaded.fuzzWeight.number(0.0f);
  made.fuzzColor = shaded.fuzzColor.color({1.0f, 1.0f, 1.0f, 1.0f});
  made.fuzzRoughness = shaded.fuzzRoughness.number(0.5f);
  if (made.fuzzWeight > 0.0f) {
    made.fuzzColorMap = fuzzColorMap(shaded.fuzzColor, shaded.fuzzWeight,
                                     made.key + ".fuzzColor", made.fuzzColor);
    made.fuzzRoughnessMap =
        numberMap(shaded.fuzzRoughness, 3, made.key + ".fuzzRoughness");
    if (made.fuzzRoughnessMap >= 0)
      made.fuzzRoughness = 1.0f;
  }
  made.doubleSided = shaded.thin;
  made.geometryThinWalled = shaded.thin;
  if (shaded.transmission > 0.0f) {
    made.transmissionWeight = shaded.transmission;
    made.transmissionColor = shaded.transmissionColor;
    made.transmissionDepth = shaded.transmissionDepth * _metres;
    made.transmissionDispersionScale = shaded.dispersionScale;
    made.transmissionDispersionAbbeNumber = shaded.dispersionAbbe;
    if (shaded.thickness)
      made.geometryThickness = *shaded.thickness * _metres;
  }
  if (shaded.subsurface > 0.0f) {
    made.subsurfaceWeight = shaded.subsurface;
    made.subsurfaceColor = shaded.subsurfaceColor;
    made.subsurfaceRadius = shaded.subsurfaceRadius * _metres;
    made.subsurfaceRadiusScale = shaded.subsurfaceRadiusScale;
    made.subsurfaceScatterAnisotropy = shaded.scatterAnisotropy;
  }

  if (shaded.luminance > 0.0f) {
    made.emissionColor = emission.color({0.0f, 0.0f, 0.0f, 1.0f});
    made.emissionColorMap =
        emissionMap(emission, made.key + ".emission", made.emissionColor);
    if (made.emissionColor.r > 0.0f || made.emissionColor.g > 0.0f ||
        made.emissionColor.b > 0.0f)
      made.emissionLuminance = shaded.luminance;
  }
  made.normalMap = normalMap(normal, made.key + ".normal");
  const PhUsdInput &coatNormal =
      shaded.isCoatAsBelow ? normal : shaded.coatNormal;
  if (made.coatWeight > 0.0f)
    made.coatNormalMap = shaded.isCoatAsBelow
                             ? made.normalMap
                             : normalMap(coatNormal, made.key + ".coatNormal");
  made.geometryOcclusion = occlusion.number(1.0f);
  made.geometryOcclusionMap = numberMap(occlusion, 0, made.key + ".occlusion");

  // Laid out two ways at most, for a vertex has two sets of coordinates; what
  // is made into one map lies as the first of it.
  bool isLost = false;
  const auto lies = [&](PhPbrMap map, int taken,
                        const std::vector<const Input *> &inputs) {
    const PhUsdCoordinates *uv = nullptr;
    for (const Input *input : inputs)
      if (taken >= 0 && input->texture) {
        if (!uv)
          uv = &input->texture->uv;
        isLost |= !uv->isAs(input->texture->uv);
      }
    if (!uv)
      return;
    if (surface.uv.set.IsEmpty())
      surface.uv = *uv;
    if (surface.uv.isAs(*uv))
      return;
    if (!surface.secondUv)
      surface.secondUv = *uv;
    if (!surface.secondUv->isAs(*uv)) {
      isLost = true;
      return;
    }
    PhUvPlacement second;
    second.uvSet = 1;
    made.mapPlacements.push_back({map, second});
  };
  lies(PhPbrMap::BaseColor, made.baseColorMap, {&color, &opacity});
  lies(PhPbrMap::Normal, made.normalMap, {&normal});
  lies(PhPbrMap::CoatNormal, made.coatNormalMap, {&coatNormal});
  lies(PhPbrMap::CoatWeight, made.coatWeightMap, {&shaded.coatWeight});
  lies(PhPbrMap::CoatRoughness, made.coatRoughnessMap, {&shaded.coatRoughness});
  // What only goes by the other of these two lies as that does.
  lies(PhPbrMap::MetalnessRoughness, made.metalnessRoughnessMap,
       roughness.texture || metalness.texture
           ? std::vector<const Input *>{&roughness, &metalness}
           : std::vector<const Input *>{&shaded.anisotropy});
  lies(PhPbrMap::SpecularRoughnessAnisotropy,
       made.specularRoughnessAnisotropyMap,
       shaded.anisotropy.texture || shaded.turn.texture ||
               shaded.tangent.texture
           ? std::vector<const Input *>{&shaded.tangent, &shaded.anisotropy,
                                        &shaded.turn}
           : std::vector<const Input *>{&roughness});
  lies(PhPbrMap::FuzzColor, made.fuzzColorMap,
       {&shaded.fuzzColor, &shaded.fuzzWeight});
  lies(PhPbrMap::FuzzRoughness, made.fuzzRoughnessMap, {&shaded.fuzzRoughness});
  lies(PhPbrMap::GeometryOcclusion, made.geometryOcclusionMap, {&occlusion});
  lies(PhPbrMap::EmissionColor, made.emissionColorMap, {&emission});
  if (isLost)
    PH_LOG_WARN("PhUsdReader: the textures of '{}' in '{}' are laid out in "
                "more ways than are read; some are laid out as the first",
                material.GetPath().GetString(), _filepath);

  surface.material = static_cast<int>(_out.materials.size());
  _out.materials.push_back(std::move(made));
  return surface;
}

PhUsdMaterials::Input PhUsdMaterials::inputOf(const UsdShadeShader &shader,
                                              const char *name) {
  Input input;
  TfToken id;
  const UsdShadeShader feeding = phUsdFeeding(shader, name, &id);
  if (!feeding) {
    input.value = phUsdNumbers(phUsdConstant(shader, name, _time));
    return input;
  }
  if (id == "UsdUVTexture") {
    Texture texture = phUsdUvTexture(
        feeding, phUsdSource(shader, name).GetBaseName().GetString(), _time);
    texture.path = fileOf(feeding);
    if (!texture.path.empty())
      input.texture = std::move(texture);
    else
      input.value = texture.fallback;
  } else if (id.GetString().starts_with("UsdPrimvarReader")) {
    input.primvar =
        TfToken(phUsdText(phUsdConstant(feeding, "varname", _time)));
    input.value = phUsdNumbers(phUsdConstant(feeding, "fallback", _time));
  } else {
    PH_LOG_WARN("PhUsdReader: '{}' in '{}' is a {}, which is not read",
                feeding.GetPath().GetString(), _filepath, id.GetString());
  }
  return input;
}

std::string PhUsdMaterials::fileOf(const UsdShadeShader &shader) {
  const VtValue file = phUsdConstant(shader, "file", _time);
  if (!file.IsHolding<SdfAssetPath>())
    return {};
  const SdfAssetPath &asset = file.UncheckedGet<SdfAssetPath>();
  std::string path = asset.GetResolvedPath();
  if (UsdShadeUdimUtils::IsUdimIdentifier(asset.GetAssetPath())) {
    // One picture per unit square, of which the engine has the first.
    path.clear();
    const auto stack = phUsdSource(shader, "file").GetPropertyStack(_time);
    const auto tiles = UsdShadeUdimUtils::ResolveUdimTilePaths(
        asset.GetAssetPath(),
        stack.empty() ? SdfLayerHandle() : stack[0]->GetLayer());
    if (!tiles.empty()) {
      path = tiles[0].first;
      if (tiles.size() > 1)
        PH_LOG_WARN("PhUsdReader: '{}' in '{}' is {} tiles (UDIM), of which "
                    "only the first is read",
                    asset.GetAssetPath(), _filepath, tiles.size());
    }
  }
  if (path.empty()) {
    if (!asset.GetAssetPath().empty())
      PH_LOG_WARN("PhUsdReader: '{}' names '{}', which is not there", _filepath,
                  asset.GetAssetPath());
  } else if (!imageAt(path, false)) {
    path.clear();
  }
  return path;
}

std::shared_ptr<const PhUsdMaterials::Image>
PhUsdMaterials::imageAt(const std::string &path, bool data) {
  const std::string key = (data ? "data:" : "color:") + path;
  if (const auto found = _images.find(key); found != _images.end())
    return found->second;
  auto &kept = _images[key];

  // Through the resolver, which reads inside a .usdz as well.
  auto &resolver = ArGetResolver();
  const auto asset = resolver.OpenAsset(ArResolvedPath(path));
  const std::shared_ptr<const char> bytes =
      asset ? asset->GetBuffer() : nullptr;
  PhImage decoded;
  if (!bytes ||
      !PhDecodeImage(reinterpret_cast<const uint8_t *>(bytes.get()),
                     asset->GetSize(), decoded, resolver.GetExtension(path))) {
    PH_LOG_WARN("PhUsdReader: '{}' names '{}', which cannot be read as an "
                "image",
                _filepath, path);
    return nullptr;
  }

  const auto isBytes = [](PhPixelFormat format) {
    return format == PhPixelFormat::R8 || format == PhPixelFormat::RGB8 ||
           format == PhPixelFormat::RGBA8;
  };
  auto image = std::make_shared<Image>();
  image->width = decoded.width();
  image->height = decoded.height();
  if (isBytes(decoded.format())) {
    image->channels = decoded.channels();
    image->pixels = PhByteArray(decoded.data(), decoded.totalBytes());
    // One and the same, whichever it is wanted as.
    _images[(data ? "color:" : "data:") + path] = image;
  } else if (data && decoded.format() == PhPixelFormat::RGBA16F) {
    // Numbers as they are, not the picture of a light.
    image->fromLight = true;
    image->channels = 4;
    const size_t count = size_t(image->width) * image->height * 4;
    std::vector<uint8_t> pixels(count);
    for (size_t i = 0; i < count; ++i) {
      GfHalf half;
      std::memcpy(&half, decoded.data() + i * sizeof(half), sizeof(half));
      pixels[i] = static_cast<uint8_t>(
          std::lround(std::clamp(float(half), 0.0f, 1.0f) * 255.0f));
    }
    image->pixels = PhByteArray(pixels.data(), pixels.size());
  } else {
    const auto picture = PhImageOps::convert(decoded, PhPixelFormat::RGBA8);
    if (!picture)
      return nullptr;
    image->fromLight = true;
    image->channels = 4;
    image->pixels = PhByteArray(picture->data(), picture->totalBytes());
  }
  kept = std::move(image);
  return kept;
}

// Component `at` of what the texture puts out, as a colour map or as numbers.
// `scale` is what the material multiplies by instead of the pixels.
PhUsdMaterials::Channel PhUsdMaterials::channelOf(const Texture &texture,
                                                  int at, bool color,
                                                  float scale) {
  Channel channel;
  const auto image = imageAt(texture.path, !color);
  if (!image)
    return Channel::of(255);
  const float gain = texture.scale[at] / scale;
  const float bias = texture.bias[at];
  const int from = texture.from[at];

  const bool alpha = from == 3;
  if (alpha && image->channels < 4)
    return Channel::of(static_cast<uint8_t>(
        std::lround(std::clamp(gain + bias, 0.0f, 1.0f) * 255.0f)));
  const bool encoded =
      !alpha && (image->fromLight               ? color
                 : texture.colorSpace == "auto" ? image->channels >= 3
                                                : texture.colorSpace == "sRGB");
  const bool encodes = color && !alpha;
  for (int i = 0; i < 256; ++i) {
    float value = i / 255.0f;
    if (encoded != encodes || gain != 1.0f || bias != 0.0f) {
      if (encoded)
        value = std::pow(value, Gamma);
      value = std::clamp(value * gain + bias, 0.0f, 1.0f);
      if (encodes)
        value = std::pow(value, 1.0f / Gamma);
    }
    channel.table[i] = static_cast<uint8_t>(std::lround(value * 255.0f));
  }
  channel.component = image->channels >= 3 ? from : 0;
  channel.image = image;
  return channel;
}

namespace {

// What of a texture's scale the material can carry itself: all of it, unless
// something is added after.
std::array<float, 3> factorOf(const PhUsdTexture &texture) {
  std::array<float, 3> factor{1.0f, 1.0f, 1.0f};
  for (int i = 0; i < 3; ++i)
    if (texture.bias[i] == 0.0f && texture.scale[i] > 0.0f)
      factor[i] = texture.scale[i];
  return factor;
}

} // namespace

int PhUsdMaterials::baseColorMap(const Input &color, const Input &opacity,
                                 bool usesAlpha, const std::string &key,
                                 PhColor &factor) {
  if (!color.texture && !opacity.texture)
    return -1;
  std::vector<Channel> channels(3, Channel::of(255));
  std::shared_ptr<const Image> image;
  if (color.texture) {
    const auto carried = factorOf(*color.texture);
    factor = PhColor(carried[0], carried[1], carried[2], 1.0f);
    for (int i = 0; i < 3; ++i)
      channels[i] = channelOf(*color.texture, i, true, carried[i]);
    image = imageAt(color.texture->path, false);
  }
  if (opacity.texture)
    channels.push_back(channelOf(*opacity.texture, 0, false));

  // The file itself where it holds just that. An alpha nobody asked for is no
  // harm to what is drawn solid.
  const auto isComponent = [&](int i) {
    return channels[i].isPlain() && channels[i].component == i;
  };
  const bool colorAsIs = image && image->channels >= 3 && isComponent(0) &&
                         isComponent(1) && isComponent(2);
  const bool alphaAsIs =
      opacity.texture
          ? opacity.texture->path == color.texture.value_or(Texture{}).path &&
                channels[3].isPlain() && channels[3].component == 3
          : !usesAlpha || (image && image->channels == 3);
  if (colorAsIs && alphaAsIs)
    return addFile(*color.texture, *image);
  return addMade(color.texture ? *color.texture : *opacity.texture, channels,
                 key);
}

int PhUsdMaterials::emissionMap(const Input &color, const std::string &key,
                                PhColor &factor) {
  if (!color.texture)
    return -1;
  return baseColorMap(color, {}, false, key, factor);
}

int PhUsdMaterials::metalnessRoughnessMap(const Input &metalness,
                                          const Input &roughness,
                                          const std::string &key) {
  if (!metalness.texture && !roughness.texture)
    return -1;
  std::vector<Channel> channels(3, Channel::of(255));
  if (roughness.texture)
    channels[1] = channelOf(*roughness.texture, 0, false);
  if (metalness.texture)
    channels[2] = channelOf(*metalness.texture, 0, false);

  const Texture &first =
      roughness.texture ? *roughness.texture : *metalness.texture;
  const auto image = imageAt(first.path, true);
  // The other channel is multiplied by its number, which a zero survives.
  const bool roughAsIs =
      roughness.texture ? channels[1].isPlain() && channels[1].component == 1
                        : roughness.number(0.5f) == 0.0f;
  const bool metalAsIs = metalness.texture
                             ? metalness.texture->path == first.path &&
                                   channels[2].isPlain() &&
                                   channels[2].component == 2
                             : metalness.number(0.0f) == 0.0f;
  if (image && image->channels >= 3 && roughAsIs && metalAsIs)
    return addFile(first, *image);
  return addMade(first, channels, key);
}

int PhUsdMaterials::normalMap(const Input &normal, const std::string &key) {
  if (!normal.texture)
    return -1;
  Texture texture = *normal.texture;
  const auto image = imageAt(texture.path, true);
  if (!image || image->channels < 3 || texture.from[0] == texture.from[1])
    return -1;
  // Always numbers, and the shader takes [0, 1] for [-1, 1] itself: left is
  // what the file does beyond that, a green turned over most likely. One that
  // says nothing means the same.
  texture.colorSpace = "raw";
  if (!texture.isPlain())
    for (int i = 0; i < 3; ++i) {
      texture.scale[i] *= 0.5f;
      texture.bias[i] = (texture.bias[i] + 1.0f) * 0.5f;
    }
  std::vector<Channel> channels;
  for (int i = 0; i < 3; ++i)
    channels.push_back(channelOf(texture, i, false));
  if (channels[0].isPlain() && channels[1].isPlain() && channels[2].isPlain())
    return addFile(texture, *image);
  return addMade(texture, channels, key);
}

int PhUsdMaterials::numberMap(const Input &number, int channel,
                              const std::string &key) {
  if (!number.texture)
    return -1;
  const auto image = imageAt(number.texture->path, true);
  const Channel from = channelOf(*number.texture, 0, false);
  if (image && from.isPlain() && from.component == channel)
    return addFile(*number.texture, *image);
  std::vector<Channel> channels(3, from);
  if (channel == 3)
    channels.push_back(from);
  return addMade(*number.texture, channels, key);
}

int PhUsdMaterials::fuzzColorMap(const Input &color, const Input &weight,
                                 const std::string &key, PhColor &factor) {
  if (!weight.texture)
    return color.texture ? baseColorMap(color, {}, false, key, factor) : -1;
  // How much there is of it is in the colour, encoded as that is: so it is
  // still their product.
  std::vector<Channel> channels{channelOf(*weight.texture, 0, false)};
  for (uint8_t &value : channels[0].table)
    value = static_cast<uint8_t>(
        std::lround(std::pow(value / 255.0f, 1.0f / Gamma) * 255.0f));
  if (color.texture) {
    const auto carried = factorOf(*color.texture);
    factor = PhColor(carried[0], carried[1], carried[2], 1.0f);
    for (int i = 0; i < 3; ++i)
      channels.push_back(channelOf(*color.texture, i, true, carried[i]));
  }
  int width = 1;
  int height = 1;
  const auto from = pixelsOf(channels, width, height);
  std::vector<uint8_t> pixels(size_t(width) * height * 3);
  for (size_t i = 0; i < pixels.size(); ++i) {
    const uint8_t *one = from.data() + i / 3 * channels.size();
    const int tint = color.texture ? one[1 + i % 3] : 255;
    pixels[i] = static_cast<uint8_t>((one[0] * tint + 127) / 255);
  }
  return addPixels(color.texture ? *color.texture : *weight.texture, pixels,
                   width, height, key);
}

namespace {

// Roughness and anisotropy as OpenPBR has them, of a surface that says them so.
std::array<float, 2> stretched(PhUsdShaded::Stretch stretch, float roughness,
                               float much) {
  if (stretch == PhUsdShaded::Stretch::OpenPbr || much <= 0.0f)
    return {roughness, std::max(much, 0.0f)};
  Ph3dDecodeMaterial made;
  // As smooth as the engine lets any be.
  const float rough = std::max(roughness * roughness, 0.0009f);
  if (stretch == PhUsdShaded::Stretch::Gltf) {
    made.setRoughnessEachWay(
        std::lerp(rough, 1.0f, std::min(much * much, 1.0f)), rough);
  } else {
    const float aspect = std::sqrt(1.0f - std::min(much, 0.98f));
    made.setRoughnessEachWay(std::min(rough / aspect, 1.0f), rough * aspect);
  }
  return {made.specularRoughness, made.specularRoughnessAnisotropy};
}

} // namespace

void PhUsdMaterials::setStretch(const PhUsdShaded &shaded,
                                Ph3dDecodeMaterial &made) {
  enum { Rough, Metal, Much, Turn, Count };
  const Input *const inputs[Count] = {&shaded.roughness, &shaded.metalness,
                                      &shaded.anisotropy, &shaded.turn};
  const auto isDrawn = [&](int i) { return inputs[i]->texture.has_value(); };
  const std::array<float, Count> numbers{
      shaded.roughness.number(0.5f), shaded.metalness.number(0.0f),
      shaded.anisotropy.number(0.0f), shaded.turn.number(0.0f)};
  if (!isDrawn(Much) && numbers[Much] <= 0.0f)
    return;
  if (shaded.tangent.texture) {
    made.geometryTangentRotation = numbers[Turn] * shaded.turned;
    // The engine's own map says it so, in [0, 1], and how much in blue.
    Texture way = *shaded.tangent.texture;
    way.colorSpace = "raw";
    for (int i = 0; i < 3; ++i) {
      way.scale[i] *= 0.5f;
      way.bias[i] = (way.bias[i] + 1.0f) * 0.5f;
    }
    float much = numbers[Much];
    std::vector<Channel> channels{channelOf(way, 0, false),
                                  channelOf(way, 1, false), Channel::of(255)};
    if (isDrawn(Much)) {
      much = std::min(factorOf(*inputs[Much]->texture)[0], 1.0f);
      channels[2] = channelOf(*inputs[Much]->texture, 0, false, much);
    }
    made.specularRoughnessAnisotropy = much;
    const auto image = imageAt(way.path, true);
    bool isAsItIs = image && image->channels >= 3;
    for (int i = 0; i < 3; ++i)
      isAsItIs = isAsItIs && channels[i].isPlain() &&
                 channels[i].component == i && channels[i].image == image;
    made.specularRoughnessAnisotropyMap =
        isAsItIs ? addFile(way, *image)
                 : addMade(way, channels, made.key + ".anisotropy");
    return;
  }
  made.geometryTangentRotation =
      isDrawn(Turn) ? 0.0f : numbers[Turn] * shaded.turned;
  // With OpenPBR's the one does not go by the other.
  const bool isBoth = shaded.stretch != PhUsdShaded::Stretch::OpenPbr &&
                      (isDrawn(Rough) || isDrawn(Much));
  if (!isBoth) {
    const auto [roughness, anisotropy] =
        stretched(shaded.stretch, numbers[Rough], numbers[Much]);
    made.specularRoughness = roughness;
    made.specularRoughnessAnisotropy = anisotropy;
    if (!isDrawn(Much) && !isDrawn(Turn))
      return;
  }

  // Lying differently, what is at a pixel of the one is at any of the other's:
  // each then goes by the other as a whole.
  const int first = isDrawn(Rough) ? Rough : isDrawn(Metal) ? Metal : Much;
  const int second = isDrawn(Much) ? Much : isDrawn(Turn) ? Turn : Rough;
  const Texture &rough =
      isDrawn(first) ? *inputs[first]->texture : *inputs[Turn]->texture;
  const Texture &way = *inputs[second]->texture;
  const bool isTogether = rough.uv.isAs(way.uv);
  const auto make = [&](bool isWay) {
    std::array<float, Count> value = numbers;
    std::vector<Channel> channels;
    std::vector<int> which;
    for (int i = 0; i < Count; ++i) {
      if (!isDrawn(i))
        continue;
      const Channel channel = channelOf(*inputs[i]->texture, 0, false);
      if (isTogether || isWay == (i >= Much)) {
        channels.push_back(channel);
        which.push_back(i);
        continue;
      }
      int width = 1;
      int height = 1;
      double sum = 0.0;
      const auto all = pixelsOf({channel}, width, height);
      for (const uint8_t one : all)
        sum += one;
      value[i] = static_cast<float>(sum / all.size() / 255.0);
    }
    int width = 1;
    int height = 1;
    const auto from = pixelsOf(channels, width, height);
    std::vector<uint8_t> pixels(size_t(width) * height * 3);
    const auto byte = [](float number) {
      return static_cast<uint8_t>(
          std::lround(std::clamp(number, 0.0f, 1.0f) * 255.0f));
    };
    for (size_t i = 0; i < pixels.size(); i += 3) {
      for (size_t c = 0; c < which.size(); ++c)
        value[which[c]] = from[i / 3 * which.size() + c] / 255.0f;
      const auto [roughness, anisotropy] =
          stretched(shaded.stretch, value[Rough], value[Much]);
      const float angle =
          value[Turn] * shaded.turned * std::numbers::pi_v<float> / 180.0f;
      const std::array<float, 3> shown =
          isWay ? std::array{0.5f + (isDrawn(Turn) ? 0.5f * std::cos(angle)
                                                   : 0.5f),
                             0.5f + (isDrawn(Turn) ? 0.5f * std::sin(angle)
                                                   : 0.0f),
                             anisotropy}
                : std::array{1.0f, roughness,
                             isDrawn(Metal) ? value[Metal] : 1.0f};
      std::ranges::transform(shown, pixels.begin() + i, byte);
    }
    return addPixels(isWay ? way : rough, pixels, width, height,
                     made.key +
                         (isWay ? ".anisotropy" : ".metalnessRoughness"));
  };
  made.specularRoughnessAnisotropy = 1.0f;
  made.specularRoughnessAnisotropyMap = make(true);
  if (isBoth) {
    made.specularRoughness = 1.0f;
    made.metalnessRoughnessMap = make(false);
  }
}

void PhUsdMaterials::setCoatStretch(const PhUsdShaded &shaded,
                                    Ph3dDecodeMaterial &made) {
  if (shaded.coatAnisotropy <= 0.0f)
    return;
  // How rough a picture says it is goes by what it is at most.
  const auto [roughness, anisotropy] =
      stretched(shaded.stretch, made.coatRoughness, shaded.coatAnisotropy);
  made.coatRoughness = roughness;
  made.coatRoughnessAnisotropy = anisotropy;
  made.geometryCoatTangentRotation = shaded.coatTurn * shaded.turned;
}

int PhUsdMaterials::addFile(const Texture &texture, const Image &image) {
  const auto which = std::tuple(&image, texture.wrapU, texture.wrapV);
  if (const auto found = _files.find(which); found != _files.end())
    return found->second;
  Ph3dDecodeTexture made;
  made.data = image.pixels;
  made.width = image.width;
  made.height = image.height;
  made.channels = image.channels;
  const std::string key = fileKey(texture.path);
  made.name = PhFilePath::toUtf8(PhFilePath::fromUtf8(key).stem());
  return _files[which] = add(std::move(made), texture, key);
}

std::vector<uint8_t>
PhUsdMaterials::pixelsOf(const std::vector<Channel> &channels, int &width,
                         int &height) {
  width = 1;
  height = 1;
  for (const Channel &channel : channels)
    if (channel.image) {
      width = std::max(width, channel.image->width);
      height = std::max(height, channel.image->height);
    }
  const size_t count = size_t(width) * height;
  std::vector<uint8_t> pixels(count * channels.size());
  for (size_t c = 0; c < channels.size(); ++c) {
    const Channel &channel = channels[c];
    const Image *image = channel.image.get();
    const uint8_t *from = image ? image->pixels.data() : nullptr;
    std::shared_ptr<PhImage> resized;
    if (image && (image->width != width || image->height != height)) {
      const PhPixelFormat format = image->channels == 1 ? PhPixelFormat::R8
                                   : image->channels == 3
                                       ? PhPixelFormat::RGB8
                                       : PhPixelFormat::RGBA8;
      resized = PhImageOps::resize(PhImage(PhByteArray(image->pixels),
                                           image->width, image->height, format),
                                   width, height);
      from = resized ? resized->data() : nullptr;
    }
    for (size_t i = 0; i < count; ++i)
      pixels[i * channels.size() + c] =
          channel.table[from ? from[i * image->channels + channel.component]
                             : 255];
  }
  return pixels;
}

int PhUsdMaterials::addMade(const Texture &like,
                            const std::vector<Channel> &channels,
                            const std::string &key) {
  int width = 1;
  int height = 1;
  const auto pixels = pixelsOf(channels, width, height);
  return addPixels(like, pixels, width, height, key);
}

int PhUsdMaterials::addPixels(const Texture &like,
                              const std::vector<uint8_t> &pixels, int width,
                              int height, const std::string &key) {
  Ph3dDecodeTexture made;
  made.data = PhByteArray(pixels.data(), pixels.size());
  made.width = width;
  made.height = height;
  made.channels = static_cast<int>(pixels.size() / (size_t(width) * height));
  const size_t slash = key.rfind('/');
  made.name = slash == std::string::npos ? key : key.substr(slash + 1);
  return add(std::move(made), like, key);
}

int PhUsdMaterials::add(Ph3dDecodeTexture texture, const Texture &like,
                        const std::string &key) {
  texture.wrapU = like.wrapU;
  texture.wrapV = like.wrapV;
  texture.key = key;
  for (int n = 2; !_keys.insert(texture.key).second; ++n)
    texture.key = key + " " + std::to_string(n);
  _out.textures.push_back(std::move(texture));
  return static_cast<int>(_out.textures.size()) - 1;
}

std::string PhUsdMaterials::fileKey(const std::string &path) {
  // Without its folder: a package has folders of its own making, numbered as
  // its files were come upon.
  const std::string file = ArIsPackageRelativePath(path)
                               ? ArSplitPackageRelativePathInner(path).second
                               : path;
  std::string key = PhFilePath::toUtf8(PhFilePath::fromUtf8(file).filename());
  std::ranges::replace(key, '#', '_');
  std::ranges::replace(key, ':', '_');
  return key;
}
