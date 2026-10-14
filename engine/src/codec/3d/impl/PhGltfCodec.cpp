#include "impl/PhGltfCodec.hpp"
#include "PhCodecs.hpp"
#include "PhFilePath.hpp"
#include <PhReflection.hpp>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>

#define TINYGLTF_IMPLEMENTATION
#define TINYGLTF_NO_INCLUDE_STB_IMAGE
#define TINYGLTF_NO_INCLUDE_STB_IMAGE_WRITE
#include <tiny_gltf.h>

namespace {

bool loadImageData(tinygltf::Image *image, const int /*image_idx*/,
                   std::string *err, std::string * /*warn*/, int /*req_width*/,
                   int /*req_height*/, const unsigned char *bytes, int size,
                   void * /*user_data*/) {
  constexpr size_t headerBytes = 16;
  const auto headerSize = std::min(static_cast<size_t>(size), headerBytes);
  auto *codec = PhImageCodecs().findIf([&](const PhImageCodecInterface &c) {
    return c.canDecode(reinterpret_cast<const uint8_t *>(bytes), headerSize,
                       nullptr);
  });
  if (!codec) {
    if (err) {
      *err = "No image codec found for embedded texture";
    }
    return false;
  }

  PhImageDecodeResult result;
  if (!codec->decode(reinterpret_cast<const uint8_t *>(bytes),
                     static_cast<size_t>(size), result)) {
    if (err) {
      *err = "Failed to decode embedded image";
    }
    return false;
  }

  image->width = result.width;
  image->height = result.height;
  image->component = result.channels;
  image->bits = 8;
  image->pixel_type = TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE;
  image->image.resize(result.data.size());
  std::memcpy(image->image.data(), result.data.data(), result.data.size());
  return true;
}

} // namespace

namespace {

std::string fallbackMeshName(const std::string &filepath) {
  auto name = PhFilePath::toUtf8(PhFilePath::fromUtf8(filepath).stem());
  return name.empty() ? filepath : name;
}

std::string sourceMeshName(const tinygltf::Mesh &mesh,
                           const std::string &nodeName,
                           const std::string &filepath) {
  if (!mesh.name.empty()) {
    return mesh.name;
  }
  return nodeName.empty() ? fallbackMeshName(filepath) : nodeName;
}

std::string sourceTextureName(const tinygltf::Texture &texture,
                              const tinygltf::Image &image) {
  if (!image.name.empty()) {
    return image.name;
  }
  return texture.name;
}

// Copy a glTF texture into the result's shared table, once. glTF already
// indexes its textures, so the same index always yields the same entry -- the
// map is what turns "used by five materials" into one copy.
int takeTexture(const tinygltf::Model &model, int textureIndex,
                Ph3dDecodeResult &out, std::unordered_map<int, int> &seen) {
  if (textureIndex < 0 ||
      textureIndex >= static_cast<int>(model.textures.size()))
    return -1;
  if (auto it = seen.find(textureIndex); it != seen.end())
    return it->second;

  const auto &texture = model.textures[textureIndex];
  if (texture.source < 0 ||
      texture.source >= static_cast<int>(model.images.size()))
    return -1;
  const auto &image = model.images[texture.source];
  if (image.image.empty())
    return -1;

  Ph3dDecodeTexture entry;
  entry.name = sourceTextureName(texture, image);
  entry.width = image.width;
  entry.height = image.height;
  entry.channels = image.component;
  entry.data =
      PhByteArray(reinterpret_cast<const uint8_t *>(image.image.data()),
                  image.image.size());

  const int index = static_cast<int>(out.textures.size());
  out.textures.push_back(std::move(entry));
  seen.emplace(textureIndex, index);
  return index;
}

// A number from a glTF extension's JSON, or the fallback when the extension is
// absent or does not carry it.
double extensionNumber(const tinygltf::Material &material,
                       const char *extension, const char *field,
                       double fallback) {
  auto ext = material.extensions.find(extension);
  if (ext == material.extensions.end() || !ext->second.Has(field))
    return fallback;
  const auto &value = ext->second.Get(field);
  return value.IsNumber() ? value.GetNumberAsDouble() : fallback;
}

Ph3dDecodeMaterial translateMaterial(const tinygltf::Model &model,
                                     const tinygltf::Material &material,
                                     Ph3dDecodeResult &out,
                                     std::unordered_map<int, int> &seen) {
  Ph3dDecodeMaterial result;
  result.name = material.name;

  const auto &pbr = material.pbrMetallicRoughness;
  if (pbr.baseColorFactor.size() == 4)
    result.baseColor = PhColor(static_cast<float>(pbr.baseColorFactor[0]),
                               static_cast<float>(pbr.baseColorFactor[1]),
                               static_cast<float>(pbr.baseColorFactor[2]),
                               static_cast<float>(pbr.baseColorFactor[3]));
  result.baseMetalness = static_cast<float>(pbr.metallicFactor);
  // glTF's "roughness" is the specular lobe's, which is what OpenPBR calls
  // specular_roughness. base_diffuse_roughness is a separate parameter glTF
  // has no equivalent for, so it stays at its default.
  result.specularRoughness = static_cast<float>(pbr.roughnessFactor);

  if (material.emissiveFactor.size() == 3)
    result.emissionColor =
        PhColor(static_cast<float>(material.emissiveFactor[0]),
                static_cast<float>(material.emissiveFactor[1]),
                static_cast<float>(material.emissiveFactor[2]), 1.0f);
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
  result.coatWeight = static_cast<float>(extensionNumber(
      material, "KHR_materials_clearcoat", "clearcoatFactor", 0.0));
  result.coatRoughness = static_cast<float>(extensionNumber(
      material, "KHR_materials_clearcoat", "clearcoatRoughnessFactor", 0.1));

  result.doubleSided = material.doubleSided;
  // MASK is a cutout, which the engine also draws in the transparent pass:
  // both need the alpha to survive as far as the blend.
  result.transparent =
      material.alphaMode == "BLEND" || material.alphaMode == "MASK";

  result.baseColorMap =
      takeTexture(model, pbr.baseColorTexture.index, out, seen);
  result.metalnessRoughnessMap =
      takeTexture(model, pbr.metallicRoughnessTexture.index, out, seen);
  result.normalMap =
      takeTexture(model, material.normalTexture.index, out, seen);
  result.geometryOcclusionMap =
      takeTexture(model, material.occlusionTexture.index, out, seen);
  result.emissionColorMap =
      takeTexture(model, material.emissiveTexture.index, out, seen);
  return result;
}

} // namespace

