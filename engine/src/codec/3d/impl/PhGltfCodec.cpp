#include "impl/PhGltfCodec.hpp"
#include "PhImageCodecRegistry.hpp"
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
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
  auto *codecRegistry = PhImageCodecRegistry::instance();
  if (!codecRegistry) {
    if (err) {
      *err = "PhImageCodecRegistry not available";
    }
    return false;
  }

  constexpr size_t headerBytes = 16;
  auto headerSize = std::min(static_cast<size_t>(size), headerBytes);
  auto *codec = codecRegistry->findCodec(
      reinterpret_cast<const uint8_t *>(bytes), headerSize, nullptr);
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
  auto name = std::filesystem::path(filepath).stem().string();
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

std::string sourceMaterialName(const tinygltf::Material &material) {
  return material.name;
}

std::string sourceTextureName(const tinygltf::Texture &texture,
                              const tinygltf::Image &image) {
  if (!image.name.empty()) {
    return image.name;
  }
  return texture.name;
}

} // namespace

const char *PhGltfCodec::name() const { return "gltf"; }

bool PhGltfCodec::canDecode(const char *ext) const {
  if (!ext) {
    return false;
  }
  return std::string(ext) == "gltf" || std::string(ext) == "glb";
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

  if (!warn.empty()) {
    std::cout << "PhGltfCodec warning: " << warn << std::endl;
  }
  if (!err.empty()) {
    std::cerr << "PhGltfCodec error: " << err << std::endl;
  }
  if (!ret) {
    std::cerr << "PhGltfCodec: failed to load: " << filepath << std::endl;
    return false;
  }

  out.primitives.clear();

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
      if (posIt == primitive.attributes.end()) {
        std::cerr << "PhGltfCodec: mesh has no POSITION, skipping" << std::endl;
        continue;
      }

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

      float defaultColor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
      if (primitive.material >= 0 &&
          primitive.material < static_cast<int>(model.materials.size())) {
        const auto &mat = model.materials[primitive.material];
        primitiveData.materialName = sourceMaterialName(mat);
        if (mat.pbrMetallicRoughness.baseColorFactor.size() == 4) {
          for (int i = 0; i < 4; ++i) {
            defaultColor[i] =
                static_cast<float>(mat.pbrMetallicRoughness.baseColorFactor[i]);
          }
        }
      }

      uint32_t vertexCount = static_cast<uint32_t>(posAccessor.count);
      primitiveData.baseColor = PhColor(defaultColor[0], defaultColor[1],
                                        defaultColor[2], defaultColor[3]);
      primitiveData.mesh.vertices.resize(vertexCount);

      for (uint32_t i = 0; i < vertexCount; ++i) {
        auto &v = primitiveData.mesh.vertices[i];
        v.position = PhVector3f(positions[i * 3 + 0], positions[i * 3 + 1],
                                positions[i * 3 + 2]);
        v.normal = normals ? PhVector3f(normals[i * 3 + 0], normals[i * 3 + 1],
                                        normals[i * 3 + 2])
                           : PhVector3f(0.0f, 1.0f, 0.0f);
        v.color = colors ? PhColor(colors[i * 4 + 0], colors[i * 4 + 1],
                                   colors[i * 4 + 2], colors[i * 4 + 3])
                         : PhColor(defaultColor[0], defaultColor[1],
                                   defaultColor[2], defaultColor[3]);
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

      // Load texture from material
      if (primitive.material >= 0 &&
          primitive.material < static_cast<int>(model.materials.size())) {
        const auto &mat = model.materials[primitive.material];
        const auto &pbr = mat.pbrMetallicRoughness;

        if (pbr.baseColorTexture.index >= 0 &&
            pbr.baseColorTexture.index <
                static_cast<int>(model.textures.size())) {
          const auto &tex = model.textures[pbr.baseColorTexture.index];
          if (tex.source >= 0 &&
              tex.source < static_cast<int>(model.images.size())) {
            const auto &img = model.images[tex.source];
            if (!img.image.empty()) {
              primitiveData.hasTexture = true;
              primitiveData.texture.name = sourceTextureName(tex, img);
              primitiveData.texture.width = img.width;
              primitiveData.texture.height = img.height;
              primitiveData.texture.channels = img.component;
              primitiveData.texture.data = PhByteArray(
                  reinterpret_cast<const uint8_t *>(img.image.data()),
                  img.image.size());
            }
          }
        }
      }

      out.primitives.push_back(std::move(primitiveData));
    }
  }

  std::cout << "PhGltfCodec: loaded " << filepath << " ("
            << out.primitives.size() << " primitives)" << std::endl;
  return true;
}
