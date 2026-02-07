#include "PhModel.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGraphicsServer.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhReflection.hpp"
#include <iostream>

#define TINYGLTF_IMPLEMENTATION
#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#define TINYGLTF_NO_INCLUDE_STB_IMAGE
#define TINYGLTF_NO_INCLUDE_STB_IMAGE_WRITE
#include <tiny_gltf.h>

// 空の画像ローダーコールback（画像を使用しない）
static bool LoadImageData(tinygltf::Image *image, const int image_idx,
                          std::string *err, std::string *warn, int req_width,
                          int req_height, const unsigned char *bytes, int size,
                          void *user_data) {
  // 画像データは無視
  return true;
}

struct PhModel::Impl {
  std::vector<Mesh> meshes;
  bool loaded = false;
  bool gpuReady = false;
};

PhModel::PhModel() : _impl(std::make_unique<Impl>()) {}

PhModel::~PhModel() { stop(); }

void PhModel::start() {
  if (isStarted()) {
    return;
  }

  // GPUリソースを自動的に作成
  if (_impl->loaded && !_impl->gpuReady) {
    auto *engine = &PhEngine::getInstance();
    auto *gs = engine->getServer<PhGraphicsServer>();
    if (gs && gs->getDevice()) {
      auto *device = gs->getDevice();

      // Create GPU buffers for each mesh
      for (auto &mesh : _impl->meshes) {
        if (!mesh.vertexData.empty() && !mesh.vertexBuffer) {
          // Create vertex buffer
          mesh.vertexBuffer = device->newBuffer();
          mesh.vertexBuffer->setType(PhGpuBufferType::Vertex);
          mesh.vertexBuffer->setUsage(PhGpuBufferUsage::Static);
          mesh.vertexBuffer->setSize(mesh.vertexData.size());
          if (mesh.vertexBuffer->create()) {
            mesh.vertexBuffer->update(mesh.vertexData, 0);
          } else {
            std::cerr << "Error: Failed to create vertex buffer for mesh."
                      << std::endl;
          }
        }

        if (!mesh.indexData.empty() && !mesh.indexBuffer) {
          // Create index buffer
          mesh.indexBuffer = device->newBuffer();
          mesh.indexBuffer->setType(PhGpuBufferType::Index);
          mesh.indexBuffer->setUsage(PhGpuBufferUsage::Static);
          mesh.indexBuffer->setSize(mesh.indexData.size());
          if (mesh.indexBuffer->create()) {
            mesh.indexBuffer->update(mesh.indexData, 0);
          } else {
            std::cerr << "Error: Failed to create index buffer for mesh."
                      << std::endl;
          }
        }
      }

      _impl->gpuReady = true;
    }
  }

  setStarted(true);
}

void PhModel::stop() {
  if (!isStarted()) {
    return;
  }

  // GPUリソースを破棄
  for (auto &mesh : _impl->meshes) {
    if (mesh.vertexBuffer) {
      mesh.vertexBuffer->destroy();
      mesh.vertexBuffer.reset();
    }
    if (mesh.indexBuffer) {
      mesh.indexBuffer->destroy();
      mesh.indexBuffer.reset();
    }
  }

  _impl->gpuReady = false;
  setStarted(false);
}

void PhModel::update(double deltaTime) {
  // 今のところ特に更新処理なし
}