const char *PhGltfCodec::name() const { return "gltf"; }

const std::vector<std::string> &PhGltfCodec::extensions() const {
  static const std::vector<std::string> extensions{"glb", "gltf"};
  return extensions;
}

bool PhGltfCodec::decode(const std::string &filepath, Ph3dDecodeResult &out,
                         const Ph3dDecodeParams & /*params*/) const {
  tinygltf::TinyGLTF loader;
  tinygltf::Model model;
  std::string err;
  std::string warn;

  loader.SetImageLoader(loadImageData, nullptr);

  bool ret = false;
  if (filepath.size() >= 4 && filepath.substr(filepath.size() - 4) == ".glb") {
    ret = loader.LoadBinaryFromFile(&model, &err, &warn, filepath);
  } else {
    ret = loader.LoadASCIIFromFile(&model, &err, &warn, filepath);
  }

  if (!ret)
    return false;

  out.textures.clear();
  out.materials.clear();
  out.primitives.clear();

  // The file's materials, translated once. glTF already shares them by index,
  // so following that keeps one material one asset however many primitives
  // point at it.
  std::unordered_map<int, int> textureIndices;
  out.materials.reserve(model.materials.size());
  for (const auto &material : model.materials)
    out.materials.push_back(
        translateMaterial(model, material, out, textureIndices));

  std::unordered_map<int, std::string> meshNodeNames;
  for (const auto &node : model.nodes) {
    if (node.mesh >= 0 && !node.name.empty()) {
      meshNodeNames.emplace(node.mesh, node.name);
    }
  }

  for (size_t meshIndex = 0; meshIndex < model.meshes.size(); ++meshIndex) {
    const auto &gltfMesh = model.meshes[meshIndex];
    auto nodeNameIt = meshNodeNames.find(static_cast<int>(meshIndex));
    const std::string nodeName =
        nodeNameIt != meshNodeNames.end() ? nodeNameIt->second : std::string();
    for (const auto &primitive : gltfMesh.primitives) {
      auto posIt = primitive.attributes.find("POSITION");
      if (posIt == primitive.attributes.end())
        continue;

      const auto &posAccessor = model.accessors[posIt->second];
      const auto &posView = model.bufferViews[posAccessor.bufferView];
      const auto &posBuf = model.buffers[posView.buffer];
      const float *positions = reinterpret_cast<const float *>(
          &posBuf.data[posView.byteOffset + posAccessor.byteOffset]);

      const float *normals = nullptr;
      auto normIt = primitive.attributes.find("NORMAL");
      if (normIt != primitive.attributes.end()) {
        const auto &acc = model.accessors[normIt->second];
        const auto &view = model.bufferViews[acc.bufferView];
        normals = reinterpret_cast<const float *>(
            &model.buffers[view.buffer].data[view.byteOffset + acc.byteOffset]);
      }

      const float *texCoords = nullptr;
      auto texIt = primitive.attributes.find("TEXCOORD_0");
      if (texIt != primitive.attributes.end()) {
        const auto &acc = model.accessors[texIt->second];
        const auto &view = model.bufferViews[acc.bufferView];
        texCoords = reinterpret_cast<const float *>(
            &model.buffers[view.buffer].data[view.byteOffset + acc.byteOffset]);
      }

      const float *colors = nullptr;
      auto colorIt = primitive.attributes.find("COLOR_0");
      if (colorIt != primitive.attributes.end()) {
        const auto &acc = model.accessors[colorIt->second];
        const auto &view = model.bufferViews[acc.bufferView];
        colors = reinterpret_cast<const float *>(
            &model.buffers[view.buffer].data[view.byteOffset + acc.byteOffset]);
      }

      Ph3dDecodePrimitive primitiveData;
      primitiveData.mesh.name = sourceMeshName(gltfMesh, nodeName, filepath);
      if (primitive.material >= 0 &&
          primitive.material < static_cast<int>(out.materials.size()))
        primitiveData.material = primitive.material;

      uint32_t vertexCount = static_cast<uint32_t>(posAccessor.count);
      primitiveData.mesh.vertices.resize(vertexCount);

      for (uint32_t i = 0; i < vertexCount; ++i) {
        auto &v = primitiveData.mesh.vertices[i];
        v.position = PhVector3f(positions[i * 3 + 0], positions[i * 3 + 1],
                                positions[i * 3 + 2]);
        v.normal = normals ? PhVector3f(normals[i * 3 + 0], normals[i * 3 + 1],
                                        normals[i * 3 + 2])
                           : PhVector3f(0.0f, 1.0f, 0.0f);
        // White when the file has no COLOR_0. The shader multiplies vertex
        // colour by the material's base colour, so seeding the vertices with
        // the base colour factor squared it -- a 0.5 material rendered at 0.25.
        v.color = colors ? PhColor(colors[i * 4 + 0], colors[i * 4 + 1],
                                   colors[i * 4 + 2], colors[i * 4 + 3])
                         : PhColor(1.0f, 1.0f, 1.0f, 1.0f);
        v.texCoord =
            texCoords ? PhVector2f(texCoords[i * 2 + 0], texCoords[i * 2 + 1])
                      : PhVector2f(0.0f, 0.0f);
      }

      if (primitive.indices >= 0) {
        const auto &idxAcc = model.accessors[primitive.indices];
        const auto &idxView = model.bufferViews[idxAcc.bufferView];
        const uint8_t *idxData =
            &model.buffers[idxView.buffer]
                 .data[idxView.byteOffset + idxAcc.byteOffset];
        uint32_t indexCount = static_cast<uint32_t>(idxAcc.count);
        primitiveData.mesh.indices.resize(indexCount);

        if (idxAcc.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT) {
          const auto *src = reinterpret_cast<const uint32_t *>(idxData);
          for (uint32_t i = 0; i < indexCount; ++i) {
            primitiveData.mesh.indices[i] = src[i];
          }
        } else if (idxAcc.componentType ==
                   TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) {
          const auto *src = reinterpret_cast<const uint16_t *>(idxData);
          for (uint32_t i = 0; i < indexCount; ++i) {
            primitiveData.mesh.indices[i] = src[i];
          }
        } else if (idxAcc.componentType ==
                   TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE) {
          for (uint32_t i = 0; i < indexCount; ++i) {
            primitiveData.mesh.indices[i] = idxData[i];
          }
        }
      }

      // Recompute smooth normals when NORMAL attribute is absent.
      if (normals == nullptr && vertexCount >= 3) {
        std::vector<std::array<float, 3>> accumN(vertexCount,
                                                 {0.0f, 0.0f, 0.0f});

        auto addFaceNormal = [&](uint32_t i0, uint32_t i1, uint32_t i2) {
          if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount)
            return;
          const PhVector3f &p0 = primitiveData.mesh.vertices[i0].position;
          const PhVector3f &p1 = primitiveData.mesh.vertices[i1].position;
          const PhVector3f &p2 = primitiveData.mesh.vertices[i2].position;
          PhVector3f fn = (p1 - p0).cross(p2 - p0);
          float len = fn.length();
          if (len < 1e-7f)
            return;
          fn = fn / len;
          for (uint32_t idx : {i0, i1, i2}) {
            accumN[idx][0] += fn.x();
            accumN[idx][1] += fn.y();
            accumN[idx][2] += fn.z();
          }
        };

        if (!primitiveData.mesh.indices.empty()) {
          for (size_t i = 0; i + 2 < primitiveData.mesh.indices.size(); i += 3)
            addFaceNormal(primitiveData.mesh.indices[i],
                          primitiveData.mesh.indices[i + 1],
                          primitiveData.mesh.indices[i + 2]);
        } else {
          for (uint32_t i = 0; i + 2 < vertexCount; i += 3)
            addFaceNormal(i, i + 1, i + 2);
        }

        for (uint32_t i = 0; i < vertexCount; ++i) {
          const auto &a = accumN[i];
          float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
          if (l > 1e-7f)
            primitiveData.mesh.vertices[i].normal =
                PhVector3f(a[0] / l, a[1] / l, a[2] / l);
        }
      }

      out.primitives.push_back(std::move(primitiveData));
    }
  }

  ph3dMirrorDepth(out); // glTF is right handed, Y up
  return true;
}

PH_REGISTRATION {
  PhType<PhGltfCodec>("GltfCodec")
      .module("Codec")
      .constructor<>()
      .base_class<Ph3dCodecInterface>();
}
