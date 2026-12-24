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
#include <optional>
#include <utility>

#include <pxr/base/gf/half.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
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
#include <pxr/usd/usdShade/utils.h>

using namespace pxr;

// 8 bits a channel: grey, RGB or RGBA.
struct PhUsdMaterials::Image {
  int width = 0;
  int height = 0;
  int channels = 0;
  PhByteArray pixels;
  bool fromLight = false; // it was floats
};

// One output of a UsdUVTexture.
struct PhUsdMaterials::Texture {
  std::string path; // resolved; empty when there is none to read
  std::string output = "rgb";
  GfVec4f scale{1.0f};
  GfVec4f bias{0.0f};
  std::optional<GfVec4f> fallback;
  std::string colorSpace = "auto";
  PhTextureWrap wrapU = PhTextureWrap::Repeat;
  PhTextureWrap wrapV = PhTextureWrap::Repeat;
  TfToken uvSet{"st"};
  Eigen::Affine2f uv = Eigen::Affine2f::Identity();

  bool isPlain() const {
    return scale == GfVec4f(1.0f) && bias == GfVec4f(0.0f);
  }
};

// What feeds an input of a shader: one of these, or nothing.
struct PhUsdMaterials::Input {
  std::optional<GfVec4f> value;
  std::optional<Texture> texture;
  TfToken primvar;

  float number(float fallback) const { return value ? (*value)[0] : fallback; }
  PhColor color(const PhColor &fallback) const {
    return value ? PhColor((*value)[0], (*value)[1], (*value)[2], 1.0f)
                 : fallback;
  }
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

std::optional<GfVec4f> numbersOf(const VtValue &value) {
  if (value.CanCast<float>())
    return GfVec4f(VtValue(value).Cast<float>().Get<float>());
  if (value.CanCast<GfVec4f>())
    return VtValue(value).Cast<GfVec4f>().Get<GfVec4f>();
  if (value.CanCast<GfVec3f>()) {
    const GfVec3f v = VtValue(value).Cast<GfVec3f>().Get<GfVec3f>();
    return GfVec4f(v[0], v[1], v[2], 1.0f);
  }
  if (value.CanCast<GfVec2f>()) {
    const GfVec2f v = VtValue(value).Cast<GfVec2f>().Get<GfVec2f>();
    return GfVec4f(v[0], v[1], 0.0f, 1.0f);
  }
  return std::nullopt;
}

// A name, whether the file has it as a token or as a string.
std::string textOf(const VtValue &value) {
  if (value.IsHolding<TfToken>())
    return value.UncheckedGet<TfToken>().GetString();
  if (value.IsHolding<std::string>())
    return value.UncheckedGet<std::string>();
  return {};
}

// The attribute an input takes its value from, through whatever interfaces and
// node graphs are between; an output when that is another shader's.
UsdAttribute sourceOf(const UsdShadeShader &shader, const char *name) {
  const UsdShadeInput input = shader.GetInput(TfToken(name));
  if (!input)
    return {};
  const auto sources = input.GetValueProducingAttributes();
  return sources.empty() ? UsdAttribute() : sources[0];
}

VtValue constantOf(const UsdShadeShader &shader, const char *name,
                   UsdTimeCode time) {
  VtValue value;
  if (const UsdAttribute source = sourceOf(shader, name);
      source &&
      UsdShadeUtils::GetType(source.GetName()) == UsdShadeAttributeType::Input)
    source.Get(&value, time);
  return value;
}

UsdShadeShader shaderFeeding(const UsdShadeShader &shader, const char *name,
                             TfToken *id) {
  const UsdAttribute source = sourceOf(shader, name);
  if (!source ||
      UsdShadeUtils::GetType(source.GetName()) != UsdShadeAttributeType::Output)
    return UsdShadeShader();
  const UsdShadeShader feeding(source.GetPrim());
  if (feeding)
    feeding.GetShaderId(id);
  return feeding;
}

PhTextureWrap wrapOf(const std::string &name) {
  if (name == "clamp" || name == "black")
    return PhTextureWrap::ClampToEdge;
  if (name == "mirror")
    return PhTextureWrap::MirroredRepeat;
  return PhTextureWrap::Repeat;
}

// Which primvar a texture is laid out by, and how that is moved.
void readUv(UsdShadeShader shader, const char *input, UsdTimeCode time,
            TfToken &set, Eigen::Affine2f &transform) {
  // Longer chains than this are loops.
  for (int depth = 0; depth < 8; ++depth) {
    TfToken id;
    shader = shaderFeeding(shader, input, &id);
    if (!shader)
      return;
    if (id != "UsdTransform2d") {
      if (const std::string name = textOf(constantOf(shader, "varname", time));
          !name.empty())
        set = TfToken(name);
      return;
    }
    const auto numbers = [&](const char *name, GfVec4f fallback) {
      return numbersOf(constantOf(shader, name, time)).value_or(fallback);
    };
    const GfVec4f scale = numbers("scale", GfVec4f(1.0f));
    const GfVec4f offset = numbers("translation", GfVec4f(0.0f));
    const float angle = numbers("rotation", GfVec4f(0.0f))[0];
    Eigen::Affine2f step = Eigen::Affine2f::Identity();
    step.translate(Eigen::Vector2f(offset[0], offset[1]));
    step.rotate(angle * std::numbers::pi_v<float> / 180.0f);
    step.scale(Eigen::Vector2f(scale[0], scale[1]));
    transform = transform * step;
    input = "in";
  }
}

} // namespace