bool PhModel::loadFromFile(const std::string &filepath) {
  tinygltf::TinyGLTF loader;
  tinygltf::Model model;
  std::string err;
  std::string warn;

  // 空の画像ローダーを設定
  loader.SetImageLoader(LoadImageData, nullptr);

  bool ret = false;

  // ファイル拡張子を確認してASCII(.gltf)かバイナリ(.glb)か判定
  if (filepath.find(".glb") != std::string::npos) {
    ret = loader.LoadBinaryFromFile(&model, &err, &warn, filepath);
  } else {
    ret = loader.LoadASCIIFromFile(&model, &err, &warn, filepath);
  }

  if (!warn.empty()) {
    std::cout << "Warning: " << warn << std::endl;
  }

  if (!err.empty()) {
    std::cerr << "Error: " << err << std::endl;
  }

  if (!ret) {
    std::cerr << "Error: Failed to load glTF file: " << filepath << std::endl;
    std::cerr << "TinyGLTF error details: " << err << std::endl;
    return false;
  }

  std::cout << "Successfully parsed glTF file structure" << std::endl;

  // メッシュデータを抽出
  _impl->meshes.clear();

  for (const auto &gltfMesh : model.meshes) {
    for (const auto &primitive : gltfMesh.primitives) {
      Mesh mesh;

      // POSITION属性を取得
      auto posIt = primitive.attributes.find("POSITION");
      if (posIt == primitive.attributes.end()) {
        std::cerr << "Warning: Mesh has no POSITION attribute, skipping."
                  << std::endl;
        continue;
      }

      const tinygltf::Accessor &posAccessor = model.accessors[posIt->second];
      const tinygltf::BufferView &posBufferView =
          model.bufferViews[posAccessor.bufferView];
      const tinygltf::Buffer &posBuffer = model.buffers[posBufferView.buffer];

      const float *positions = reinterpret_cast<const float *>(
          &posBuffer.data[posBufferView.byteOffset + posAccessor.byteOffset]);

      // NORMAL属性を取得（オプション）
      const float *normals = nullptr;
      auto normIt = primitive.attributes.find("NORMAL");
      if (normIt != primitive.attributes.end()) {
        const tinygltf::Accessor &normAccessor = model.accessors[normIt->second];
        const tinygltf::BufferView &normBufferView =
            model.bufferViews[normAccessor.bufferView];
        const tinygltf::Buffer &normBuffer =
            model.buffers[normBufferView.buffer];
        normals = reinterpret_cast<const float *>(
            &normBuffer
                 .data[normBufferView.byteOffset + normAccessor.byteOffset]);
      }

      // COLOR_0属性を取得（オプション）
      const float *colors = nullptr;
      auto colorIt = primitive.attributes.find("COLOR_0");
      if (colorIt != primitive.attributes.end()) {
        const tinygltf::Accessor &colorAccessor =
            model.accessors[colorIt->second];
        const tinygltf::BufferView &colorBufferView =
            model.bufferViews[colorAccessor.bufferView];
        const tinygltf::Buffer &colorBuffer =
            model.buffers[colorBufferView.buffer];
        colors = reinterpret_cast<const float *>(
            &colorBuffer
                 .data[colorBufferView.byteOffset + colorAccessor.byteOffset]);
      }

      // マテリアルの基本色を取得（COLOR_0がない場合のフォールバック）
      float defaultColor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
      if (primitive.material >= 0 &&
          primitive.material < model.materials.size()) {
        const auto &material = model.materials[primitive.material];
        if (material.pbrMetallicRoughness.baseColorFactor.size() == 4) {
          for (int i = 0; i < 4; ++i) {
            defaultColor[i] =
                static_cast<float>(material.pbrMetallicRoughness.baseColorFactor[i]);
          }
        }
      }

      // Build vertex data
      mesh.vertexCount = posAccessor.count;
      std::vector<Vertex> vertices(posAccessor.count);

      for (size_t i = 0; i < posAccessor.count; ++i) {
        Vertex &v = vertices[i];

        // Position
        v.position = PhVector3f(positions[i * 3 + 0], positions[i * 3 + 1],
                                positions[i * 3 + 2]);

        // Normal
        if (normals) {
          v.normal = PhVector3f(normals[i * 3 + 0], normals[i * 3 + 1],
                                normals[i * 3 + 2]);
        } else {
          v.normal = PhVector3f(0.0f, 1.0f, 0.0f);
        }

        // Color
        if (colors) {
          v.color = PhColor(colors[i * 4 + 0], colors[i * 4 + 1],
                            colors[i * 4 + 2], colors[i * 4 + 3]);
        } else {
          v.color = PhColor(defaultColor[0], defaultColor[1], defaultColor[2],
                            defaultColor[3]);
        }
      }

      // Convert to PhByteArray
      mesh.vertexData = PhByteArray(
          reinterpret_cast<const uint8_t *>(vertices.data()),
          vertices.size() * sizeof(Vertex));

      // Get index data
      if (primitive.indices >= 0) {
        const tinygltf::Accessor &indexAccessor =
            model.accessors[primitive.indices];
        const tinygltf::BufferView &indexBufferView =
            model.bufferViews[indexAccessor.bufferView];
        const tinygltf::Buffer &indexBuffer =
            model.buffers[indexBufferView.buffer];

        mesh.indexCount = indexAccessor.count;
        std::vector<uint32_t> indices(indexAccessor.count);

        const uint8_t *indexData =
            &indexBuffer
                 .data[indexBufferView.byteOffset + indexAccessor.byteOffset];

        // Convert based on component type
        if (indexAccessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT) {
          const uint32_t *srcIndices = reinterpret_cast<const uint32_t *>(indexData);
          for (size_t i = 0; i < indexAccessor.count; ++i) {
            indices[i] = srcIndices[i];
          }
        } else if (indexAccessor.componentType ==
                   TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) {
          const uint16_t *srcIndices = reinterpret_cast<const uint16_t *>(indexData);
          for (size_t i = 0; i < indexAccessor.count; ++i) {
            indices[i] = static_cast<uint32_t>(srcIndices[i]);
          }
        } else if (indexAccessor.componentType ==
                   TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE) {
          for (size_t i = 0; i < indexAccessor.count; ++i) {
            indices[i] = static_cast<uint32_t>(indexData[i]);
          }
        }

        // Convert to PhByteArray
        mesh.indexData = PhByteArray(
            reinterpret_cast<const uint8_t *>(indices.data()),
            indices.size() * sizeof(uint32_t));
      }

      _impl->meshes.push_back(std::move(mesh));
    }
  }

  _impl->loaded = true;

  std::cout << "Successfully loaded glTF model: " << filepath << " ("
            << _impl->meshes.size() << " meshes)" << std::endl;

  return true;
}

size_t PhModel::getMeshCount() const { return _impl->meshes.size(); }

const PhModel::Mesh &PhModel::getMesh(size_t index) const {
  return _impl->meshes[index];
}

const std::vector<PhModel::Mesh> &PhModel::getMeshes() const {
  return _impl->meshes;
}

bool PhModel::isLoaded() const { return _impl->loaded; }

bool PhModel::isGpuReady() const { return _impl->gpuReady; }

PH_REGISTRATION {
  PhType<PhModel>("PhModel")
      .constructor<>()
      .method("loadFromFile", &PhModel::loadFromFile)
      .method("getMeshCount", &PhModel::getMeshCount)
      .readonly_property("isLoaded", &PhModel::isLoaded)
      .readonly_property("isGpuReady", &PhModel::isGpuReady);
}
