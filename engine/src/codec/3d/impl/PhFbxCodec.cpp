#include "codec/3d/impl/PhFbxCodec.hpp"

#include "codec/3d/impl/PhTexturePixels.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <numbers>
#include <set>
#include <string>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <ufbx.h>

namespace {

std::string fallbackMeshName(const std::string &filepath) {
  auto name = PhFilePath::toUtf8(PhFilePath::fromUtf8(filepath).stem());
  return name.empty() ? filepath : name;
}

std::string toString(ufbx_string value) {
  if (!value.data || value.length == 0) {
    return {};
  }
  return std::string(value.data, value.length);
}

std::string fallbackTextureName(ufbx_string filename) {
  auto filenameText = toString(filename);
  auto name = PhFilePath::toUtf8(PhFilePath::fromUtf8(filenameText).stem());
  return name.empty() ? filenameText : name;
}

std::string sourceMeshName(const ufbx_node &node, const ufbx_mesh &mesh,
                           const std::string &filepath) {
  auto name = toString(node.name);
  if (!name.empty()) {
    return name;
  }

  name = toString(mesh.name);
  return name.empty() ? fallbackMeshName(filepath) : name;
}

std::string sourceTextureName(const ufbx_texture &texture) {
  auto name = toString(texture.name);
  if (!name.empty()) {
    return name;
  }
  return fallbackTextureName(texture.filename);
}

// What follows the last separator, of either kind: a model may have been
// written on another system than this one.
std::string lastName(const std::string &path) {
  return path.substr(path.find_last_of("/\\") + 1);
}

// The file of a texture that is not inside the model. First where it lies as
// seen from the model, which holds wherever the two are taken together, then
// where it lay on the computer that wrote the model. Last by its name alone in
// the folder of the model, where people often put all they have of one.
std::filesystem::path textureFile(const ufbx_texture &texture) {
  const std::string seen = toString(texture.filename);
  const std::string full = toString(texture.absolute_filename);
  const auto folder = PhFilePath::fromUtf8(
      toString(texture.element.scene->metadata.relative_root));
  for (const auto &path :
       {PhFilePath::fromUtf8(seen), PhFilePath::fromUtf8(full),
        folder / PhFilePath::fromUtf8(lastName(seen)),
        folder / PhFilePath::fromUtf8(lastName(full))}) {
    std::error_code error;
    if (std::filesystem::is_regular_file(path, error) &&
        std::filesystem::file_size(path, error) > 0 && !error)
      return path;
  }
  return {};
}

std::vector<uint8_t> readTextureFile(const ufbx_texture &texture) {
  std::ifstream file(textureFile(texture), std::ios::binary);
  return {std::istreambuf_iterator<char>(file),
          std::istreambuf_iterator<char>()};
}

// Decode a texture into the result's shared table, once per source texture.
int takeTexture(const ufbx_material_map &map, Ph3dDecodeResult &out,
                std::unordered_map<const ufbx_texture *, int> &seen) {
  const ufbx_texture *texture = map.texture;
  if (!texture || !map.texture_enabled)
    return -1;
  if (auto it = seen.find(texture); it != seen.end())
    return it->second;

  // Embedded content when the file carries the pixels, the referenced file
  // otherwise. FBX usually points at a texture on disk rather than embedding
  // it, so handling only the embedded case drops the common one.
  std::vector<uint8_t> fileBytes;
  const uint8_t *bytes =
      reinterpret_cast<const uint8_t *>(texture->content.data);
  size_t size = texture->content.size;
  if (size == 0) {
    fileBytes = readTextureFile(*texture);
    if (fileBytes.empty())
      return -1;
    bytes = fileBytes.data();
    size = fileBytes.size();
  }

  constexpr size_t headerBytes = 16;
  const auto headerSize = std::min(size, headerBytes);
  auto *codec = PhImageCodecs().findIf([&](const PhImageCodecInterface &c) {
    return c.canDecode(bytes, headerSize, nullptr);
  });
  if (!codec)
    return -1;

  PhImageDecodeResult decoded;
  if (!codec->decode(bytes, size, decoded))
    return -1;

  Ph3dDecodeTexture entry;
  entry.name = sourceTextureName(*texture);
  entry.width = decoded.width;
  entry.height = decoded.height;
  entry.channels = decoded.channels;
  entry.data = std::move(decoded.data);
  entry.wrapU = texture->wrap_u == UFBX_WRAP_CLAMP ? PhTextureWrap::ClampToEdge
                                                   : PhTextureWrap::Repeat;
  entry.wrapV = texture->wrap_v == UFBX_WRAP_CLAMP ? PhTextureWrap::ClampToEdge
                                                   : PhTextureWrap::Repeat;

  const int index = static_cast<int>(out.textures.size());
  out.textures.push_back(std::move(entry));
  seen.emplace(texture, index);
  return index;
}

// A picture of numbers whichever of red, green and blue is read.
void widenGrey(Ph3dDecodeTexture &texture) {
  if (texture.channels != 1)
    return;
  const size_t count = texture.data.size();
  PhByteArray wide;
  wide.resize(count * 3);
  for (size_t i = 0; i < count; ++i)
    std::fill_n(wide.data() + i * 3, 3, texture.data.data()[i]);
  texture.data = std::move(wide);
  texture.channels = 3;
}

bool isGrey(const Ph3dDecodeTexture &texture) {
  const uint8_t *data = texture.data.data();
  const size_t step = static_cast<size_t>(texture.channels);
  for (size_t i = 0; step >= 3 && i + step <= texture.data.size(); i += step)
    if (data[i] != data[i + 1] || data[i] != data[i + 2])
      return false;
  return true;
}

// Whether something is seen through it by its alpha.
bool hasHoles(const Ph3dDecodeTexture &texture) {
  const uint8_t *data = texture.data.data();
  const size_t step = static_cast<size_t>(texture.channels);
  for (size_t i = step; step % 2 == 0 && i <= texture.data.size(); i += step)
    if (data[i - 1] != 255)
      return true;
  return false;
}

// The textures that are made here of the file's own, by what of, which and how
// much: once for all the materials that have them.
using MadeTextures = std::map<std::tuple<std::string, int, int, float>, int>;

// One of `Channels`, each pixel what `pixel` makes of those of one or two
// textures. One that is not there (-1) is white.
template <size_t Channels, typename Pixel>
int makeTexture(Ph3dDecodeResult &out, MadeTextures &made,
                const std::string &what, int first, int second, float by,
                const Pixel &pixel) {
  const auto [found, isNew] = made.try_emplace({what, first, second, by}, -1);
  if (!isNew)
    return found->second;
  const auto of = [&](int index) {
    return index >= 0 ? &out.textures[index] : nullptr;
  };
  const Ph3dDecodeTexture *const from[] = {of(first), of(second)};
  const Ph3dDecodeTexture &like = from[0] ? *from[0] : *from[1];
  Ph3dDecodeTexture texture;
  texture.name = like.name + " " + what;
  texture.wrapU = like.wrapU;
  texture.wrapV = like.wrapV;
  texture.channels = Channels;
  for (const Ph3dDecodeTexture *one : from)
    if (one) {
      texture.width = std::max(texture.width, one->width);
      texture.height = std::max(texture.height, one->height);
    }
  const auto at = [&](const Ph3dDecodeTexture *one, int x, int y) {
    return one ? PhTexturePixels(*one).withAlpha(x, y, texture.width,
                                                 texture.height)
               : std::array{1.0f, 1.0f, 1.0f, 1.0f};
  };
  texture.data.resize(static_cast<size_t>(texture.width) * texture.height *
                      Channels);
  uint8_t *to = texture.data.data();
  for (int y = 0; y < texture.height; ++y)
    for (int x = 0; x < texture.width; ++x) {
      const std::array<float, Channels> value =
          pixel(at(from[0], x, y), at(from[1], x, y));
      for (const float channel : value)
        *to++ = static_cast<uint8_t>(
            std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f));
    }
  out.textures.push_back(std::move(texture));
  return found->second = static_cast<int>(out.textures.size()) - 1;
}