std::string phUsdKey(const SdfPath &path) {
  return path.GetString().substr(path.IsAbsolutePath() ? 1 : 0);
}

PhUsdMaterials::PhUsdMaterials(std::string filepath, UsdTimeCode time,
                               Ph3dDecodeResult &out)
    : _filepath(std::move(filepath)), _time(time), _out(out) {}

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

PhUsdSurface PhUsdMaterials::read(const UsdShadeMaterial &material) {
  Ph3dDecodeMaterial made;
  made.name = material.GetPrim().GetName().GetString();
  made.key = phUsdKey(material.GetPath());
  PhUsdSurface surface;

  const UsdShadeShader shader = material.ComputeSurfaceSource();
  TfToken id;
  if (shader)
    shader.GetShaderId(&id);
  if (id != "UsdPreviewSurface") {
    PH_LOG_WARN("PhUsdReader: '{}' in '{}' has no UsdPreviewSurface{}, so it "
                "is plain",
                material.GetPath().GetString(), _filepath,
                id.IsEmpty() ? std::string() : " but a " + id.GetString());
    surface.colorSet = TfToken("displayColor");
    surface.material = static_cast<int>(_out.materials.size());
    _out.materials.push_back(std::move(made));
    return surface;
  }

  const Input color = inputOf(shader, "diffuseColor");
  const Input opacity = inputOf(shader, "opacity");
  const Input metalness = inputOf(shader, "metallic");
  const Input roughness = inputOf(shader, "roughness");
  const Input normal = inputOf(shader, "normal");
  const Input occlusion = inputOf(shader, "occlusion");
  const Input emission = inputOf(shader, "emissiveColor");

  // Laid out one way: a vertex has one set of coordinates.
  for (const Input *input : {&color, &normal, &roughness, &metalness, &opacity,
                             &occlusion, &emission}) {
    if (!input->texture)
      continue;
    const Texture &texture = *input->texture;
    if (surface.uvSet.IsEmpty()) {
      surface.uvSet = texture.uvSet;
      surface.uv = texture.uv;
    } else if (surface.uvSet != texture.uvSet ||
               !surface.uv.isApprox(texture.uv, 1e-5f)) {
      PH_LOG_WARN("PhUsdReader: the textures of '{}' in '{}' are laid out "
                  "differently; all are laid out as the first",
                  material.GetPath().GetString(), _filepath);
      break;
    }
  }

  made.baseColor = color.color({0.18f, 0.18f, 0.18f, 1.0f});
  if (!color.primvar.IsEmpty()) {
    surface.colorSet = color.primvar;
    made.baseColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  }
  const float alpha = std::clamp(opacity.number(1.0f), 0.0f, 1.0f);
  const float threshold = inputOf(shader, "opacityThreshold").number(0.0f);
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
  made.metalnessRoughnessMap = metalnessRoughnessMap(
      metalness, roughness, made.key + ".metalnessRoughness");
  if (made.metalnessRoughnessMap >= 0) {
    if (metalness.texture)
      made.baseMetalness = 1.0f;
    if (roughness.texture)
      made.specularRoughness = 1.0f;
  }

  made.specularIor = inputOf(shader, "ior").number(1.5f);
  if (inputOf(shader, "useSpecularWorkflow").number(0.0f) != 0.0f) {
    // It says what is reflected head on, where the engine derives that from
    // the index of refraction: 4% at 1.5. Far above it, it is a metal.
    const PhColor head =
        inputOf(shader, "specularColor").color({0.0f, 0.0f, 0.0f, 1.0f});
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
  made.coatWeight = inputOf(shader, "clearcoat").number(0.0f);
  made.coatRoughness = inputOf(shader, "clearcoatRoughness").number(0.01f);

  made.emissionColor = emission.color({0.0f, 0.0f, 0.0f, 1.0f});
  made.emissionColorMap =
      emissionMap(emission, made.key + ".emission", made.emissionColor);
  made.emissionLuminance = made.emissionColor.r > 0.0f ||
                                   made.emissionColor.g > 0.0f ||
                                   made.emissionColor.b > 0.0f
                               ? 1.0f
                               : 0.0f;
  made.normalMap = normalMap(normal, made.key + ".normal");
  made.geometryOcclusion = occlusion.number(1.0f);
  made.geometryOcclusionMap = occlusionMap(occlusion, made.key + ".occlusion");

  surface.material = static_cast<int>(_out.materials.size());
  _out.materials.push_back(std::move(made));
  return surface;
}

PhUsdMaterials::Input PhUsdMaterials::inputOf(const UsdShadeShader &shader,
                                              const char *name) {
  Input input;
  TfToken id;
  const UsdShadeShader feeding = shaderFeeding(shader, name, &id);
  if (!feeding) {
    input.value = numbersOf(constantOf(shader, name, _time));
    return input;
  }
  if (id == "UsdUVTexture") {
    Texture texture = textureOf(feeding, sourceOf(shader, name).GetBaseName());
    if (!texture.path.empty())
      input.texture = std::move(texture);
    else
      input.value = texture.fallback;
  } else if (id.GetString().starts_with("UsdPrimvarReader")) {
    input.primvar = TfToken(textOf(constantOf(feeding, "varname", _time)));
    input.value = numbersOf(constantOf(feeding, "fallback", _time));
  } else {
    PH_LOG_WARN("PhUsdReader: '{}' in '{}' is a {}, which is not read",
                feeding.GetPath().GetString(), _filepath, id.GetString());
  }
  return input;
}

PhUsdMaterials::Texture PhUsdMaterials::textureOf(const UsdShadeShader &shader,
                                                  const TfToken &output) {
  Texture texture;
  texture.output = output.GetString();
  texture.scale =
      numbersOf(constantOf(shader, "scale", _time)).value_or(GfVec4f(1.0f));
  texture.bias =
      numbersOf(constantOf(shader, "bias", _time)).value_or(GfVec4f(0.0f));
  texture.fallback = numbersOf(constantOf(shader, "fallback", _time));
  if (const std::string space =
          textOf(constantOf(shader, "sourceColorSpace", _time));
      !space.empty())
    texture.colorSpace = space;
  texture.wrapU = wrapOf(textOf(constantOf(shader, "wrapS", _time)));
  texture.wrapV = wrapOf(textOf(constantOf(shader, "wrapT", _time)));
  readUv(shader, "st", _time, texture.uvSet, texture.uv);

  const VtValue file = constantOf(shader, "file", _time);
  if (!file.IsHolding<SdfAssetPath>())
    return texture;
  const SdfAssetPath &asset = file.UncheckedGet<SdfAssetPath>();
  texture.path = asset.GetResolvedPath();
  if (UsdShadeUdimUtils::IsUdimIdentifier(asset.GetAssetPath())) {
    // One picture per unit square, of which the engine has the first.
    texture.path.clear();
    const auto stack = sourceOf(shader, "file").GetPropertyStack(_time);
    const auto tiles = UsdShadeUdimUtils::ResolveUdimTilePaths(
        asset.GetAssetPath(),
        stack.empty() ? SdfLayerHandle() : stack[0]->GetLayer());
    if (!tiles.empty()) {
      texture.path = tiles[0].first;
      if (tiles.size() > 1)
        PH_LOG_WARN("PhUsdReader: '{}' in '{}' is {} tiles (UDIM), of which "
                    "only the first is read",
                    asset.GetAssetPath(), _filepath, tiles.size());
    }
  }
  if (texture.path.empty()) {
    if (!asset.GetAssetPath().empty())
      PH_LOG_WARN("PhUsdReader: '{}' names '{}', which is not there", _filepath,
                  asset.GetAssetPath());
  } else if (!imageAt(texture.path, false)) {
    texture.path.clear();
  }
  return texture;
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
  static const std::string kNames = "rgba";
  if (texture.output.size() == 1)
    at = std::max(0, static_cast<int>(kNames.find(texture.output[0])));
  Channel channel;
  const auto image = imageAt(texture.path, !color);
  if (!image)
    return Channel::of(255);
  const float gain = texture.scale[at] / scale;
  const float bias = texture.bias[at];

  const bool alpha = at == 3;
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
  channel.component = image->channels >= 3 ? at : 0;
  channel.image = image;
  return channel;
}

namespace {

// What of a texture's scale the material can carry itself: all of it, unless
// something is added after.
template <typename Texture> std::array<float, 3> factorOf(const Texture &t) {
  std::array<float, 3> factor{1.0f, 1.0f, 1.0f};
  for (int i = 0; i < 3; ++i) {
    int at = i;
    if (t.output.size() == 1)
      at = t.output == "g" ? 1 : t.output == "b" ? 2 : t.output == "a" ? 3 : 0;
    if (t.bias[at] == 0.0f && t.scale[at] > 0.0f)
      factor[i] = t.scale[at];
  }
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
  if (!image || image->channels < 3 || texture.output != "rgb")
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

int PhUsdMaterials::occlusionMap(const Input &occlusion,
                                 const std::string &key) {
  if (!occlusion.texture)
    return -1;
  const auto image = imageAt(occlusion.texture->path, true);
  const Channel channel = channelOf(*occlusion.texture, 0, false);
  if (image && channel.isPlain() && channel.component == 0)
    return addFile(*occlusion.texture, *image);
  return addMade(*occlusion.texture, {channel, channel, channel}, key);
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

int PhUsdMaterials::addMade(const Texture &like,
                            const std::vector<Channel> &channels,
                            const std::string &key) {
  int width = 1;
  int height = 1;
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
  Ph3dDecodeTexture made;
  made.data = PhByteArray(pixels.data(), pixels.size());
  made.width = width;
  made.height = height;
  made.channels = static_cast<int>(channels.size());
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
