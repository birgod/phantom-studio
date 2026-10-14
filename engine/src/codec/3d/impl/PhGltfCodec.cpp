#include "impl/PhGltfCodec.hpp"
#include "PhCodecs.hpp"
#include "PhFilePath.hpp"
#include <PhReflection.hpp>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include <Eigen/Dense>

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

PhTextureWrap gltfWrap(int mode) {
  switch (mode) {
  case TINYGLTF_TEXTURE_WRAP_CLAMP_TO_EDGE:
    return PhTextureWrap::ClampToEdge;
  case TINYGLTF_TEXTURE_WRAP_MIRRORED_REPEAT:
    return PhTextureWrap::MirroredRepeat;
  default:
    return PhTextureWrap::Repeat;
  }
}

// The mipmap half of a minification filter says how levels blend, not how a
// level is read, so only the base filter carries over. Unset (-1) is linear.
PhTextureFilter gltfFilter(int filter) {
  switch (filter) {
  case TINYGLTF_TEXTURE_FILTER_NEAREST:
  case TINYGLTF_TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST:
  case TINYGLTF_TEXTURE_FILTER_NEAREST_MIPMAP_LINEAR:
    return PhTextureFilter::Nearest;
  default:
    return PhTextureFilter::Linear;
  }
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
  // The sampler belongs to the texture, not the image: one image under two
  // samplers is two textures here too, keyed by the texture index above.
  if (texture.sampler >= 0 &&
      texture.sampler < static_cast<int>(model.samplers.size())) {
    const auto &sampler = model.samplers[texture.sampler];
    entry.wrapU = gltfWrap(sampler.wrapS);
    entry.wrapV = gltfWrap(sampler.wrapT);
    entry.minFilter = gltfFilter(sampler.minFilter);
    entry.magFilter = gltfFilter(sampler.magFilter);
  }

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

// A node's transform relative to its parent: its matrix, or else T * R * S.
Eigen::Matrix4d localMatrix(const tinygltf::Node &node) {
  Eigen::Matrix4d result = Eigen::Matrix4d::Identity();
  if (node.matrix.size() == 16) {
    for (int i = 0; i < 16; ++i)
      result(i % 4, i / 4) = node.matrix[i]; // column major
    return result;
  }
  if (node.translation.size() == 3)
    result.topRightCorner<3, 1>() = Eigen::Vector3d(
        node.translation[0], node.translation[1], node.translation[2]);
  Eigen::Matrix3d linear = Eigen::Matrix3d::Identity();
  if (node.rotation.size() == 4)
    linear = Eigen::Quaterniond(node.rotation[3], node.rotation[0],
                                node.rotation[1], node.rotation[2])
                 .normalized()
                 .toRotationMatrix();
  if (node.scale.size() == 3)
    linear = linear * Eigen::Vector3d(node.scale[0], node.scale[1],
                                      node.scale[2])
                          .asDiagonal();
  result.topLeftCorner<3, 3>() = linear;
  return result;
}

// A primitive moved from its mesh's space to where its node puts it. Normals
// take the inverse transpose, and a mirroring transform rewinds.
Ph3dDecodePrimitive placed(Ph3dDecodePrimitive primitive,
                           const Eigen::Matrix4d &toWorld) {
  if (toWorld.isIdentity())
    return primitive;
  const Eigen::Matrix3d linear = toWorld.topLeftCorner<3, 3>();
  const Eigen::Matrix3d normalMatrix = linear.inverse().transpose();
  for (auto &vertex : primitive.mesh.vertices) {
    const Eigen::Vector4d p =
        toWorld * Eigen::Vector4d(vertex.position.x(), vertex.position.y(),
                                  vertex.position.z(), 1.0);
    vertex.position = PhVector3f(static_cast<float>(p.x()),
                                 static_cast<float>(p.y()),
                                 static_cast<float>(p.z()));
    Eigen::Vector3d n =
        normalMatrix * Eigen::Vector3d(vertex.normal.x(), vertex.normal.y(),
                                       vertex.normal.z());
    if (n.squaredNorm() > 1e-24)
      n.normalize();
    vertex.normal = PhVector3f(static_cast<float>(n.x()),
                               static_cast<float>(n.y()),
                               static_cast<float>(n.z()));
  }
  if (linear.determinant() < 0.0)
    ph3dRewind(primitive.mesh);
  return primitive;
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

  // Each mesh decoded once, in its own space; the nodes place it below.
  std::vector<std::vector<Ph3dDecodePrimitive>> meshPrimitives(
      model.meshes.size());
  for (size_t meshIndex = 0; meshIndex < model.meshes.size(); ++meshIndex) {
    const auto &gltfMesh = model.meshes[meshIndex];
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
      primitiveData.mesh.name = sourceMeshName(gltfMesh, {}, filepath);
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

      meshPrimitives[meshIndex].push_back(std::move(primitiveData));
    }
  }

  // Where the scene's nodes put each mesh. The result has no hierarchy, so
  // the transforms are baked in -- without them a model built from placed
  // parts landed with every part at the origin. A mesh used by two nodes is
  // there twice.
  std::vector<int> roots;
  const int sceneIndex = model.defaultScene >= 0 ? model.defaultScene : 0;
  if (sceneIndex < static_cast<int>(model.scenes.size())) {
    roots = model.scenes[static_cast<size_t>(sceneIndex)].nodes;
  } else {
    // No scene: every node nobody parents is a root.
    std::vector<bool> parented(model.nodes.size(), false);
    for (const auto &node : model.nodes)
      for (int child : node.children)
        if (child >= 0 && child < static_cast<int>(parented.size()))
          parented[static_cast<size_t>(child)] = true;
    for (size_t i = 0; i < parented.size(); ++i)
      if (!parented[i])
        roots.push_back(static_cast<int>(i));
  }
  std::vector<bool> visited(model.nodes.size(), false);
  std::function<void(int, const Eigen::Matrix4d &)> place =
      [&](int index, const Eigen::Matrix4d &parentToWorld) {
        if (index < 0 || index >= static_cast<int>(model.nodes.size()) ||
            visited[static_cast<size_t>(index)])
          return; // out of range, or a cycle the spec forbids
        visited[static_cast<size_t>(index)] = true;
        const auto &node = model.nodes[static_cast<size_t>(index)];
        const Eigen::Matrix4d toWorld = parentToWorld * localMatrix(node);
        if (node.mesh >= 0 &&
            node.mesh < static_cast<int>(meshPrimitives.size()))
          for (const auto &primitive :
               meshPrimitives[static_cast<size_t>(node.mesh)]) {
            Ph3dDecodePrimitive instance = placed(primitive, toWorld);
            instance.mesh.name = sourceMeshName(
                model.meshes[static_cast<size_t>(node.mesh)], node.name,
                filepath);
            out.primitives.push_back(std::move(instance));
          }
        for (int child : node.children)
          place(child, toWorld);
        visited[static_cast<size_t>(index)] = false;
      };
  for (int root : roots)
    place(root, Eigen::Matrix4d::Identity());

  // A file whose meshes no node places still has something to show.
  if (out.primitives.empty())
    for (auto &primitives : meshPrimitives)
      for (auto &primitive : primitives)
        out.primitives.push_back(std::move(primitive));

  ph3dMirrorDepth(out); // glTF is right handed, Y up
  return true;
}

PH_REGISTRATION {
  PhType<PhGltfCodec>("GltfCodec")
      .module("Codec")
      .constructor<>()
      .base_class<Ph3dCodecInterface>();
}