float mapReal(const ufbx_material_map &map, float fallback) {
  return map.has_value ? static_cast<float>(map.value_real) : fallback;
}

// 3ds Max may have how glossy something is instead of how rough.
float roughnessOf(const ufbx_material_map &roughness,
                  const ufbx_material_map &glossiness, float fallback) {
  return glossiness.has_value ? 1.0f - mapReal(glossiness, 0.0f)
                              : mapReal(roughness, fallback);
}

// The materials every FBX can have, which say what is seen through them in ways
// of their own.
bool isPlain(const ufbx_material &material) {
  return material.shader_type == UFBX_SHADER_UNKNOWN ||
         material.shader_type == UFBX_SHADER_FBX_LAMBERT ||
         material.shader_type == UFBX_SHADER_FBX_PHONG;
}

// A plain one's "Opacity" is worked out by who wrote it, where it is there.
// Without it, how much is seen through is a colour, as far as a factor says:
// 3ds Max has it white and none of it.
float opacityOf(const ufbx_material &material) {
  if (material.pbr.opacity.has_value || !isPlain(material))
    return mapReal(material.pbr.opacity, 1.0f);
  if (const ufbx_prop *own = ufbx_find_prop(&material.props, "Opacity"))
    return std::clamp(static_cast<float>(own->value_real), 0.0f, 1.0f);
  const ufbx_material_map &color = material.fbx.transparency_color;
  const ufbx_material_map &factor = material.fbx.transparency_factor;
  if (!color.has_value || !factor.has_value)
    return 1.0f;
  const ufbx_vec3 &through = color.value_vec3;
  const auto mean = static_cast<float>((through.x + through.y + through.z) / 3);
  return std::clamp(1.0f - mean * mapReal(factor, 1.0f), 0.0f, 1.0f);
}

const ufbx_material_map &opacityMapOf(const ufbx_material &material) {
  if (material.pbr.opacity.texture || !isPlain(material))
    return material.pbr.opacity;
  return material.fbx.transparency_color.texture
             ? material.fbx.transparency_color
             : material.fbx.transparency_factor;
}

// How a texture lies on what has it. FBX counts how often it is there, though
// ufbx's `uv_to_texture` has it the other way round: what three.js, Assimp and
// Blender's mapping (one of the kind "Texture", with 1 / Scaling) come to.
PhUvPlacement placementOf(const ufbx_scene &scene,
                          const ufbx_texture &texture) {
  // From a mesh's coordinates to the texture's, two rows and where 0 goes.
  double a = 1.0, b = 0.0, c = 0.0, d = 1.0, u = 0.0, v = 0.0;
  if (scene.metadata.file_format == UFBX_FILE_FORMAT_MTL ||
      scene.metadata.file_format == UFBX_FILE_FORMAT_OBJ) {
    if (const ufbx_prop *often = ufbx_find_prop(&texture.props, "s")) {
      a = often->value_vec3.x;
      d = often->flags & UFBX_PROP_FLAG_VALUE_REAL ? 1.0 : often->value_vec3.y;
    }
    const ufbx_vec3 from = ufbx_find_vec3(&texture.props, "o", {});
    u = from.x;
    v = from.y;
  } else if (scene.metadata.exporter == UFBX_EXPORTER_BLENDER_BINARY) {
    // Moved, turned, then scaled.
    const ufbx_vec3 often =
        ufbx_find_vec3(&texture.props, "Scaling", {1.0, 1.0, 1.0});
    const ufbx_vec3 moved = ufbx_find_vec3(&texture.props, "Translation", {});
    const double turn = ufbx_find_vec3(&texture.props, "Rotation", {}).z *
                        std::numbers::pi / 180.0;
    a = often.x * std::cos(turn);
    b = often.x * -std::sin(turn);
    c = often.y * std::sin(turn);
    d = often.y * std::cos(turn);
    u = 0.0 - (a * moved.x + b * moved.y);
    v = 0.0 - (c * moved.x + d * moved.y);
  } else {
    const ufbx_matrix &all = texture.texture_to_uv;
    a = all.m00;
    b = all.m01;
    c = all.m10;
    d = all.m11;
    u = all.m03;
    v = all.m13;
  }
  const double area = a * d - b * c;
  const double across = std::hypot(a, c);
  if (std::abs(area) < 1e-6 || std::abs(area) == INFINITY)
    return {};
  if (std::abs(a * b + c * d) > 1e-3 * across * std::hypot(b, d))
    PH_LOG_WARN("PhFbxCodec: '{}' lies askew, which is not shown",
                sourceTextureName(texture));
  // No more than a quarter turn: beyond it, both ways are mirrored instead.
  const double side = a < 0.0 ? -1.0 : 1.0;
  const double turn = std::atan2(side * c, side * a);
  PhUvPlacement placement;
  placement.scale = PhVector2f(static_cast<float>(side * across),
                               static_cast<float>(side * area / across));
  placement.rotation = static_cast<float>(turn * 180.0 / std::numbers::pi);
  // Up is down (texCoordAt).
  placement.offset =
      PhVector2f(static_cast<float>(b + u), static_cast<float>(1.0 - d - v));
  return placement;
}

// The older materials, and an OBJ's "map_Ns", have a texture of how sharp their
// highlights are, which ufbx takes for one of roughness.
bool isRoughness(const ufbx_material &material, const ufbx_material_map &map) {
  switch (material.shader_type) {
  case UFBX_SHADER_UNKNOWN:
  case UFBX_SHADER_FBX_LAMBERT:
  case UFBX_SHADER_FBX_PHONG:
    return false;
  case UFBX_SHADER_WAVEFRONT_MTL:
    return map.texture != material.fbx.specular_exponent.texture;
  default:
    return true;
  }
}

