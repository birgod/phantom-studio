#include "codec/3d/impl/PhGltfCodec.hpp"

#include "codec/3d/PhModelPictures.hpp"
#include "codec/3d/impl/PhTexturePixels.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhBase64.hpp"
#include "core/PhLog.hpp"
#include "core/PhSideBySide.hpp"
#include "math/PhTransform.hpp"
#include "os/PhFilePath.hpp"
#include "serialization/PhArchive.hpp"
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Eigen/Dense>
#include <tiny_gltf_v3.h>

namespace {

namespace fs = std::filesystem;

std::string_view view(tg3_str s) {
  return s.data ? std::string_view(s.data, s.len) : std::string_view();
}

std::vector<uint8_t> readFile(const fs::path &path) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in)
    return {};
  std::vector<uint8_t> bytes(static_cast<size_t>(in.tellg()));
  in.seekg(0);
  if (!in.read(reinterpret_cast<char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size())))
    return {};
  return bytes;
}

// URIs in glTF are percent-encoded ("my%20model.bin"); tinygltf v3 hands them
// over as written.
std::string percentDecode(std::string_view uri) {
  std::string out;
  out.reserve(uri.size());
  for (size_t i = 0; i < uri.size(); ++i) {
    if (uri[i] == '%' && i + 2 < uri.size() &&
        std::isxdigit(static_cast<unsigned char>(uri[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(uri[i + 2]))) {
      out += static_cast<char>(
          std::stoi(std::string(uri.substr(i + 1, 2)), nullptr, 16));
      i += 2;
    } else {
      out += uri[i];
    }
  }
  return out;
}

// External buffers, read by tinygltf through us: its own reader is fopen, which
// cannot open a UTF-8 path on Windows. It is given no base directory, so the
// path it asks for is the URI itself.
int32_t readExternal(uint8_t **outData, uint64_t *outSize, const char *path,
                     uint32_t pathLength, void *userData) {
  const auto &dir = *static_cast<const fs::path *>(userData);
  // Straight into what is handed over: it can be hundreds of megabytes.
  std::ifstream in(dir /
                       PhFilePath::fromUtf8(percentDecode({path, pathLength})),
                   std::ios::binary | std::ios::ate);
  const std::streamsize size =
      in ? static_cast<std::streamsize>(in.tellg()) : 0;
  if (size <= 0)
    return 0;
  auto *bytes = static_cast<uint8_t *>(std::malloc(static_cast<size_t>(size)));
  if (!bytes)
    return 0;
  in.seekg(0);
  if (!in.read(reinterpret_cast<char *>(bytes), size)) {
    std::free(bytes);
    return 0;
  }
  *outData = bytes;
  *outSize = static_cast<uint64_t>(size);
  return 1;
}

void freeExternal(uint8_t *data, uint64_t /*size*/, void * /*userData*/) {
  std::free(data);
}

// tinygltf v3 reads images no further than their URI or buffer view: the bytes
// are ours to find and decode.
std::vector<uint8_t> imageBytes(const tg3_model &model, const tg3_image &image,
                                const fs::path &dir) {
  if (image.buffer_view >= 0) {
    const auto &bufferView = model.buffer_views[image.buffer_view];
    const auto &buffer = model.buffers[bufferView.buffer];
    if (bufferView.byte_offset + bufferView.byte_length > buffer.data.count)
      return {};
    const uint8_t *begin = buffer.data.data + bufferView.byte_offset;
    return {begin, begin + bufferView.byte_length};
  }
  const std::string_view uri = view(image.uri);
  if (uri.empty())
    return {};
  if (uri.starts_with("data:")) {
    const size_t comma = uri.find(',');
    if (comma == std::string_view::npos ||
        uri.substr(0, comma).find(";base64") == std::string_view::npos)
      return {};
    const auto decoded = phBase64Decode(uri.substr(comma + 1));
    if (!decoded)
      return {};
    return {decoded->begin(), decoded->end()};
  }
  // Read here rather than by tinygltf, which refuses a URI with ".." in it: a
  // model on disk pointing at a shared textures folder beside it is ordinary.
  return readFile(dir / PhFilePath::fromUtf8(percentDecode(uri)));
}

// One component of an accessor as a float: normalized integers to [0, 1] (or
// [-1, 1]) as glTF defines them, other integers as their value (quantized
// geometry, KHR_mesh_quantization).
float readComponent(const uint8_t *at, int32_t componentType, bool normalized) {
  auto as = [&]<typename T>(T, float range) {
    T value;
    std::memcpy(&value, at, sizeof(T));
    const float f = static_cast<float>(value);
    return normalized ? std::max(f / range, -1.0f) : f;
  };
  switch (componentType) {
  case TG3_COMPONENT_TYPE_BYTE:
    return as(int8_t{}, 127.0f);
  case TG3_COMPONENT_TYPE_UNSIGNED_BYTE:
    return as(uint8_t{}, 255.0f);
  case TG3_COMPONENT_TYPE_SHORT:
    return as(int16_t{}, 32767.0f);
  case TG3_COMPONENT_TYPE_UNSIGNED_SHORT:
    return as(uint16_t{}, 65535.0f);
  case TG3_COMPONENT_TYPE_UNSIGNED_INT:
    return as(uint32_t{}, 4294967295.0f);
  case TG3_COMPONENT_TYPE_FLOAT: {
    float value;
    std::memcpy(&value, at, sizeof(float));
    return value;
  }
  default:
    return 0.0f;
  }
}

// An index (of an element, a vertex) as stored, without going through a float.
uint32_t readIndex(const uint8_t *at, int32_t componentType) {
  switch (componentType) {
  case TG3_COMPONENT_TYPE_UNSIGNED_BYTE:
    return *at;
  case TG3_COMPONENT_TYPE_UNSIGNED_SHORT: {
    uint16_t value;
    std::memcpy(&value, at, sizeof(value));
    return value;
  }
  case TG3_COMPONENT_TYPE_UNSIGNED_INT: {
    uint32_t value;
    std::memcpy(&value, at, sizeof(value));
    return value;
  }
  default:
    return 0;
  }
}

// An accessor's elements, `components` floats each, whatever its component
// type and however its buffer view is strided, with sparse substitutions
// applied. Empty if any of it lies outside its buffer.
struct Attribute {
  std::vector<float> values;
  int components = 0;
  size_t count = 0;
  // Where they lie in the file instead, `stride` bytes apart
  // (attributeInPlace).
  const uint8_t *inPlace = nullptr;
  size_t stride = 0;

  float at(size_t element, int component, float fallback) const {
    if (component >= components)
      return fallback;
    if (!inPlace)
      return values[element * components + component];
    float value;
    std::memcpy(&value, inPlace + element * stride + component * sizeof(value),
                sizeof(value));
    return value;
  }
};

const uint8_t *viewBytes(const tg3_model &model, int32_t bufferViewIndex,
                         uint64_t offset, uint64_t span) {
  if (bufferViewIndex < 0)
    return nullptr;
  const auto &bufferView = model.buffer_views[bufferViewIndex];
  const auto &buffer = model.buffers[bufferView.buffer];
  const uint64_t begin = bufferView.byte_offset + offset;
  if (offset + span > bufferView.byte_length ||
      begin + span > buffer.data.count)
    return nullptr;
  return buffer.data.data + begin;
}

std::optional<Attribute> readAttribute(const tg3_model &model,
                                       int32_t accessorIndex) {
  if (accessorIndex < 0)
    return std::nullopt;
  const auto &accessor = model.accessors[accessorIndex];
  const int components = tg3_num_components(accessor.type);
  const int componentSize = tg3_component_size(accessor.component_type);
  if (components <= 0 || componentSize <= 0)
    return std::nullopt;
  const size_t elementSize = static_cast<size_t>(components * componentSize);
  const bool normalized = accessor.normalized != 0;

  Attribute attribute;
  attribute.components = components;
  attribute.count = static_cast<size_t>(accessor.count);
  attribute.values.assign(attribute.count * components, 0.0f);

  // Without a buffer view the elements are zero (until sparse says otherwise).
  if (accessor.buffer_view >= 0 && attribute.count > 0) {
    const auto &bufferView = model.buffer_views[accessor.buffer_view];
    const size_t stride =
        bufferView.byte_stride ? bufferView.byte_stride : elementSize;
    const uint8_t *data =
        viewBytes(model, accessor.buffer_view, accessor.byte_offset,
                  (attribute.count - 1) * stride + elementSize);
    if (!data)
      return std::nullopt;
    if (accessor.component_type == TG3_COMPONENT_TYPE_FLOAT &&
        stride == elementSize)
      std::memcpy(attribute.values.data(), data, attribute.count * elementSize);
    else
      for (size_t i = 0; i < attribute.count; ++i)
        for (int c = 0; c < components; ++c)
          attribute.values[i * components + c] =
              readComponent(data + i * stride + c * componentSize,
                            accessor.component_type, normalized);
  }

  if (accessor.sparse.is_sparse && accessor.sparse.count > 0) {
    const auto &sparse = accessor.sparse;
    const size_t count = static_cast<size_t>(sparse.count);
    const int indexSize = tg3_component_size(sparse.indices.component_type);
    const uint8_t *indices =
        viewBytes(model, sparse.indices.buffer_view, sparse.indices.byte_offset,
                  count * indexSize);
    const uint8_t *values =
        viewBytes(model, sparse.values.buffer_view, sparse.values.byte_offset,
                  count * elementSize);
    if (!indices || !values || indexSize <= 0)
      return std::nullopt;
    for (size_t i = 0; i < count; ++i) {
      const size_t target =
          readIndex(indices + i * indexSize, sparse.indices.component_type);
      if (target >= attribute.count)
        return std::nullopt;
      for (int c = 0; c < components; ++c)
        attribute.values[target * components + c] =
            readComponent(values + i * elementSize + c * componentSize,
                          accessor.component_type, normalized);
    }
  }
  return attribute;
}

// The same, not copied where they are floats already: good for as long as the
// model is.
std::optional<Attribute> attributeInPlace(const tg3_model &model,
                                          int32_t accessorIndex) {
  if (accessorIndex < 0)
    return std::nullopt;
  const auto &accessor = model.accessors[accessorIndex];
  if (accessor.component_type != TG3_COMPONENT_TYPE_FLOAT ||
      accessor.buffer_view < 0 || accessor.count == 0 ||
      accessor.sparse.is_sparse)
    return readAttribute(model, accessorIndex);
  Attribute attribute;
  attribute.components = tg3_num_components(accessor.type);
  attribute.count = static_cast<size_t>(accessor.count);
  const size_t elementSize = attribute.components * sizeof(float);
  const auto &bufferView = model.buffer_views[accessor.buffer_view];
  attribute.stride =
      bufferView.byte_stride ? bufferView.byte_stride : elementSize;
  attribute.inPlace =
      viewBytes(model, accessor.buffer_view, accessor.byte_offset,
                (attribute.count - 1) * attribute.stride + elementSize);
  if (attribute.components <= 0 || !attribute.inPlace)
    return std::nullopt;
  return attribute;
}

// `work(first, last)` over the elements of a mesh, side by side where there are
// many.
void inRuns(uint32_t count,
            const std::function<void(uint32_t, uint32_t)> &work) {
  constexpr uint32_t kRun = 1u << 17;
  const uint32_t runs = (count + kRun - 1) / kRun;
  phSideBySide(runs, [&](size_t run) {
    const auto first = static_cast<uint32_t>(run) * kRun;
    work(first, std::min(count, first + kRun));
  });
}

// The attribute a primitive names, if it names it.
int32_t attributeIndex(const tg3_str_int_pair *pairs, uint32_t count,
                       std::string_view name) {
  for (uint32_t i = 0; i < count; ++i)
    if (view(pairs[i].key) == name)
      return pairs[i].value;
  return -1;
}

int32_t attributeIndex(const tg3_primitive &primitive, std::string_view name) {
  return attributeIndex(primitive.attributes, primitive.attributes_count, name);
}

// The names a mesh gives its morph targets: extras.targetNames, as Blender
// and most exporters write them (the spec names none). Empty when it does not.
std::vector<std::string> morphTargetNames(const tg3_mesh &mesh) {
  std::vector<std::string> names;
  const tg3_value *extras = mesh.ext.extras;
  if (!extras || extras->type != TG3_VALUE_OBJECT)
    return names;
  for (uint32_t i = 0; i < extras->object_count; ++i) {
    const tg3_kv_pair &pair = extras->object_data[i];
    if (view(pair.key) != "targetNames" || pair.value.type != TG3_VALUE_ARRAY)
      continue;
    for (uint32_t k = 0; k < pair.value.array_count; ++k) {
      const tg3_value &name = pair.value.array_data[k];
      names.emplace_back(name.type == TG3_VALUE_STRING ? view(name.string_val)
                                                       : std::string_view{});
    }
  }
  return names;
}

std::string fallbackMeshName(const std::string &filepath) {
  auto name = PhFilePath::toUtf8(PhFilePath::fromUtf8(filepath).stem());
  return name.empty() ? filepath : name;
}

std::string sourceMeshName(const tg3_mesh &mesh, std::string_view nodeName,
                           const std::string &filepath) {
  if (mesh.name.len > 0)
    return std::string(view(mesh.name));
  return nodeName.empty() ? fallbackMeshName(filepath) : std::string(nodeName);
}

PhTextureWrap gltfWrap(int mode) {
  switch (mode) {
  case TG3_TEXTURE_WRAP_CLAMP_TO_EDGE:
    return PhTextureWrap::ClampToEdge;
  case TG3_TEXTURE_WRAP_MIRRORED_REPEAT:
    return PhTextureWrap::MirroredRepeat;
  default:
    return PhTextureWrap::Repeat;
  }
}

// The mipmap half of a minification filter says how levels blend, not how a
// level is read, so only the base filter carries over. Unset (-1) is linear.
PhTextureFilter gltfFilter(int filter) {
  switch (filter) {
  case TG3_TEXTURE_FILTER_NEAREST:
  case TG3_TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST:
  case TG3_TEXTURE_FILTER_NEAREST_MIPMAP_LINEAR:
    return PhTextureFilter::Nearest;
  default:
    return PhTextureFilter::Linear;
  }
}

// The image a texture shows: the WebP one, should it name one beside a PNG or
// JPEG for those that read no WebP (EXT_texture_webp). -1 for none.
int imageOf(const tg3_model &model, const tg3_texture &texture) {
  for (uint32_t i = 0; i < texture.ext.extensions_count; ++i) {
    const auto &extension = texture.ext.extensions[i];
    if (view(extension.name) != "EXT_texture_webp" ||
        extension.value.type != TG3_VALUE_OBJECT)
      continue;
    for (uint32_t k = 0; k < extension.value.object_count; ++k) {
      const tg3_kv_pair &pair = extension.value.object_data[k];
      // Not checked by tinygltf, which does not know the extension.
      if (view(pair.key) == "source" && pair.value.type == TG3_VALUE_INT &&
          pair.value.int_val >= 0 && pair.value.int_val < model.images_count)
        return static_cast<int>(pair.value.int_val);
    }
  }
  return texture.source;
}

// Its pixels, or the file they are in.
struct ReadImage {
  PhImageDecodeResult pixels;
  PhByteArray encoded;
};

// What a decode reads beyond the model itself: where its files are, and each
// image decoded at most once (two textures may share one under two samplers).
struct Decoding {
  const tg3_model &model;
  fs::path dir;
  Ph3dDecodeResult &out;
  std::unordered_map<int, int> textures;
  std::unordered_map<int, std::optional<ReadImage>> images;
  // The first of the two textures stretch() makes of an anisotropy's, a
  // roughness's and the numbers with them.
  std::map<std::tuple<int, int, float, float, bool>, int> stretched;
  // A texture lies by a third set of texture coordinates, or one after it.
  bool otherCoordinates = false;
  // How many textures have yet to take their copy of an image.
  std::unordered_map<int, int> uses;

  // The images of all textures, side by side: most of what a model takes to
  // read is these. `encoded`: only their files.
  void readImages(bool encoded) {
    std::vector<int> shown;
    for (uint32_t i = 0; i < model.textures_count; ++i)
      if (const int index = imageOf(model, model.textures[i]);
          index >= 0 && uses[index]++ == 0)
        shown.push_back(index);
    std::vector<ReadImage> read(shown.size());
    std::vector<char> isRead(shown.size(), 0);
    phSideBySide(shown.size(), [&](size_t i) {
      const auto bytes = imageBytes(model, model.images[shown[i]], dir);
      if (encoded)
        read[i].encoded = PhByteArray(bytes.data(), bytes.size());
      isRead[i] = encoded ? !bytes.empty()
                          : phDecodeModelImage(bytes.data(), bytes.size(),
                                               read[i].pixels);
    });
    for (size_t i = 0; i < shown.size(); ++i) {
      auto &image = images[shown[i]];
      if (isRead[i])
        image = std::move(read[i]);
      else
        PH_LOG_WARN("glTF image {} ('{}') could not be read", shown[i],
                    view(model.images[shown[i]].uri).substr(0, 128));
    }
  }

  // A glTF texture copied into the result's shared table, once. glTF already
  // indexes its textures, so the same index always yields the same entry --
  // the map is what turns "used by five materials" into one copy.
  int texture(int index) {
    // In range: tinygltf checks the core material textures, and the rest are
    // walked in order.
    if (index < 0)
      return -1;
    if (auto it = textures.find(index); it != textures.end())
      return it->second;

    const auto &texture = model.textures[index];
    const int shown = imageOf(model, texture);
    if (shown < 0)
      return -1;
    const auto read = images.find(shown);
    if (read == images.end() || !read->second)
      return -1;
    PhImageDecodeResult *pixels = &read->second->pixels;
    PhByteArray *encoded = &read->second->encoded;

    Ph3dDecodeTexture entry;
    entry.source = index;
    const auto &source = model.images[shown];
    entry.name = std::string(source.name.len > 0 ? view(source.name)
                                                 : view(texture.name));
    entry.width = pixels->width;
    entry.height = pixels->height;
    entry.channels = pixels->channels;
    if (--uses[shown] > 0) {
      entry.data = pixels->data;
      entry.encoded = *encoded;
    } else {
      entry.data = std::move(pixels->data);
      entry.encoded = std::move(*encoded);
    }
    // The sampler belongs to the texture, not the image: one image under two
    // samplers is two textures here too, keyed by the texture index above.
    if (texture.sampler >= 0) {
      const auto &sampler = model.samplers[texture.sampler];
      entry.wrapU = gltfWrap(sampler.wrap_s);
      entry.wrapV = gltfWrap(sampler.wrap_t);
      entry.minFilter = gltfFilter(sampler.min_filter);
      entry.magFilter = gltfFilter(sampler.mag_filter);
    }

    const int result = static_cast<int>(out.textures.size());
    out.textures.push_back(std::move(entry));
    textures.emplace(index, result);
    return result;
  }
};

// What a glTF extension's JSON has of that name; null when the extension is
// absent or does not carry it.
// What an object has under a name; null for nothing, and for no object.
const tg3_value *memberOf(const tg3_value *object, std::string_view name) {
  if (object && object->type == TG3_VALUE_OBJECT)
    for (uint32_t i = 0; i < object->object_count; ++i)
      if (view(object->object_data[i].key) == name)
        return &object->object_data[i].value;
  return nullptr;
}

const tg3_value *extensionOf(const tg3_extras_ext &ext, std::string_view name) {
  for (uint32_t i = 0; i < ext.extensions_count; ++i)
    if (view(ext.extensions[i].name) == name)
      return &ext.extensions[i].value;
  return nullptr;
}

const tg3_value *extensionValue(const tg3_material &material,
                                std::string_view extension,
                                std::string_view field) {
  return memberOf(extensionOf(material.ext, extension), field);
}

double numberOf(const tg3_value &value, double fallback) {
  if (value.type == TG3_VALUE_REAL)
    return value.real_val;
  if (value.type == TG3_VALUE_INT)
    return static_cast<double>(value.int_val);
  return fallback;
}

double extensionNumber(const tg3_material &material, std::string_view extension,
                       std::string_view field, double fallback) {
  const tg3_value *value = extensionValue(material, extension, field);
  return value ? numberOf(*value, fallback) : fallback;
}

PhColor extensionColor(const tg3_material &material, std::string_view extension,
                       std::string_view field, const PhColor &fallback) {
  const tg3_value *value = extensionValue(material, extension, field);
  if (!value || value->type != TG3_VALUE_ARRAY || value->array_count < 3)
    return fallback;
  const auto at = [&](uint32_t i) {
    return static_cast<float>(numberOf(value->array_data[i], 0.0));
  };
  return PhColor(at(0), at(1), at(2), 1.0f);
}

// One of a material's textures: which, as Decoding::texture has it (-1 for
// none), and how it lies on the surface.
struct Map {
  int texture = -1;
  PhUvPlacement placement;
};

// `transform` is its KHR_texture_transform, or null.
Map mapOf(int index, int64_t coordinates, const tg3_value *transform,
          Decoding &decoding) {
  Map map;
  map.texture = decoding.texture(index);
  if (map.texture < 0)
    return map;
  const auto pair = [&](std::string_view name, const PhVector2f &fallback) {
    const tg3_value *value = memberOf(transform, name);
    if (!value || value->type != TG3_VALUE_ARRAY || value->array_count < 2)
      return fallback;
    return PhVector2f(static_cast<float>(numberOf(value->array_data[0], 0.0)),
                      static_cast<float>(numberOf(value->array_data[1], 0.0)));
  };
  map.placement.scale = pair("scale", map.placement.scale);
  map.placement.offset = pair("offset", map.placement.offset);
  if (const tg3_value *turn = memberOf(transform, "rotation"))
    map.placement.rotation =
        static_cast<float>(numberOf(*turn, 0.0) * 180.0 / std::numbers::pi);
  if (const tg3_value *other = memberOf(transform, "texCoord");
      other && other->type == TG3_VALUE_INT)
    coordinates = other->int_val;
  if (coordinates == 1)
    map.placement.uvSet = 1;
  else if (coordinates != 0)
    decoding.otherCoordinates = true;
  return map;
}

constexpr std::string_view kTransform = "KHR_texture_transform";

// One the format itself has; each has a type of its own.
template <typename Info> Map mapOf(const Info &info, Decoding &decoding) {
  return mapOf(info.index, info.tex_coord, extensionOf(info.ext, kTransform),
               decoding);
}

// One an extension names.
Map extensionMap(const tg3_material &material, std::string_view extension,
                 std::string_view field, Decoding &decoding) {
  const tg3_value *info = extensionValue(material, extension, field);
  const auto whole = [&](std::string_view name, int64_t fallback) {
    const tg3_value *value = memberOf(info, name);
    return value && value->type == TG3_VALUE_INT ? value->int_val : fallback;
  };
  // Not checked by tinygltf, which does not know the extension.
  const int64_t index = whole("index", -1);
  if (index < 0 || index >= static_cast<int64_t>(decoding.model.textures_count))
    return {};
  return mapOf(static_cast<int>(index), whole("texCoord", 0),
               memberOf(memberOf(info, "extensions"), kTransform), decoding);
}

// glTF's anisotropy, whose strength takes the roughness one way towards 1 and
// leaves it the other. How far apart the two are then goes by the roughness, so
// where a texture has either for each pixel, both are worked out for each:
// textures of what OpenPBR has for them take the place of the file's, `rough`
// and `ways` (the anisotropy's).
void stretch(Ph3dDecodeMaterial &material, float strength, Map &rough,
             Map &ways, Decoding &decoding) {
  const auto eachWay = [](float roughness, float much, Ph3dDecodeMaterial &to) {
    // As smooth as pbr_surface.hlsli lets any be.
    const float across = std::max(roughness * roughness, 0.0009f);
    to.setRoughnessEachWay(std::lerp(across, 1.0f, much * much), across);
  };
  const auto pixelsOf = [&](int index) -> std::optional<PhTexturePixels> {
    if (index < 0)
      return std::nullopt;
    const Ph3dDecodeTexture &texture = decoding.out.textures[index];
    const size_t size =
        static_cast<size_t>(texture.width) * texture.height * texture.channels;
    return size > 0 && texture.data.size() >= size
               ? std::optional<PhTexturePixels>(texture)
               : std::nullopt;
  };
  const auto roughness = pixelsOf(rough.texture);
  const auto way = pixelsOf(ways.texture);
  if (!roughness && !way) {
    ways = {};
    eachWay(material.specularRoughness, strength, material);
    return;
  }

  if (!roughness)
    rough = ways;
  if (!way)
    ways = rough;
  // Lying differently, what is at a pixel of the one is at any of the other's:
  // each then goes by the other as a whole.
  const bool together = rough.placement == ways.placement;
  const std::tuple key{way ? ways.texture : -1, roughness ? rough.texture : -1,
                       strength, material.specularRoughness, together};
  auto made = decoding.stretched.find(key);
  if (made == decoding.stretched.end()) {
    const auto start = [&](const Ph3dDecodeTexture &like, const char *what) {
      Ph3dDecodeTexture texture;
      texture.name = like.name.empty() ? what : like.name + " " + what;
      texture.width = like.width;
      texture.height = like.height;
      texture.channels = 3;
      texture.wrapU = like.wrapU;
      texture.wrapV = like.wrapV;
      texture.minFilter = like.minFilter;
      texture.magFilter = like.magFilter;
      return texture;
    };
    const auto &all = decoding.out.textures;
    Ph3dDecodeTexture each[] = {start(all[rough.texture], "Roughness"),
                                start(all[ways.texture], "Anisotropy")};
    if (together) {
      each[0].width = each[1].width = std::max(each[0].width, each[1].width);
      each[0].height = each[1].height =
          std::max(each[0].height, each[1].height);
    }
    for (Ph3dDecodeTexture &texture : each)
      texture.data.resize(static_cast<size_t>(texture.width) * texture.height *
                          3);
    const auto byte = [](float value) {
      return static_cast<uint8_t>(
          std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    };
    // Without one: as rough as it is, and to the right.
    constexpr std::array kAsItIs{1.0f, 1.0f, 1.0f};
    constexpr std::array kRight{1.0f, 0.5f, 1.0f};
    const auto roughAll = roughness && !together ? roughness->mean() : kAsItIs;
    const auto wayAll = way && !together ? way->mean() : kRight;
    Ph3dDecodeMaterial here;
    // Each on its own where they lie differently, else both at once.
    for (size_t one = 0; one < (together ? 1 : 2); ++one) {
      const int width = each[one].width;
      const int height = each[one].height;
      const bool reads[] = {roughness && (together || one == 0),
                            way && (together || one == 1)};
      size_t at = 0;
      for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x, at += 3) {
          const auto r =
              reads[0] ? roughness->at(x, y, width, height) : roughAll;
          const auto w = reads[1] ? way->at(x, y, width, height) : wayAll;
          eachWay(material.specularRoughness * r[1], strength * w[2], here);
          if (together || one == 0) {
            uint8_t *to = each[0].data.data() + at;
            to[0] = byte(r[0]);
            to[1] = byte(here.specularRoughness);
            to[2] = byte(r[2]);
          }
          if (together || one == 1) {
            uint8_t *to = each[1].data.data() + at;
            to[0] = byte(w[0]);
            to[1] = byte(w[1]);
            to[2] = byte(here.specularRoughnessAnisotropy);
          }
        }
    }
    const int first = static_cast<int>(decoding.out.textures.size());
    for (Ph3dDecodeTexture &texture : each)
      decoding.out.textures.push_back(std::move(texture));
    made = decoding.stretched.emplace(key, first).first;
  }
  rough.texture = made->second;
  ways.texture = made->second + 1;
  material.specularRoughness = 1.0f;
  material.specularRoughnessAnisotropy = 1.0f;
}

// How strongly what is no metal mirrors, and in what colour.
void readSpecular(const tg3_material &material, Ph3dDecodeMaterial &result,
                  Decoding &decoding) {
  constexpr std::string_view kSpecular = "KHR_materials_specular";
  if (!extensionOf(material.ext, kSpecular))
    return;
  result.specularWeight =
      std::clamp(static_cast<float>(extensionNumber(material, kSpecular,
                                                    "specularFactor", 1.0)),
                 0.0f, 1.0f);
  result.specularColor = extensionColor(
      material, kSpecular, "specularColorFactor", PhColor(1.0f, 1.0f, 1.0f));
  for (const char *map : {"specularTexture", "specularColorTexture"})
    if (extensionMap(material, kSpecular, map, decoding).texture >= 0)
      PH_LOG_WARN("glTF material '{}' says with a texture how it mirrors, "
                  "which is not supported: it does alike all over",
                  result.name);
  // There a metal is as it was; OpenPBR's has a part in both. Where a texture
  // says what is metal it is meant for what is not.
  if (material.pbr_metallic_roughness.metallic_roughness_texture.index >= 0)
    return;
  const float metal = std::clamp(result.baseMetalness, 0.0f, 1.0f);
  const auto kept = [&](float value) { return std::lerp(value, 1.0f, metal); };
  result.specularWeight = kept(result.specularWeight);
  result.specularColor =
      PhColor(kept(result.specularColor.r), kept(result.specularColor.g),
              kept(result.specularColor.b), 1.0f);
}

// How far a prism parts the colours: there 20 over the Abbe number, and more
// than 1 where it is less than any glass's.
void readDispersion(const tg3_material &material, Ph3dDecodeMaterial &result) {
  const auto dispersion = static_cast<float>(
      extensionNumber(material, "KHR_materials_dispersion", "dispersion", 0.0));
  if (!(dispersion > 0.0f))
    return;
  result.transmissionDispersionScale = std::min(dispersion, 1.0f);
  result.transmissionDispersionAbbeNumber = 20.0f / std::max(dispersion, 1.0f);
}

// Light that comes out on the other side going every way: a leaf's or a
// sheet's of paper, and what has an inside (KHR_materials_volume) wax's.
void readDiffuseTransmission(const tg3_material &material,
                             Ph3dDecodeMaterial &result, Decoding &decoding) {
  constexpr std::string_view kDiffuse = "KHR_materials_diffuse_transmission";
  constexpr std::string_view kInside = "KHR_materials_volume";
  const float weight =
      std::clamp(static_cast<float>(extensionNumber(
                     material, kDiffuse, "diffuseTransmissionFactor", 0.0)),
                 0.0f, 1.0f);
  if (weight <= 0.0f)
    return;
  if (extensionMap(material, kDiffuse, "diffuseTransmissionTexture", decoding)
          .texture >= 0) {
    PH_LOG_WARN("glTF material '{}' says with a texture where light comes "
                "through, which is not supported: none does",
                result.name);
    return;
  }
  result.subsurfaceWeight = weight;
  result.subsurfaceColor =
      extensionColor(material, kDiffuse, "diffuseTransmissionColorFactor",
                     PhColor(1.0f, 1.0f, 1.0f));
  const auto thickness = static_cast<float>(
      extensionNumber(material, kInside, "thicknessFactor", 0.0));
  if (thickness <= 0.0f) {
    result.geometryThinWalled = true;
    result.subsurfaceScatterAnisotropy = 1.0f; // all of it goes on
    return;
  }
  result.geometryThickness = thickness;
  result.subsurfaceTranslucency = 1.0f;
  if (const auto depth = static_cast<float>(
          extensionNumber(material, kInside, "attenuationDistance", 0.0));
      depth > 0.0f)
    result.subsurfaceRadius = depth;
}

Ph3dDecodeMaterial translateMaterial(const tg3_material &material,
                                     Decoding &decoding) {
  Ph3dDecodeMaterial result;
  result.name = std::string(view(material.name));

  const auto &pbr = material.pbr_metallic_roughness;
  result.baseColor = PhColor(static_cast<float>(pbr.base_color_factor[0]),
                             static_cast<float>(pbr.base_color_factor[1]),
                             static_cast<float>(pbr.base_color_factor[2]),
                             static_cast<float>(pbr.base_color_factor[3]));
  result.baseMetalness = static_cast<float>(pbr.metallic_factor);
  // glTF's "roughness" is the specular lobe's, which is what OpenPBR calls
  // specular_roughness. base_diffuse_roughness is a separate parameter glTF
  // has no equivalent for, so it stays at its default.
  result.specularRoughness = static_cast<float>(pbr.roughness_factor);

  result.emissionColor =
      PhColor(static_cast<float>(material.emissive_factor[0]),
              static_cast<float>(material.emissive_factor[1]),
              static_cast<float>(material.emissive_factor[2]), 1.0f);
  // An emissive glTF material emits at its factor's own magnitude; the
  // strength extension scales that further. Either way a black factor emits
  // nothing, so the luminance follows whether there is any colour at all.
  const bool emits = result.emissionColor.r > 0.0f ||
                     result.emissionColor.g > 0.0f ||
                     result.emissionColor.b > 0.0f;
  result.emissionLuminance =
      emits ? static_cast<float>(
                  extensionNumber(material, "KHR_materials_emissive_strength",
                                  "emissiveStrength", 1.0))
            : 0.0f;

  result.specularIor = static_cast<float>(
      extensionNumber(material, "KHR_materials_ior", "ior", 1.5));
  readSpecular(material, result, decoding);
  result.coatWeight = static_cast<float>(extensionNumber(
      material, "KHR_materials_clearcoat", "clearcoatFactor", 0.0));
  if (result.coatWeight > 0.0f)
    result.coatRoughness = static_cast<float>(extensionNumber(
        material, "KHR_materials_clearcoat", "clearcoatRoughnessFactor", 0.0));

  // As with what light goes through, below: a picture of where there is a film
  // has nowhere to go.
  constexpr std::string_view kFilm = "KHR_materials_iridescence";
  if (extensionMap(material, kFilm, "iridescenceTexture", decoding).texture < 0)
    result.thinFilmWeight =
        std::clamp(static_cast<float>(extensionNumber(
                       material, kFilm, "iridescenceFactor", 0.0)),
                   0.0f, 1.0f);
  else
    PH_LOG_WARN("glTF material '{}' says with a texture where it is "
                "iridescent, which is not supported: it is not",
                result.name);
  if (result.thinFilmWeight > 0.0f) {
    // In nanometres. A picture goes from the least to the most.
    const double least =
        extensionNumber(material, kFilm, "iridescenceThicknessMinimum", 100.0);
    const double most =
        extensionNumber(material, kFilm, "iridescenceThicknessMaximum", 400.0);
    const bool varies =
        extensionMap(material, kFilm, "iridescenceThicknessTexture", decoding)
            .texture >= 0;
    result.thinFilmThickness =
        static_cast<float>((varies ? (least + most) * 0.5 : most) / 1000.0);
    result.thinFilmIor = static_cast<float>(
        extensionNumber(material, kFilm, "iridescenceIor", 1.3));
  }

  // One colour there is a weight and a colour here. What the brightest channel
  // sends is kept from what is below, which is what the weight does.
  const PhColor sheen =
      extensionColor(material, "KHR_materials_sheen", "sheenColorFactor",
                     PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  result.fuzzWeight =
      std::clamp(std::max({sheen.r, sheen.g, sheen.b}), 0.0f, 1.0f);
  if (result.fuzzWeight > 0.0f) {
    result.fuzzColor =
        PhColor(sheen.r / result.fuzzWeight, sheen.g / result.fuzzWeight,
                sheen.b / result.fuzzWeight, 1.0f);
    result.fuzzRoughness = static_cast<float>(extensionNumber(
        material, "KHR_materials_sheen", "sheenRoughnessFactor", 0.0));
  }

  // A picture of where it is seen through has nowhere to go; all of it so
  // would be wrong, too, where that says otherwise.
  constexpr std::string_view kThrough = "KHR_materials_transmission";
  constexpr std::string_view kInside = "KHR_materials_volume";
  if (extensionMap(material, kThrough, "transmissionTexture", decoding)
          .texture < 0)
    result.transmissionWeight =
        std::clamp(static_cast<float>(extensionNumber(
                       material, kThrough, "transmissionFactor", 0.0)),
                   0.0f, 1.0f);
  else
    PH_LOG_WARN("glTF material '{}' says with a texture where it is seen "
                "through, which is not supported: it is not seen through",
                result.name);
  if (result.transmissionWeight > 0.0f) {
    result.geometryThickness = static_cast<float>(
        extensionNumber(material, kInside, "thicknessFactor", 0.0));
    const auto depth = static_cast<float>(
        extensionNumber(material, kInside, "attenuationDistance", 0.0));
    // There the base colour is what light has that goes in, and what is
    // inside takes more of it. Here one colour says both, so where it has the
    // other the first is lost.
    result.transmissionColor =
        PhColor(result.baseColor.r, result.baseColor.g, result.baseColor.b);
    if (depth > 0.0f && result.geometryThickness > 0.0f) {
      result.transmissionDepth = depth;
      result.transmissionColor = extensionColor(
          material, kInside, "attenuationColor", PhColor(1.0f, 1.0f, 1.0f));
    }
  }
  readDispersion(material, result);
  readDiffuseTransmission(material, result, decoding);
  result.unlit = extensionOf(material.ext, "KHR_materials_unlit") != nullptr;

  std::array<Map, kPhPbrMaps> maps;
  const auto at = [&](PhPbrMap map) -> Map & {
    return maps[static_cast<size_t>(map)];
  };
  at(PhPbrMap::BaseColor) = mapOf(pbr.base_color_texture, decoding);
  at(PhPbrMap::Normal) = mapOf(material.normal_texture, decoding);
  at(PhPbrMap::EmissionColor) = mapOf(material.emissive_texture, decoding);
  at(PhPbrMap::MetalnessRoughness) =
      mapOf(pbr.metallic_roughness_texture, decoding);
  at(PhPbrMap::GeometryOcclusion) = mapOf(material.occlusion_texture, decoding);
  if (result.fuzzWeight > 0.0f) {
    at(PhPbrMap::FuzzColor) = extensionMap(material, "KHR_materials_sheen",
                                           "sheenColorTexture", decoding);
    at(PhPbrMap::FuzzRoughness) = extensionMap(
        material, "KHR_materials_sheen", "sheenRoughnessTexture", decoding);
  }
  if (result.coatWeight > 0.0f) {
    constexpr std::string_view kCoat = "KHR_materials_clearcoat";
    at(PhPbrMap::CoatWeight) =
        extensionMap(material, kCoat, "clearcoatTexture", decoding);
    at(PhPbrMap::CoatRoughness) =
        extensionMap(material, kCoat, "clearcoatRoughnessTexture", decoding);
    at(PhPbrMap::CoatNormal) =
        extensionMap(material, kCoat, "clearcoatNormalTexture", decoding);
  }

  const float strength = std::clamp(
      static_cast<float>(extensionNumber(material, "KHR_materials_anisotropy",
                                         "anisotropyStrength", 0.0)),
      0.0f, 1.0f);
  if (strength > 0.0f) {
    Map &ways = at(PhPbrMap::SpecularRoughnessAnisotropy);
    ways = extensionMap(material, "KHR_materials_anisotropy",
                        "anisotropyTexture", decoding);
    stretch(result, strength, at(PhPbrMap::MetalnessRoughness), ways, decoding);
    result.geometryTangentRotation =
        static_cast<float>(extensionNumber(material, "KHR_materials_anisotropy",
                                           "anisotropyRotation", 0.0) *
                           180.0 / std::numbers::pi);
  }

  result.doubleSided = material.double_sided != 0;
  // MASK is a cutout, drawn opaque: blended, a cutout's layers (hair over a
  // face) would be ordered by object rather than by depth.
  const std::string_view alphaMode = view(material.alpha_mode);
  result.transparent = alphaMode == "BLEND";
  if (alphaMode == "MASK")
    result.alphaCutoff = static_cast<float>(material.alpha_cutoff);

  result.baseColorMap = at(PhPbrMap::BaseColor).texture;
  result.normalMap = at(PhPbrMap::Normal).texture;
  result.emissionColorMap = at(PhPbrMap::EmissionColor).texture;
  result.metalnessRoughnessMap = at(PhPbrMap::MetalnessRoughness).texture;
  result.geometryOcclusionMap = at(PhPbrMap::GeometryOcclusion).texture;
  result.specularRoughnessAnisotropyMap =
      at(PhPbrMap::SpecularRoughnessAnisotropy).texture;
  result.fuzzColorMap = at(PhPbrMap::FuzzColor).texture;
  result.fuzzRoughnessMap = at(PhPbrMap::FuzzRoughness).texture;
  result.coatWeightMap = at(PhPbrMap::CoatWeight).texture;
  result.coatRoughnessMap = at(PhPbrMap::CoatRoughness).texture;
  result.coatNormalMap = at(PhPbrMap::CoatNormal).texture;

  std::vector<PhMapPlacement> placed;
  for (size_t i = 0; i < maps.size(); ++i)
    if (maps[i].texture >= 0)
      placed.push_back({static_cast<PhPbrMap>(i), maps[i].placement});
  result.place(placed);
  return result;
}

// A primitive's indices as the list its topology is drawn from: strips and
// fans unrolled, loops closed. Without indices the vertices are taken in
// order.
std::vector<uint32_t> listIndices(int32_t mode, std::vector<uint32_t> indices,
                                  uint32_t vertexCount) {
  if (indices.empty()) {
    indices.resize(vertexCount);
    for (uint32_t i = 0; i < vertexCount; ++i)
      indices[i] = i;
  }
  std::vector<uint32_t> list;
  const size_t n = indices.size();
  switch (mode) {
  case TG3_MODE_TRIANGLE_STRIP:
    for (size_t i = 0; i + 2 < n; ++i)
      if (i % 2 == 0)
        list.insert(list.end(), {indices[i], indices[i + 1], indices[i + 2]});
      else
        list.insert(list.end(), {indices[i + 1], indices[i], indices[i + 2]});
    return list;
  case TG3_MODE_TRIANGLE_FAN:
    for (size_t i = 1; i + 1 < n; ++i)
      list.insert(list.end(), {indices[0], indices[i], indices[i + 1]});
    return list;
  case TG3_MODE_LINE_STRIP:
  case TG3_MODE_LINE_LOOP:
    for (size_t i = 0; i + 1 < n; ++i)
      list.insert(list.end(), {indices[i], indices[i + 1]});
    if (mode == TG3_MODE_LINE_LOOP && n > 2)
      list.insert(list.end(), {indices[n - 1], indices[0]});
    return list;
  default:
    return indices;
  }
}

// Smooth normals, for a primitive whose file gave it none.
void computeNormals(Ph3dDecodeMesh &mesh) {
  std::vector<std::array<float, 3>> sums(mesh.vertices.size(), {0, 0, 0});
  for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
    const uint32_t corner[3] = {mesh.indices[i], mesh.indices[i + 1],
                                mesh.indices[i + 2]};
    if (corner[0] >= sums.size() || corner[1] >= sums.size() ||
        corner[2] >= sums.size())
      continue;
    const PhVector3f &p0 = mesh.vertices[corner[0]].position;
    PhVector3f face = (mesh.vertices[corner[1]].position - p0)
                          .cross(mesh.vertices[corner[2]].position - p0);
    const float length = face.length();
    if (length < 1e-7f)
      continue;
    face = face / length;
    for (uint32_t index : corner) {
      sums[index][0] += face.x();
      sums[index][1] += face.y();
      sums[index][2] += face.z();
    }
  }
  for (size_t i = 0; i < sums.size(); ++i) {
    const auto &s = sums[i];
    const float length = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    if (length > 1e-7f)
      mesh.vertices[i].normal =
          PhVector3f(s[0] / length, s[1] / length, s[2] / length);
  }
}

std::optional<Ph3dDecodePrimitive>
decodePrimitive(const tg3_model &model, const tg3_primitive &primitive) {
  if (primitive.mode == TG3_MODE_POINTS)
    return std::nullopt; // no point topology to land in
  const auto positions =
      attributeInPlace(model, attributeIndex(primitive, "POSITION"));
  if (!positions || positions->components < 3)
    return std::nullopt;
  const auto normals =
      attributeInPlace(model, attributeIndex(primitive, "NORMAL"));
  const auto texCoords =
      attributeInPlace(model, attributeIndex(primitive, "TEXCOORD_0"));
  const auto secondTexCoords =
      attributeInPlace(model, attributeIndex(primitive, "TEXCOORD_1"));
  const auto colors =
      attributeInPlace(model, attributeIndex(primitive, "COLOR_0"));

  Ph3dDecodePrimitive result;
  if (primitive.material >= 0)
    result.material = primitive.material;
  auto &mesh = result.mesh;
  const uint32_t vertexCount = static_cast<uint32_t>(positions->count);
  mesh.vertices.resize(vertexCount);
  const auto readVertex = [&](uint32_t i) {
    auto &v = mesh.vertices[i];
    v.position = PhVector3f(positions->at(i, 0, 0), positions->at(i, 1, 0),
                            positions->at(i, 2, 0));
    const bool hasNormal = normals && i < normals->count;
    v.normal = hasNormal
                   ? PhVector3f(normals->at(i, 0, 0), normals->at(i, 1, 0),
                                normals->at(i, 2, 0))
                   : PhVector3f(0.0f, 1.0f, 0.0f);
    // White when the file has no COLOR_0. The shader multiplies vertex
    // colour by the material's base colour, so seeding the vertices with the
    // base colour factor squared it -- a 0.5 material rendered at 0.25.
    v.color = colors && i < colors->count
                  ? PhColor(colors->at(i, 0, 1), colors->at(i, 1, 1),
                            colors->at(i, 2, 1), colors->at(i, 3, 1))
                  : PhColor(1.0f, 1.0f, 1.0f, 1.0f);
    v.texCoord =
        texCoords && i < texCoords->count
            ? PhVector2f(texCoords->at(i, 0, 0), texCoords->at(i, 1, 0))
            : PhVector2f(0.0f, 0.0f);
  };
  inRuns(vertexCount, [&](uint32_t first, uint32_t last) {
    for (uint32_t i = first; i < last; ++i)
      readVertex(i);
  });

  if (secondTexCoords && secondTexCoords->components >= 2 &&
      secondTexCoords->count >= vertexCount) {
    mesh.secondTexCoords.resize(vertexCount);
    for (uint32_t i = 0; i < vertexCount; ++i)
      mesh.secondTexCoords[i] = PhVector2f(secondTexCoords->at(i, 0, 0),
                                           secondTexCoords->at(i, 1, 0));
  }

  // Morph targets: an offset per vertex for the position, and for the normal
  // when the target gives one. A target without positions moves nothing.
  for (uint32_t t = 0; t < primitive.targets_count; ++t) {
    const tg3_str_int_pair *pairs = primitive.targets[t];
    const uint32_t count = primitive.target_attribute_counts[t];
    Ph3dDecodeMesh::MorphTarget target;
    const auto readOffsets = [&](std::string_view name,
                                 std::vector<PhVector3f> &into) {
      const auto offsets =
          attributeInPlace(model, attributeIndex(pairs, count, name));
      if (!offsets || offsets->components < 3 || offsets->count < vertexCount)
        return;
      into.resize(vertexCount);
      for (uint32_t i = 0; i < vertexCount; ++i)
        into[i] = PhVector3f(offsets->at(i, 0, 0), offsets->at(i, 1, 0),
                             offsets->at(i, 2, 0));
    };
    readOffsets("POSITION", target.positions);
    readOffsets("NORMAL", target.normals);
    if (target.positions.empty())
      target.positions.assign(vertexCount, PhVector3f::Zero());
    mesh.morphTargets.push_back(std::move(target));
  }

  // Skinned: four influences per vertex. Weights are normalised, as the spec
  // asks of a writer and not every writer manages.
  const auto joints =
      attributeInPlace(model, attributeIndex(primitive, "JOINTS_0"));
  const auto weights =
      attributeInPlace(model, attributeIndex(primitive, "WEIGHTS_0"));
  if (joints && weights && joints->count >= vertexCount &&
      weights->count >= vertexCount) {
    mesh.joints.resize(vertexCount);
    mesh.weights.resize(vertexCount);
    for (uint32_t i = 0; i < vertexCount; ++i) {
      PhVector4f w(weights->at(i, 0, 0), weights->at(i, 1, 0),
                   weights->at(i, 2, 0), weights->at(i, 3, 0));
      const float sum = w.x() + w.y() + w.z() + w.w();
      mesh.weights[i] =
          sum > 0.0f ? PhVector4f(w / sum) : PhVector4f(1.0f, 0, 0, 0);
      for (int c = 0; c < 4; ++c)
        mesh.joints[i][c] = static_cast<uint16_t>(joints->at(i, c, 0));
    }
  }

  std::vector<uint32_t> indices;
  if (primitive.indices >= 0) {
    const auto &accessor = model.accessors[primitive.indices];
    if (accessor.buffer_view < 0)
      return std::nullopt;
    const size_t size = tg3_component_size(accessor.component_type);
    const size_t count = static_cast<size_t>(accessor.count);
    const size_t stride = std::max<size_t>(
        size, model.buffer_views[accessor.buffer_view].byte_stride);
    const uint8_t *data =
        count ? viewBytes(model, accessor.buffer_view, accessor.byte_offset,
                          (count - 1) * stride + size)
              : nullptr;
    if (count && !data)
      return std::nullopt;
    indices.resize(count);
    inRuns(static_cast<uint32_t>(count), [&](uint32_t first, uint32_t last) {
      for (size_t i = first; i < last; ++i)
        indices[i] = readIndex(data + i * stride, accessor.component_type);
    });
  }
  const bool lines = primitive.mode == TG3_MODE_LINE ||
                     primitive.mode == TG3_MODE_LINE_STRIP ||
                     primitive.mode == TG3_MODE_LINE_LOOP;
  mesh.topology =
      lines ? Ph3dDecodeTopology::Lines : Ph3dDecodeTopology::Triangles;
  // Strips, fans and loops are unrolled into the lists the engine draws; a
  // plain list keeps its own indices, or none.
  const bool list =
      primitive.mode == TG3_MODE_TRIANGLES || primitive.mode == TG3_MODE_LINE;
  mesh.indices =
      list ? std::move(indices)
           : listIndices(primitive.mode, std::move(indices), vertexCount);

  if (!normals && !lines) {
    if (mesh.indices.empty())
      mesh.indices = listIndices(TG3_MODE_TRIANGLES, {}, vertexCount);
    computeNormals(mesh);
  }
  return result;
}

// A node's transform relative to its parent: its matrix, or else T * R * S.
Eigen::Matrix4d localMatrix(const tg3_node &node) {
  Eigen::Matrix4d result = Eigen::Matrix4d::Identity();
  if (node.has_matrix) {
    for (int i = 0; i < 16; ++i)
      result(i % 4, i / 4) = node.matrix[i]; // column major
    return result;
  }
  result.topRightCorner<3, 1>() = Eigen::Vector3d(
      node.translation[0], node.translation[1], node.translation[2]);
  result.topLeftCorner<3, 3>() =
      Eigen::Quaterniond(node.rotation[3], node.rotation[0], node.rotation[1],
                         node.rotation[2])
          .normalized()
          .toRotationMatrix() *
      Eigen::Vector3d(node.scale[0], node.scale[1], node.scale[2]).asDiagonal();
  return result;
}

// A node's transform as position, rotation and scale. A matrix is decomposed
// (the spec allows no shear in one).
void decomposeInto(const tg3_node &node, Ph3dDecodeNode &out) {
  if (!node.has_matrix) {
    out.position = PhVector3f(static_cast<float>(node.translation[0]),
                              static_cast<float>(node.translation[1]),
                              static_cast<float>(node.translation[2]));
    out.rotation = PhQuaternionf(static_cast<float>(node.rotation[3]),
                                 static_cast<float>(node.rotation[0]),
                                 static_cast<float>(node.rotation[1]),
                                 static_cast<float>(node.rotation[2]))
                       .normalized();
    out.scale = PhVector3f(static_cast<float>(node.scale[0]),
                           static_cast<float>(node.scale[1]),
                           static_cast<float>(node.scale[2]));
    return;
  }
  const PhTransformf pose(
      PhMatrix4f(Eigen::Matrix4f(localMatrix(node).cast<float>())));
  out.position = pose.position();
  out.rotation = pose.rotation();
  out.scale = pose.scale();
}

// One of the file's lights (KHR_lights_punctual). A directional one is given in
// lux and the others in candela: what falls on a surface facing them, from
// those a metre away.
Ph3dDecodeLight translateLight(const tg3_light &source) {
  using Kind = Ph3dDecodeLight::Kind;
  Ph3dDecodeLight light;
  light.name = std::string(view(source.name));
  const std::string_view type = view(source.type);
  light.kind = type == "directional" ? Kind::Directional
               : type == "spot"      ? Kind::Spot
                                     : Kind::Point;
  light.color = PhColor(static_cast<float>(source.color[0]),
                        static_cast<float>(source.color[1]),
                        static_cast<float>(source.color[2]), 1.0f);
  light.intensity = static_cast<float>(std::max(source.intensity, 0.0));
  light.isInUnits = true;
  // Without one it has no end: then to where next to nothing of it is left.
  constexpr double kNothing = 0.01;
  light.range = static_cast<float>(
      source.range > 0.0
          ? source.range
          : std::clamp(std::sqrt(light.intensity / kNothing), 1.0, 1000.0));
  if (light.kind == Kind::Spot) {
    constexpr double kDegrees = 180.0 / std::numbers::pi;
    light.spotAngle = static_cast<float>(
        std::clamp(source.spot.outer_cone_angle * kDegrees, 0.1, 89.9));
    light.innerSpotAngle =
        std::clamp(static_cast<float>(source.spot.inner_cone_angle * kDegrees),
                   0.0f, light.spotAngle);
  }
  return light;
}

// The keys of one animated property, as the decode result carries them.
std::optional<Ph3dDecodeChannel>
readChannel(const tg3_model &model, const tg3_animation &animation,
            const tg3_animation_channel &source, int node) {
  using Property = Ph3dDecodeChannel::Property;
  using Interpolation = Ph3dDecodeChannel::Interpolation;
  if (source.sampler < 0 ||
      source.sampler >= static_cast<int32_t>(animation.samplers_count))
    return std::nullopt;
  Ph3dDecodeChannel channel;
  channel.node = node;
  const std::string_view path = view(source.target.path);
  if (path == "translation")
    channel.property = Property::Position;
  else if (path == "rotation")
    channel.property = Property::Rotation;
  else if (path == "scale")
    channel.property = Property::Scale;
  else if (path == "weights")
    channel.property = Property::Weights;
  else
    return std::nullopt;
  const auto &sampler = animation.samplers[source.sampler];
  const std::string_view interpolation = view(sampler.interpolation);
  channel.interpolation = interpolation == "STEP" ? Interpolation::Step
                          : interpolation == "CUBICSPLINE"
                              ? Interpolation::CubicSpline
                              : Interpolation::Linear;
  const auto times = readAttribute(model, sampler.input);
  const auto values = readAttribute(model, sampler.output);
  const size_t perKey =
      channel.interpolation == Interpolation::CubicSpline ? 3 : 1;
  if (!times || !values || times->count == 0)
    return std::nullopt;
  // Weights are scalars, as many per key as the mesh has targets.
  const int width =
      channel.property == Property::Rotation ? 4
      : channel.property == Property::Weights
          ? static_cast<int>(values->count / (times->count * perKey))
          : 3;
  const int components = channel.property == Property::Weights ? 1 : width;
  if (width <= 0 || values->components != components ||
      values->count * components < times->count * perKey * width)
    return std::nullopt;
  channel.times = times->values;
  channel.values.assign(
      values->values.begin(),
      values->values.begin() +
          static_cast<std::ptrdiff_t>(times->count * perKey * width));
  return channel;
}

} // namespace

const char *PhGltfCodec::name() const { return "gltf"; }

const std::vector<std::string> &PhGltfCodec::extensions() const {
  static const std::vector<std::string> extensions{"glb", "gltf"};
  return extensions;
}

bool PhGltfCodec::decode(const std::string &filepath, Ph3dDecodeResult &out,
                         const Ph3dDecodeParams &params) const {
  const fs::path path = PhFilePath::fromUtf8(filepath);
  const std::vector<uint8_t> bytes = readFile(path);
  if (bytes.empty())
    return false;
  fs::path dir = path.parent_path();

  tg3_parse_options options;
  tg3_parse_options_init(&options);
  options.fs.read_file = readExternal;
  options.fs.free_file = freeExternal;
  options.fs.user_data = &dir;
  // The GLB's binary chunk is read in place: `bytes` outlives the model.
  options.borrow_input_buffers = 1;

  tinygltf3::Model owner;
  tinygltf3::ErrorStack errors;
  const tg3_error_code code = tg3_parse_auto(
      owner.get(), errors.get(), bytes.data(), bytes.size(), "", 0, &options);
  if (code != TG3_OK) {
    // The messages live in the model's arena, so they are read before it goes.
    for (uint32_t i = 0; i < errors.count(); ++i)
      if (const auto *entry = errors.entry(i);
          entry->severity == TG3_SEVERITY_ERROR)
        PH_LOG_WARN("glTF '{}': {}", filepath,
                    entry->message ? entry->message : "unreadable");
    return false;
  }
  const tg3_model &model = *owner.get();

  // An extension the file cannot be read without, which nothing here reads
  // (Draco or meshopt compression, Basis textures): what arrives is missing
  // what it encodes, so say so rather than hand back an empty model quietly.
  static constexpr std::string_view kRead[] = {
      "KHR_mesh_quantization",
      "KHR_materials_emissive_strength",
      "KHR_materials_ior",
      "KHR_materials_clearcoat",
      "KHR_materials_sheen",
      "KHR_materials_anisotropy",
      "KHR_materials_transmission",
      "KHR_materials_volume",
      "KHR_materials_iridescence",
      "KHR_materials_unlit",
      "KHR_materials_specular",
      "KHR_materials_dispersion",
      "KHR_materials_diffuse_transmission",
      "KHR_lights_punctual",
      "KHR_texture_transform",
      "EXT_texture_webp"};
  for (uint32_t i = 0; i < model.extensions_required_count; ++i)
    if (const auto name = view(model.extensions_required[i]);
        std::ranges::find(kRead, name) == std::end(kRead))
      PH_LOG_WARN("glTF '{}' requires {}, which is not supported: parts of "
                  "it will be missing",
                  filepath, name);

  out = {};

  // The file's materials, translated once. glTF already shares them by index,
  // so following that keeps one material one asset however many primitives
  // point at it.
  Decoding decoding{model, dir, out};
  // An anisotropy's are worked out anew here (stretch), from the pixels.
  bool encoded = false;
  if (const auto asked = params.find("encodedPictures"); asked != params.end())
    encoded = asked->second.toBool();
  for (uint32_t i = 0; i < model.materials_count; ++i)
    if (extensionOf(model.materials[i].ext, "KHR_materials_anisotropy"))
      encoded = false;
  decoding.readImages(encoded);
  // Every texture first, in the file's order, so one an extension names (a
  // VRM's shade map) is there too, found by the file's index.
  for (uint32_t i = 0; i < model.textures_count; ++i)
    decoding.texture(static_cast<int>(i));
  out.materials.reserve(model.materials_count);
  for (uint32_t i = 0; i < model.materials_count; ++i)
    out.materials.push_back(translateMaterial(model.materials[i], decoding));
  if (decoding.otherCoordinates)
    PH_LOG_WARN("glTF '{}' lays textures out by more than two sets of texture "
                "coordinates, of which two are read: they lie by the first",
                filepath);

  // Each mesh decoded once, in its own space; every node that draws it says so.
  std::vector<const tg3_primitive *> primitives;
  for (uint32_t m = 0; m < model.meshes_count; ++m)
    for (uint32_t i = 0; i < model.meshes[m].primitives_count; ++i)
      primitives.push_back(&model.meshes[m].primitives[i]);
  std::vector<std::optional<Ph3dDecodePrimitive>> decoded(primitives.size());
  phSideBySide(primitives.size(), [&](size_t i) {
    decoded[i] = decodePrimitive(model, *primitives[i]);
  });
  auto nextDecoded = decoded.begin();
  std::vector<std::vector<int>> meshPrimitives(model.meshes_count);
  for (uint32_t meshIndex = 0; meshIndex < model.meshes_count; ++meshIndex) {
    const auto &mesh = model.meshes[meshIndex];
    for (uint32_t i = 0; i < mesh.primitives_count; ++i)
      if (auto &primitive = *nextDecoded++) {
        primitive->mesh.name = sourceMeshName(mesh, {}, filepath);
        // The mesh names its targets and gives their weights, for every
        // primitive alike.
        const std::vector<std::string> names = morphTargetNames(mesh);
        auto &targets = primitive->mesh.morphTargets;
        for (size_t t = 0; t < targets.size(); ++t) {
          targets[t].name = t < names.size() && !names[t].empty()
                                ? names[t]
                                : "Target " + std::to_string(t);
          if (t < mesh.weights_count)
            targets[t].weight = static_cast<float>(mesh.weights[t]);
        }
        meshPrimitives[meshIndex].push_back(
            static_cast<int>(out.primitives.size()));
        out.primitives.push_back(std::move(*primitive));
      }
  }

  out.lights.reserve(model.lights_count);
  for (uint32_t i = 0; i < model.lights_count; ++i)
    out.lights.push_back(translateLight(model.lights[i]));

  // The scene's hierarchy, as it is: transforms stay on the nodes, so a part
  // moves as one, a skeleton can bend and an animation has something to turn.
  std::vector<int32_t> roots;
  const int32_t sceneIndex = model.default_scene >= 0 ? model.default_scene : 0;
  if (sceneIndex < static_cast<int32_t>(model.scenes_count)) {
    const auto &scene = model.scenes[sceneIndex];
    roots.assign(scene.nodes, scene.nodes + scene.nodes_count);
  } else {
    // No scene: every node nobody parents is a root.
    std::vector<bool> parented(model.nodes_count, false);
    for (uint32_t i = 0; i < model.nodes_count; ++i)
      for (uint32_t c = 0; c < model.nodes[i].children_count; ++c)
        parented[model.nodes[i].children[c]] = true;
    for (uint32_t i = 0; i < model.nodes_count; ++i)
      if (!parented[i])
        roots.push_back(static_cast<int32_t>(i));
  }
  // File node index -> result node index; -1 for one the scene does not use.
  std::vector<int> nodeOf(model.nodes_count, -1);
  std::function<void(int32_t, int)> add = [&](int32_t index, int parent) {
    if (index < 0 || index >= static_cast<int32_t>(model.nodes_count) ||
        nodeOf[index] >= 0)
      return; // out of range, or a cycle the spec forbids
    const auto &source = model.nodes[index];
    Ph3dDecodeNode node;
    node.name = std::string(view(source.name));
    node.parent = parent;
    decomposeInto(source, node);
    if (source.mesh >= 0 &&
        source.mesh < static_cast<int32_t>(model.meshes_count))
      node.primitives = meshPrimitives[source.mesh];
    if (source.light >= 0 &&
        source.light < static_cast<int32_t>(out.lights.size()))
      node.light = source.light;
    node.skin = source.skin;
    node.source = index;
    const int self = static_cast<int>(out.nodes.size());
    nodeOf[index] = self;
    out.nodes.push_back(std::move(node));
    for (uint32_t c = 0; c < source.children_count; ++c)
      add(source.children[c], self);
  };
  for (int32_t root : roots)
    add(root, -1);

  // Skins name their joints by file node; a skin with a joint outside the
  // scene cannot pose, and its meshes are drawn unskinned.
  std::vector<int> skinOf(model.skins_count, -1);
  for (uint32_t i = 0; i < model.skins_count; ++i) {
    const auto &source = model.skins[i];
    Ph3dDecodeSkin skin;
    skin.name = std::string(view(source.name));
    bool whole = true;
    for (uint32_t j = 0; j < source.joints_count; ++j) {
      const int32_t joint = source.joints[j];
      const int node =
          joint >= 0 && joint < static_cast<int32_t>(model.nodes_count)
              ? nodeOf[joint]
              : -1;
      whole = whole && node >= 0;
      skin.joints.push_back(node);
    }
    const auto matrices = readAttribute(model, source.inverse_bind_matrices);
    for (uint32_t j = 0; j < source.joints_count; ++j) {
      PhMatrix4f matrix = PhMatrix4f::Identity();
      if (matrices && matrices->components == 16 && j < matrices->count)
        for (int e = 0; e < 16; ++e)
          matrix.toEigen()(e % 4, e / 4) = matrices->at(j, e, 0); // columns
      skin.inverseBindMatrices.push_back(matrix);
    }
    if (!whole) {
      PH_LOG_WARN("glTF '{}': skin {} has a joint outside the scene; its "
                  "meshes are drawn unskinned",
                  filepath, i);
      continue;
    }
    skinOf[i] = static_cast<int>(out.skins.size());
    out.skins.push_back(std::move(skin));
  }
  for (auto &node : out.nodes)
    node.skin = node.skin >= 0 && node.skin < static_cast<int>(skinOf.size())
                    ? skinOf[node.skin]
                    : -1;

  for (uint32_t i = 0; i < model.animations_count; ++i) {
    const auto &source = model.animations[i];
    Ph3dDecodeAnimation animation;
    animation.name = std::string(view(source.name));
    for (uint32_t c = 0; c < source.channels_count; ++c) {
      const auto &channel = source.channels[c];
      const int32_t target = channel.target.node;
      if (target < 0 || target >= static_cast<int32_t>(model.nodes_count) ||
          nodeOf[target] < 0)
        continue;
      if (auto read = readChannel(model, source, channel, nodeOf[target]))
        animation.channels.push_back(std::move(*read));
    }
    if (!animation.channels.empty())
      out.animations.push_back(std::move(animation));
  }

  // A file whose meshes no node places still has something to show: no
  // hierarchy, and every primitive in model space. One without any may be all
  // lights.
  if ((!out.primitives.empty() || out.lights.empty()) &&
      std::ranges::none_of(out.nodes, [](const Ph3dDecodeNode &node) {
        return !node.primitives.empty();
      })) {
    out.nodes.clear();
    out.skins.clear();
    out.animations.clear();
  }

  ph3dMirrorDepth(out); // glTF is right handed, Y up
  return true;
}

PH_REGISTRATION {
  PhType<PhGltfCodec>("GltfCodec")
      .module("Codec")
      .constructor<>()
      .base<Ph3dCodecInterface>();
}

std::vector<Ph3dCompanionFile>
PhGltfCodec::companionsOf(const std::string &filepath) const {
  std::vector<Ph3dCompanionFile> found;
  const fs::path file = PhFilePath::fromUtf8(filepath);
  const std::vector<uint8_t> bytes = readFile(file);
  // A .glb has a header before its JSON, and most often all it needs.
  std::string_view text(reinterpret_cast<const char *>(bytes.data()),
                        bytes.size());
  if (text.starts_with("glTF")) {
    uint32_t length = 0;
    if (text.size() < 20)
      return found;
    std::memcpy(&length, text.data() + 12, sizeof(length));
    text = text.substr(20, length);
  }
  bool isRead = false;
  const PhArchive model = PhArchive::fromJson(text, &isRead);
  if (!isRead || !model.isObject())
    return found;
  std::set<std::string> seen;
  for (const char *list : {"buffers", "images"}) {
    if (!model[list].isArray())
      continue;
    for (const PhArchive &each : model[list].elements()) {
      const std::string uri = each.value("uri", std::string());
      if (uri.empty() || uri.starts_with("data:"))
        continue;
      const fs::path place =
          PhFilePath::fromUtf8(percentDecode(uri)).lexically_normal();
      const fs::path path = file.parent_path() / place;
      std::error_code failed;
      if (!fs::is_regular_file(path, failed) ||
          !seen.insert(PhFilePath::toUtf8(place)).second)
        continue;
      const bool isWithin = place.is_relative() && *place.begin() != "..";
      found.push_back({PhFilePath::toUtf8(path),
                       isWithin ? PhFilePath::toUtf8(place) : std::string()});
    }
  }
  return found;
}