bool isSameImage(const ufbx_texture &one, const ufbx_texture &other) {
  return &one == &other ||
         (one.has_file && other.has_file && one.file_index == other.file_index);
}

PhColor mapColor(const ufbx_material_map &map, const PhColor &fallback) {
  if (!map.has_value)
    return fallback;
  return PhColor(static_cast<float>(map.value_vec3.x),
                 static_cast<float>(map.value_vec3.y),
                 static_cast<float>(map.value_vec3.z), 1.0f);
}

// The texture coordinates a material's maps lie by: the names of up to two of
// a mesh's sets, that of the engine's first set first. A name no mesh has ("",
// "default") stands for a mesh's usual one, and is empty here.
using UvSets = std::vector<std::string>;

const ufbx_uv_set *uvSetOf(const ufbx_mesh &mesh, const std::string &name) {
  for (const ufbx_uv_set &set : mesh.uv_sets)
    if (toString(set.name) == name)
      return &set;
  return mesh.uv_sets.count ? &mesh.uv_sets.data[0] : nullptr;
}

bool isUvSet(const ufbx_scene &scene, const std::string &name) {
  return std::ranges::any_of(scene.meshes, [&](const ufbx_mesh *mesh) {
    return std::ranges::any_of(mesh->uv_sets, [&](const ufbx_uv_set &set) {
      return toString(set.name) == name;
    });
  });
}

PhVector2f texCoordAt(const ufbx_uv_set *set, uint32_t index) {
  if (!set || !set->vertex_uv.exists)
    return PhVector2f(0.0f, 0.0f);
  const ufbx_vec2 uv = ufbx_get_vertex_vec2(&set->vertex_uv, index);
  // FBX and OBJ count V up from the bottom; the engine, like glTF, down from
  // the top.
  return PhVector2f(static_cast<float>(uv.x), 1.0f - static_cast<float>(uv.y));
}

// ufbx has already done the hard part: whatever the file was authored with --
// Phong, Lambert, Standard Surface, Principled BSDF -- arrives normalised onto
// one PBR parameter set. That set is very nearly OpenPBR's, so this is a
// transcription rather than a conversion.
Ph3dDecodeMaterial
translateMaterial(const ufbx_scene &scene, const ufbx_material &material,
                  Ph3dDecodeResult &out,
                  std::unordered_map<const ufbx_texture *, int> &seen,
                  MadeTextures &made, UvSets &uvSets) {
  const ufbx_material_pbr_maps &pbr = material.pbr;
  Ph3dDecodeMaterial result;
  result.name = toString(material.name);

  // base_factor scales the base colour. OpenPBR's base_weight is not
  // implemented, so it is folded in here rather than dropped -- a material
  // authored at half weight should not arrive at full.
  const float baseFactor = mapReal(pbr.base_factor, 1.0f);
  const PhColor base =
      mapColor(pbr.base_color, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const float opacity = opacityOf(material);
  result.baseColor = PhColor(base.r * baseFactor, base.g * baseFactor,
                             base.b * baseFactor, opacity);

  result.baseMetalness = mapReal(pbr.metalness, 0.0f);
  result.baseDiffuseRoughness = mapReal(pbr.diffuse_roughness, 0.0f);
  result.specularRoughness = roughnessOf(pbr.roughness, pbr.glossiness, 0.5f);
  result.specularWeight = mapReal(pbr.specular_factor, 1.0f);
  // Blender's 0.5 is the usual reflection of an IOR of 1.5, and it writes half
  // of it.
  if (material.shader_type == UFBX_SHADER_BLENDER_PHONG)
    result.specularWeight =
        std::min(mapReal(material.fbx.specular_factor, 0.25f) * 4.0f, 1.0f);
  result.specularIor = mapReal(pbr.specular_ior, 1.5f);
  result.specularColor =
      mapColor(pbr.specular_color, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  result.specularRoughnessAnisotropy = mapReal(pbr.specular_anisotropy, 0.0f);
  // In turns, and clockwise as MaterialX's definition of Standard Surface has
  // it.
  result.geometryTangentRotation =
      mapReal(pbr.specular_rotation, 0.0f) * -360.0f;

  result.coatWeight = mapReal(pbr.coat_factor, 0.0f);
  result.coatRoughness =
      roughnessOf(pbr.coat_roughness, pbr.coat_glossiness, 0.1f);
  result.coatIor = mapReal(pbr.coat_ior, 1.5f);
  result.coatColor = mapColor(pbr.coat_color, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  result.coatRoughnessAnisotropy = mapReal(pbr.coat_anisotropy, 0.0f);
  result.geometryCoatTangentRotation =
      mapReal(pbr.coat_rotation, 0.0f) * -360.0f;
  // Of OpenPBR alone, and ufbx has no place for it.
  if (material.shader_type == UFBX_SHADER_OPENPBR_MATERIAL) {
    const std::string name = std::string(material.shader_prop_prefix.data,
                                         material.shader_prop_prefix.length) +
                             "coat_darkening";
    result.coatDarkening = static_cast<float>(
        ufbx_find_real_len(&material.props, name.data(), name.size(), 1.0));
  }

  // Where a shader has only the thickness, ufbx says whether that is any.
  result.thinFilmWeight = static_cast<float>(pbr.thin_film_factor.value_real);
  if (result.thinFilmWeight > 0.0f) {
    // In micrometres as OpenPBR has it, in nanometres as all others do. So
    // many micrometres would have no colours: those are nanometres, too.
    const bool isOpen = material.shader_type == UFBX_SHADER_OPENPBR_MATERIAL;
    const float thickness =
        mapReal(pbr.thin_film_thickness, isOpen ? 0.5f : 500.0f);
    result.thinFilmThickness =
        isOpen && thickness <= 10.0f ? thickness : thickness / 1000.0f;
    result.thinFilmIor = mapReal(pbr.thin_film_ior, isOpen ? 1.4f : 1.5f);
  }

  // Where a shader has only the colour, ufbx says whether that is any.
  result.fuzzWeight = static_cast<float>(pbr.sheen_factor.value_real);
  result.fuzzColor = mapColor(pbr.sheen_color, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  result.fuzzRoughness = mapReal(pbr.sheen_roughness, 0.3f);

  result.emissionColor =
      mapColor(pbr.emission_color, PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  const bool emits = result.emissionColor.r > 0.0f ||
                     result.emissionColor.g > 0.0f ||
                     result.emissionColor.b > 0.0f;
  result.emissionLuminance = emits ? mapReal(pbr.emission_factor, 1.0f) : 0.0f;

  result.geometryOcclusion = mapReal(pbr.ambient_occlusion, 1.0f);

  result.doubleSided = material.features.double_sided.enabled;
  const ufbx_material_map &holed = opacityMapOf(material);
  const bool isInColor = holed.texture && pbr.base_color.texture &&
                         isSameImage(*holed.texture, *pbr.base_color.texture);
  result.transparent = opacity < 1.0f || isInColor;

  result.baseColorMap = takeTexture(pbr.base_color, out, seen);
  result.normalMap = takeTexture(pbr.normal_map, out, seen);
  result.geometryOcclusionMap = takeTexture(pbr.ambient_occlusion, out, seen);
  result.emissionColorMap = takeTexture(pbr.emission_color, out, seen);

  // These two multiply a number or a colour by its texture; with the others the
  // texture stands in its place, and what the file has for it says nothing:
  // Blender writes the grey its socket has with nothing wired in. How much of
  // it there is still counts.
  const bool multiplies = material.shader_type == UFBX_SHADER_GLTF_MATERIAL ||
                          material.shader_type == UFBX_SHADER_WAVEFRONT_MTL;
  if (!multiplies && result.baseColorMap >= 0)
    result.baseColor = PhColor(baseFactor, baseFactor, baseFactor, opacity);
  if (!multiplies && result.emissionColorMap >= 0) {
    result.emissionColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
    result.emissionLuminance = mapReal(pbr.emission_factor, 1.0f);
  }
  const auto numberMap = [&](const ufbx_material_map &map, float &number) {
    const int taken = takeTexture(map, out, seen);
    if (taken >= 0)
      number = multiplies ? mapReal(map, 1.0f) : 1.0f;
    return taken;
  };
  const auto warnApart = [&](const ufbx_material_map &one, int first,
                             const ufbx_material_map &other, int second) {
    if (first >= 0 && second >= 0 &&
        (toString(one.texture->uv_set) != toString(other.texture->uv_set) ||
         placementOf(scene, *one.texture) !=
             placementOf(scene, *other.texture)))
      PH_LOG_WARN("PhFbxCodec: '{}' has textures that lie differently and are "
                  "one here; both lie as the first",
                  result.name);
  };

  // The colour's alpha is read. One from another image is put there: its own
  // alpha where it has any, else how light it is.
  const int baseColor = result.baseColorMap;
  const int holes = isInColor ? -1 : takeTexture(holed, out, seen);
  if (holes >= 0) {
    const bool isAlpha = hasHoles(out.textures[holes]);
    // What Maya connects there is how much is seen through.
    const bool isThrough =
        !isAlpha && isPlain(material) &&
        toString(scene.metadata.original_application.name).find("Maya") !=
            std::string::npos;
    result.baseColorMap = makeTexture<4>(
        out, made, "Opacity", baseColor, holes, isThrough ? -1.0f : 1.0f,
        [&](const auto &color, const auto &hole) -> std::array<float, 4> {
          const float light = (hole[0] + hole[1] + hole[2]) / 3.0f;
          return {color[0], color[1], color[2],
                  isAlpha     ? hole[3]
                  : isThrough ? 1.0f - light
                              : light};
        });
    if (!multiplies)
      result.baseColor.a = 1.0f;
    result.transparent = true;
    warnApart(pbr.base_color, baseColor, holed, holes);
  }

  const int metal = numberMap(pbr.metalness, result.baseMetalness);
  const ufbx_material_map &baseRoughFrom =
      pbr.glossiness.texture ? pbr.glossiness : pbr.roughness;
  int baseRough = -1;
  if (isRoughness(material, baseRoughFrom)) {
    baseRough = numberMap(baseRoughFrom, result.specularRoughness);
    // An OBJ's older number is not that of this texture.
    if (baseRough >= 0 && material.shader_type == UFBX_SHADER_WAVEFRONT_MTL &&
        !ufbx_find_prop(&material.props, "Pr"))
      result.specularRoughness = 1.0f;
  }
  warnApart(baseRoughFrom, baseRough, pbr.metalness, metal);
  // Green is read as the one and blue as the other. An image that is there for
  // both has them so, as glTF does; of two, each is a grey one.
  const bool isOne =
      baseRough >= 0 && metal >= 0 &&
      isSameImage(*baseRoughFrom.texture, *pbr.metalness.texture);
  const bool isGlossy = baseRough >= 0 && pbr.glossiness.texture;
  if (isOne && !isGlossy)
    widenGrey(out.textures[result.metalnessRoughnessMap = metal]);
  else if (baseRough >= 0 || metal >= 0)
    result.metalnessRoughnessMap = makeTexture<3>(
        out, made, "Metalness Roughness", isOne ? metal : baseRough, metal,
        isGlossy ? -1.0f : 1.0f,
        [&](const auto &one, const auto &other) -> std::array<float, 3> {
          const float value = one[isOne ? 1 : 0];
          return {1.0f, isGlossy ? 1.0f - value : value, other[isOne ? 2 : 0]};
        });

  result.coatWeightMap = numberMap(pbr.coat_factor, result.coatWeight);
  const ufbx_material_map &coatRough =
      pbr.coat_glossiness.texture ? pbr.coat_glossiness : pbr.coat_roughness;
  if (result.coatWeight > 0.0f) {
    const int rough = numberMap(coatRough, result.coatRoughness);
    // Green is read of it.
    if (rough >= 0 && pbr.coat_glossiness.texture)
      result.coatRoughnessMap = makeTexture<3>(
          out, made, "Coat Roughness", rough, -1, 1.0f,
          [](const auto &gloss, const auto &) -> std::array<float, 3> {
            const float value = 1.0f - gloss[0];
            return {value, value, value};
          });
    else if (rough >= 0)
      widenGrey(out.textures[result.coatRoughnessMap = rough]);
    // It may be one of heights, which is no normal map.
    const int normals = takeTexture(pbr.coat_normal, out, seen);
    if (normals >= 0 && !isGrey(out.textures[normals]))
      result.coatNormalMap = normals;
  }

  // How much of the fibres there is and their colour are one texture here. It
  // holds a colour as pictures do, which goes for how much, too.
  const int fibres = numberMap(pbr.sheen_factor, result.fuzzWeight);
  const int tint = takeTexture(pbr.sheen_color, out, seen);
  if (tint >= 0) {
    if (!multiplies || !pbr.sheen_color.has_value)
      result.fuzzColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
    if (!pbr.sheen_factor.has_value)
      result.fuzzWeight = 1.0f;
    result.fuzzColorMap = tint;
    widenGrey(out.textures[tint]);
  } else if (fibres < 0 && !pbr.sheen_factor.has_value &&
             result.fuzzWeight > 0.0f) {
    // The colour alone says how much there is.
    PhColor &color = result.fuzzColor;
    const float most = std::max({color.r, color.g, color.b});
    result.fuzzWeight = std::min(most, 1.0f);
    color = PhColor(color.r / most, color.g / most, color.b / most, 1.0f);
  }
  warnApart(pbr.sheen_color, tint, pbr.sheen_factor, fibres);
  if (fibres >= 0)
    result.fuzzColorMap = makeTexture<3>(
        out, made, "Fuzz", tint, fibres, 1.0f,
        [](const auto &color, const auto &much) -> std::array<float, 3> {
          const float shown = std::pow(much[0], 1.0f / 2.2f);
          return {color[0] * shown, color[1] * shown, color[2] * shown};
        });
  if (result.fuzzWeight <= 0.0f) {
    result.fuzzColorMap = -1;
  } else if (const int rough =
                 numberMap(pbr.sheen_roughness, result.fuzzRoughness);
             rough >= 0) {
    // Alpha is read of it, where glTF has it.
    if (material.shader_type != UFBX_SHADER_GLTF_MATERIAL)
      result.fuzzRoughnessMap = makeTexture<4>(
          out, made, "Fuzz Roughness", rough, -1, 1.0f,
          [](const auto &number, const auto &) -> std::array<float, 4> {
            return {1.0f, 1.0f, 1.0f, number[0]};
          });
    else if (out.textures[rough].channels == 4)
      result.fuzzRoughnessMap = rough;
  }

  // Blue says how far highlights are drawn out, red and green which way, from
  // the texture's right.
  const int stretched =
      numberMap(pbr.specular_anisotropy, result.specularRoughnessAnisotropy);
  if (result.specularRoughnessAnisotropy > 0.0f) {
    const int turned = takeTexture(pbr.specular_rotation, out, seen);
    if (turned >= 0)
      result.geometryTangentRotation = 0.0f;
    warnApart(pbr.specular_anisotropy, stretched, pbr.specular_rotation,
              turned);
    const float turns =
        turned < 0 ? 0.0f
                   : (multiplies ? mapReal(pbr.specular_rotation, 1.0f) : 1.0f);
    if (stretched >= 0 || turned >= 0)
      result.specularRoughnessAnisotropyMap = makeTexture<3>(
          out, made, "Anisotropy", stretched, turned, turns,
          [turns](const auto &much, const auto &turn) -> std::array<float, 3> {
            const float angle =
                turn[0] * turns * -2.0f * std::numbers::pi_v<float>;
            return {0.5f + 0.5f * std::cos(angle),
                    0.5f + 0.5f * std::sin(angle), much[0]};
          });
  }

  std::vector<PhMapPlacement> placed;
  const auto lies = [&](PhPbrMap map, const ufbx_material_map &from,
                        int taken) {
    if (taken < 0)
      return;
    placed.push_back({map, placementOf(scene, *from.texture)});
    PhUvPlacement &placement = placed.back().placement;
    std::string name = toString(from.texture->uv_set);
    if (!isUvSet(scene, name))
      name.clear();
    auto at = std::ranges::find(uvSets, name);
    if (at == uvSets.end() && uvSets.size() == 2) {
      PH_LOG_WARN("PhFbxCodec: '{}' has textures by more than two sets of "
                  "texture coordinates; that by '{}' lies by the first",
                  result.name, name);
      return;
    }
    if (at == uvSets.end())
      at = uvSets.insert(at, std::move(name));
    placement.uvSet = at == uvSets.begin() ? 0 : 1;
  };
  lies(PhPbrMap::BaseColor, baseColor >= 0 ? pbr.base_color : holed,
       result.baseColorMap);
  lies(PhPbrMap::Normal, pbr.normal_map, result.normalMap);
  lies(PhPbrMap::MetalnessRoughness,
       baseRough >= 0 ? baseRoughFrom : pbr.metalness,
       result.metalnessRoughnessMap);
  lies(PhPbrMap::GeometryOcclusion, pbr.ambient_occlusion,
       result.geometryOcclusionMap);
  lies(PhPbrMap::EmissionColor, pbr.emission_color, result.emissionColorMap);
  lies(PhPbrMap::CoatWeight, pbr.coat_factor, result.coatWeightMap);
  lies(PhPbrMap::CoatRoughness, coatRough, result.coatRoughnessMap);
  lies(PhPbrMap::CoatNormal, pbr.coat_normal, result.coatNormalMap);
  lies(PhPbrMap::FuzzColor, tint >= 0 ? pbr.sheen_color : pbr.sheen_factor,
       result.fuzzColorMap);
  lies(PhPbrMap::FuzzRoughness, pbr.sheen_roughness, result.fuzzRoughnessMap);
  lies(PhPbrMap::SpecularRoughnessAnisotropy,
       stretched >= 0 ? pbr.specular_anisotropy : pbr.specular_rotation,
       result.specularRoughnessAnisotropyMap);
  result.place(placed);

  return result;
}

} // namespace

const char *PhFbxCodec::name() const { return "fbx"; }

const std::vector<std::string> &PhFbxCodec::extensions() const {
  static const std::vector<std::string> extensions{"fbx", "obj"};
  return extensions;
}

bool PhFbxCodec::decode(const std::string &filepath, Ph3dDecodeResult &out,
                        const Ph3dDecodeParams &params) const {
  ufbx_load_opts opts = {};
  // OBJ keeps its materials in a sidecar .mtl, and ufbx will not open it
  // unless asked. Without this an OBJ's materials arrive named and otherwise
  // empty -- which looks like the importer ignoring the file's materials,
  // because it is. A project's own model files are trusted here, the way its
  // scripts are; a missing sidecar must not fail the whole load.
  opts.load_external_files = true;
  opts.ignore_missing_external_files = true;
  // Blender writes its materials as Phong ones, in a way of its own that gives
  // back their roughness, metalness and opacity, numbers and textures.
  opts.use_blender_pbr_material = true;
  // Whatever axes and units the file was saved in, into right handed, Y up and
  // metres; ph3dMirrorDepth takes it the rest of the way. The rotation lands
  // in the node transforms, which are baked into the vertices below. OBJ says
  // nothing about either, so it is read as already being there unless the
  // caller knows better (Ph3dDecodeParams).
  opts.target_axes = ufbx_axes_right_handed_y_up;
  opts.target_unit_meters = 1.0f;
  opts.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
  opts.obj_axes = ufbx_axes_right_handed_y_up;
  if (const auto it = params.find("upAxis");
      it != params.end() && it->second.toString() == "z")
    opts.obj_axes = ufbx_axes_right_handed_z_up;
  if (const auto it = params.find("unitScale");
      it != params.end() && it->second.toDouble() > 0.0)
    opts.obj_unit_meters = static_cast<ufbx_real>(it->second.toDouble());
  ufbx_error error;
  ufbx_scene *scene = ufbx_load_file(filepath.c_str(), &opts, &error);

  if (!scene)
    return false;

  out = {};

  // The scene's materials, translated once and shared. A mesh names them; it
  // does not own them.
  std::unordered_map<const ufbx_texture *, int> textureIndices;
  std::unordered_map<const ufbx_material *, int> materialIndices;
  MadeTextures madeTextures;
  std::vector<UvSets> uvSets; // of each
  out.materials.reserve(scene->materials.count);
  for (size_t i = 0; i < scene->materials.count; ++i) {
    const ufbx_material *material = scene->materials.data[i];
    if (!material)
      continue;
    materialIndices.emplace(material, static_cast<int>(out.materials.size()));
    out.materials.push_back(translateMaterial(*scene, *material, out,
                                              textureIndices, madeTextures,
                                              uvSets.emplace_back()));
  }

  // A node's mesh, one primitive per material, in the node's own space (the
  // geometric offset FBX keeps between a mesh and its node baked in). A
  // skinned mesh brings its influences and its skin.
  std::vector<int> nodeOf(scene->nodes.count, -1); // by typed id
  // A blend channel's node and morph target, by element id.
  std::unordered_map<uint32_t, std::pair<int, int>> blendTargets;
  const auto addMesh = [&](const ufbx_node *node, Ph3dDecodeNode &into) {
    ufbx_mesh *fbxMesh = node->mesh;
    const std::string meshName = sourceMeshName(*node, *fbxMesh, filepath);
    const bool needsSmoothNormals = !fbxMesh->vertex_normal.exists;

    // A mirroring transform turns the winding over, so its triangles are read
    // the other way round.
    const ufbx_matrix &toWorld = node->geometry_to_node;

    // The skin: its joints are nodes, bound where each cluster says the mesh
    // was, from the space our vertices are in (the node's).
    const ufbx_skin_deformer *skin = fbxMesh->skin_deformers.count
                                         ? fbxMesh->skin_deformers.data[0]
                                         : nullptr;
    int skinIndex = -1;
    if (skin) {
      Ph3dDecodeSkin decoded;
      decoded.name = toString(skin->name);
      const ufbx_matrix nodeToGeometry = ufbx_matrix_invert(&toWorld);
      bool whole = true;
      for (size_t c = 0; c < skin->clusters.count; ++c) {
        const ufbx_skin_cluster *cluster = skin->clusters.data[c];
        const int joint =
            cluster->bone_node ? nodeOf[cluster->bone_node->typed_id] : -1;
        whole = whole && joint >= 0;
        decoded.joints.push_back(joint);
        const ufbx_matrix bind =
            ufbx_matrix_mul(&cluster->geometry_to_bone, &nodeToGeometry);
        PhMatrix4f matrix = PhMatrix4f::Identity();
        for (int column = 0; column < 4; ++column)
          for (int row = 0; row < 3; ++row)
            matrix.toEigen()(row, column) =
                static_cast<float>(bind.cols[column].v[row]);
        decoded.inverseBindMatrices.push_back(matrix);
      }
      if (whole) {
        skinIndex = static_cast<int>(out.skins.size());
        out.skins.push_back(std::move(decoded));
      }
    }
    into.skin = skinIndex;

    // Its blend channels, every deformer's in order: the mesh's morph targets,
    // and which node and target an animated channel moves.
    std::vector<const ufbx_blend_channel *> blendChannels;
    for (size_t d = 0; d < fbxMesh->blend_deformers.count; ++d) {
      const ufbx_blend_deformer *deformer = fbxMesh->blend_deformers.data[d];
      for (size_t c = 0; c < deformer->channels.count; ++c) {
        const ufbx_blend_channel *channel = deformer->channels.data[c];
        blendTargets[channel->element_id] = {
            static_cast<int>(&into - out.nodes.data()),
            static_cast<int>(blendChannels.size())};
        blendChannels.push_back(channel);
      }
    }
    const bool mirrored = ufbx_matrix_determinant(&toWorld) < 0.0;
    const ufbx_matrix normalToWorld = ufbx_matrix_for_normals(&toWorld);
    const float normalSign = mirrored ? -1.0f : 1.0f; // undo its flip
    constexpr size_t kForward[3] = {0, 1, 2};
    constexpr size_t kReversed[3] = {0, 2, 1};
    const size_t *corners = mirrored ? kReversed : kForward;

    // One primitive per material. A mesh drawn with three materials is three
    // things to draw, and taking only the first painted the whole model in it.
    // material_parts is defined even when the mesh has no materials at all, so
    // there is no separate path for that.
    for (size_t partIndex = 0; partIndex < fbxMesh->material_parts.count;
         ++partIndex) {
      const ufbx_mesh_part &part = fbxMesh->material_parts.data[partIndex];
      if (part.num_faces == 0)
        continue;

      Ph3dDecodePrimitive primitiveData;
      primitiveData.mesh.name = meshName;
      // The node's: another that draws the same mesh may have others.
      if (part.index < node->materials.count) {
        const ufbx_material *material = node->materials.data[part.index];
        if (auto it = materialIndices.find(material);
            it != materialIndices.end())
          primitiveData.material = it->second;
      }

      // By the names its material has for them. A second set no texture lies
      // by comes along all the same.
      const UvSets named = primitiveData.material >= 0
                               ? uvSets[primitiveData.material]
                               : UvSets();
      const ufbx_uv_set *uvs =
          uvSetOf(*fbxMesh, named.empty() ? std::string() : named[0]);
      const ufbx_uv_set *secondUvs = nullptr;
      if (named.size() > 1)
        secondUvs = uvSetOf(*fbxMesh, named[1]);
      else if (fbxMesh->uv_sets.count > 1)
        secondUvs = &fbxMesh->uv_sets.data[uvs == &fbxMesh->uv_sets.data[0]];

      std::vector<Ph3dDecodeVertex> vertices;
      std::vector<PhVector2f> secondTexCoords;
      std::vector<uint32_t> indices;
      std::vector<uint32_t> posIndices;
      std::vector<uint32_t> sourceVertex; // the mesh's vertex each one is
      std::vector<std::array<uint16_t, 4>> jointsOf;
      std::vector<PhVector4f> weightsOf;

      for (size_t faceSlot = 0; faceSlot < part.face_indices.count;
           ++faceSlot) {
        ufbx_face face = fbxMesh->faces.data[part.face_indices.data[faceSlot]];
        if (face.num_indices < 3) {
          continue;
        }

        uint32_t maxTris = face.num_indices - 2;
        std::vector<uint32_t> triIndices(maxTris * 3);
        uint32_t numTris = ufbx_triangulate_face(
            triIndices.data(), triIndices.size(), fbxMesh, face);
        if (numTris == 0) {
          continue;
        }

        for (size_t tri = 0; tri < numTris; ++tri) {
          for (size_t vi = 0; vi < 3; ++vi) {
            uint32_t index = triIndices[tri * 3 + corners[vi]];
            Ph3dDecodeVertex v;

            ufbx_vec3 pos = ufbx_transform_position(
                &toWorld,
                ufbx_get_vertex_vec3(&fbxMesh->vertex_position, index));
            v.position =
                PhVector3f(static_cast<float>(pos.x), static_cast<float>(pos.y),
                           static_cast<float>(pos.z));

            if (!needsSmoothNormals) {
              ufbx_vec3 normal = ufbx_vec3_normalize(ufbx_transform_direction(
                  &normalToWorld,
                  ufbx_get_vertex_vec3(&fbxMesh->vertex_normal, index)));
              v.normal = PhVector3f(static_cast<float>(normal.x),
                                    static_cast<float>(normal.y),
                                    static_cast<float>(normal.z)) *
                         normalSign;
            } else {
              v.normal = PhVector3f(0.0f, 1.0f, 0.0f);
              posIndices.push_back(
                  fbxMesh->vertex_position.indices.data[index]);
            }

            v.texCoord = texCoordAt(uvs, index);
            if (secondUvs)
              secondTexCoords.push_back(texCoordAt(secondUvs, index));

            if (fbxMesh->vertex_color.exists) {
              ufbx_vec4 color =
                  ufbx_get_vertex_vec4(&fbxMesh->vertex_color, index);
              v.color = PhColor(
                  static_cast<float>(color.x), static_cast<float>(color.y),
                  static_cast<float>(color.z), static_cast<float>(color.w));
            } else {
              // White, not the material's base colour. The shader multiplies
              // vertex colour by the material's, so seeding the vertices with
              // it squared it.
              v.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
            }

            if (skinIndex >= 0) {
              // The four heaviest; ufbx sorts them heaviest first.
              const uint32_t vertex = fbxMesh->vertex_indices.data[index];
              std::array<uint16_t, 4> joints{0, 0, 0, 0};
              float weight[4] = {0, 0, 0, 0};
              float total = 0.0f;
              if (vertex < skin->vertices.count) {
                const ufbx_skin_vertex &influence = skin->vertices.data[vertex];
                for (uint32_t k = 0; k < influence.num_weights && k < 4; ++k) {
                  const ufbx_skin_weight &w =
                      skin->weights.data[influence.weight_begin + k];
                  joints[k] = static_cast<uint16_t>(w.cluster_index);
                  weight[k] = static_cast<float>(w.weight);
                  total += weight[k];
                }
              }
              jointsOf.push_back(joints);
              weightsOf.push_back(
                  total > 0.0f
                      ? PhVector4f(weight[0] / total, weight[1] / total,
                                   weight[2] / total, weight[3] / total)
                      : PhVector4f(1.0f, 0.0f, 0.0f, 0.0f));
            }
            indices.push_back(static_cast<uint32_t>(vertices.size()));
            vertices.push_back(v);
            sourceVertex.push_back(fbxMesh->vertex_indices.data[index]);
          }
        }
      }

      // Compute smooth normals by averaging face normals at shared positions.
      // Only runs when the file has no normal data.
      if (needsSmoothNormals && vertices.size() >= 3) {
        std::unordered_map<uint32_t, std::array<float, 3>> accum;
        for (size_t v = 0; v + 2 < vertices.size(); v += 3) {
          const PhVector3f &p0 = vertices[v].position;
          const PhVector3f &p1 = vertices[v + 1].position;
          const PhVector3f &p2 = vertices[v + 2].position;
          PhVector3f fn = (p1 - p0).cross(p2 - p0);
          float len = fn.length();
          if (len < 1e-7f)
            continue;
          fn = fn / len;
          for (int k = 0; k < 3; ++k) {
            auto &a = accum[posIndices[v + k]];
            a[0] += fn.x();
            a[1] += fn.y();
            a[2] += fn.z();
          }
        }
        for (size_t v = 0; v < vertices.size(); ++v) {
          auto it = accum.find(posIndices[v]);
          if (it == accum.end())
            continue;
          const auto &a = it->second;
          float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
          if (l > 1e-7f)
            vertices[v].normal = PhVector3f(a[0] / l, a[1] / l, a[2] / l);
        }
      }

      if (vertices.empty())
        continue;

      // Its blend shapes: each channel's full shape, an offset per vertex
      // (in-between shapes are not read), at the channel's weight.
      for (size_t c = 0; c < blendChannels.size(); ++c) {
        const ufbx_blend_channel *channel = blendChannels[c];
        const ufbx_blend_shape *shape = channel->target_shape;
        Ph3dDecodeMesh::MorphTarget target;
        target.name = channel->name.length ? toString(channel->name)
                                           : "Target " + std::to_string(c);
        target.weight = static_cast<float>(channel->weight);
        const bool normals = shape && shape->normal_offsets.count > 0;
        target.positions.resize(vertices.size(), PhVector3f::Zero());
        if (normals)
          target.normals.resize(vertices.size(), PhVector3f::Zero());
        for (size_t v = 0; shape && v < vertices.size(); ++v) {
          const uint32_t at =
              ufbx_get_blend_shape_offset_index(shape, sourceVertex[v]);
          if (at == UFBX_NO_INDEX)
            continue;
          const ufbx_vec3 offset = ufbx_transform_direction(
              &toWorld, shape->position_offsets.data[at]);
          target.positions[v] = PhVector3f(static_cast<float>(offset.x),
                                           static_cast<float>(offset.y),
                                           static_cast<float>(offset.z));
          if (normals && at < shape->normal_offsets.count) {
            const ufbx_vec3 n = ufbx_transform_direction(
                &normalToWorld, shape->normal_offsets.data[at]);
            target.normals[v] =
                PhVector3f(static_cast<float>(n.x), static_cast<float>(n.y),
                           static_cast<float>(n.z)) *
                normalSign;
          }
        }
        primitiveData.mesh.morphTargets.push_back(std::move(target));
      }

      primitiveData.mesh.vertices = std::move(vertices);
      primitiveData.mesh.secondTexCoords = std::move(secondTexCoords);
      primitiveData.mesh.indices = std::move(indices);
      primitiveData.mesh.joints = std::move(jointsOf);
      primitiveData.mesh.weights = std::move(weightsOf);
      into.primitives.push_back(static_cast<int>(out.primitives.size()));
      out.primitives.push_back(std::move(primitiveData));
    }
  };

  // The hierarchy, parents first, under ufbx's own root (which is not a node
  // of the file). Transforms stay on the nodes: a skeleton can bend and an
  // animation has something to turn.
  std::vector<const ufbx_node *> order;
  const std::function<void(const ufbx_node *, int)> visit =
      [&](const ufbx_node *node, int parent) {
        Ph3dDecodeNode decoded;
        decoded.name = toString(node->name);
        decoded.parent = parent;
        const ufbx_transform &local = node->local_transform;
        decoded.position = PhVector3f(static_cast<float>(local.translation.x),
                                      static_cast<float>(local.translation.y),
                                      static_cast<float>(local.translation.z));
        decoded.rotation = PhQuaternionf(static_cast<float>(local.rotation.w),
                                         static_cast<float>(local.rotation.x),
                                         static_cast<float>(local.rotation.y),
                                         static_cast<float>(local.rotation.z));
        decoded.scale = PhVector3f(static_cast<float>(local.scale.x),
                                   static_cast<float>(local.scale.y),
                                   static_cast<float>(local.scale.z));
        const int self = static_cast<int>(out.nodes.size());
        nodeOf[node->typed_id] = self;
        out.nodes.push_back(std::move(decoded));
        order.push_back(node);
        for (size_t c = 0; c < node->children.count; ++c)
          visit(node->children.data[c], self);
      };
  for (size_t c = 0; c < scene->root_node->children.count; ++c)
    visit(scene->root_node->children.data[c], -1);
  // Meshes after every node has its index: a skin names joints anywhere.
  for (size_t i = 0; i < order.size(); ++i)
    if (order[i]->mesh)
      addMesh(order[i], out.nodes[i]);

  // Each take, sampled by ufbx into keys that interpolate linearly, from the
  // start of its playback.
  for (size_t a = 0; a < scene->anim_stacks.count; ++a) {
    const ufbx_anim_stack *stack = scene->anim_stacks.data[a];
    ufbx_bake_opts bake = {};
    ufbx_error bakeError;
    ufbx_baked_anim *baked =
        ufbx_bake_anim(scene, stack->anim, &bake, &bakeError);
    if (!baked)
      continue;
    Ph3dDecodeAnimation animation;
    animation.name = toString(stack->name);
    const double begin = baked->playback_time_begin;
    using Property = Ph3dDecodeChannel::Property;
    for (size_t n = 0; n < baked->nodes.count; ++n) {
      const ufbx_baked_node &track = baked->nodes.data[n];
      const int node =
          track.typed_id < nodeOf.size() ? nodeOf[track.typed_id] : -1;
      if (node < 0)
        continue;
      const auto add = [&](Property property, auto keys, auto value) {
        if (keys.count == 0)
          return;
        Ph3dDecodeChannel channel;
        channel.node = node;
        channel.property = property;
        for (size_t k = 0; k < keys.count; ++k) {
          channel.times.push_back(
              static_cast<float>(keys.data[k].time - begin));
          value(keys.data[k].value, channel.values);
        }
        animation.channels.push_back(std::move(channel));
      };
      const auto vec3 = [](const ufbx_vec3 &v, std::vector<float> &into) {
        into.insert(into.end(),
                    {static_cast<float>(v.x), static_cast<float>(v.y),
                     static_cast<float>(v.z)});
      };
      add(Property::Position, track.translation_keys, vec3);
      add(Property::Rotation, track.rotation_keys,
          [](const ufbx_quat &q, std::vector<float> &into) {
            into.insert(into.end(),
                        {static_cast<float>(q.x), static_cast<float>(q.y),
                         static_cast<float>(q.z), static_cast<float>(q.w)});
          });
      add(Property::Scale, track.scale_keys, vec3);
    }
    // A blend channel's weight, as a percentage in the file.
    for (size_t e = 0; e < baked->elements.count; ++e) {
      const ufbx_baked_element &element = baked->elements.data[e];
      const auto target = blendTargets.find(element.element_id);
      if (target == blendTargets.end())
        continue;
      for (size_t p = 0; p < element.props.count; ++p) {
        const ufbx_baked_prop &prop = element.props.data[p];
        if (toString(prop.name) != UFBX_DeformPercent || prop.keys.count == 0)
          continue;
        Ph3dDecodeChannel channel;
        channel.node = target->second.first;
        channel.target = target->second.second;
        channel.property = Property::Weights;
        for (size_t k = 0; k < prop.keys.count; ++k) {
          channel.times.push_back(
              static_cast<float>(prop.keys.data[k].time - begin));
          channel.values.push_back(
              static_cast<float>(prop.keys.data[k].value.x / 100.0));
        }
        animation.channels.push_back(std::move(channel));
      }
    }
    ufbx_free_baked_anim(baked);
    if (!animation.channels.empty())
      out.animations.push_back(std::move(animation));
  }

  ufbx_free_scene(scene);
  ph3dMirrorDepth(out);
  return true;
}

PH_REGISTRATION {
  PhType<PhFbxCodec>("FbxCodec")
      .module("Codec")
      .constructor<>()
      .base<Ph3dCodecInterface>();
}

std::vector<Ph3dCompanionFile>
PhFbxCodec::companionsOf(const std::string &filepath) const {
  std::vector<std::filesystem::path> materials;
  ufbx_load_opts opts = {};
  opts.load_external_files = true;
  opts.ignore_missing_external_files = true;
  opts.ignore_geometry = true;
  opts.ignore_animation = true;
  // Who opens a file for ufbx knows which: the materials of an OBJ.
  opts.open_file_cb.user = &materials;
  opts.open_file_cb.fn = [](void *user, ufbx_stream *stream, const char *path,
                            size_t length, const ufbx_open_file_info *info) {
    if (!ufbx_default_open_file(nullptr, stream, path, length, info))
      return false;
    if (info->type == UFBX_OPEN_FILE_OBJ_MTL)
      static_cast<std::vector<std::filesystem::path> *>(user)->push_back(
          PhFilePath::fromUtf8(std::string(path, length)));
    return true;
  };
  ufbx_error error;
  ufbx_scene *scene = ufbx_load_file(filepath.c_str(), &opts, &error);
  if (!scene)
    return {};

  std::vector<Ph3dCompanionFile> found;
  const auto folder = PhFilePath::fromUtf8(filepath).parent_path();
  std::set<std::string> seen;
  const auto take = [&](const std::filesystem::path &file, bool isPicture) {
    std::filesystem::path place = file.lexically_proximate(folder);
    if (place.empty() || place.is_absolute() || *place.begin() == "..")
      // A picture is found by its name alone beside the model too.
      place = isPicture ? file.filename() : std::filesystem::path();
    if (seen.insert(PhFilePath::toUtf8(place.empty() ? file : place)).second)
      found.push_back({PhFilePath::toUtf8(file), PhFilePath::toUtf8(place)});
  };
  for (const auto &file : materials)
    take(file, false);
  for (const ufbx_texture *texture : scene->textures) {
    if (texture->content.size > 0)
      continue;
    // It may be named wherever on this computer: only a picture is taken.
    const auto file = textureFile(*texture);
    std::ifstream in(file, std::ios::binary);
    std::array<char, 16> header{};
    in.read(header.data(), header.size());
    const auto size = static_cast<size_t>(in.gcount());
    if (size > 0 && PhImageCodecs().findIf([&](const auto &codec) {
          return codec.canDecode(
              reinterpret_cast<const uint8_t *>(header.data()), size, nullptr);
        }))
      take(file, true);
  }
  ufbx_free_scene(scene);
  return found;
}
