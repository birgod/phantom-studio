#include "PhModel.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGraphicsServer.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include <iostream>

#define TINYGLTF_IMPLEMENTATION
#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#define TINYGLTF_NO_INCLUDE_STB_IMAGE
#define TINYGLTF_NO_INCLUDE_STB_IMAGE_WRITE
#include <tiny_gltf.h>

// 画像ローダーコールバック
static bool LoadImageData(tinygltf::Image *image, const int image_idx,
                          std::string *err, std::string *warn, int req_width,
                          int req_height, const unsigned char *bytes, int size,
                          void *user_data) {
  // PhImageを使って画像データをロード
  PhImage img;
  if (!img.load(bytes, size)) {
    if (err) {
      *err = "Failed to load image with PhImage";
    }
    return false;
  }

  // TinyGLTFのImage構造体に格納
  image->width = img.width();
  image->height = img.height();
  image->component = img.channels();
  image->bits = 8;
  image->pixel_type = TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE;

  // ピクセルデータをコピー
  size_t dataSize = img.totalBytes();
  image->image.resize(dataSize);
  std::memcpy(image->image.data(), img.data(), dataSize);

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

        // Create GPU texture and sampler if mesh has texture
        if (mesh.hasTexture && mesh.baseColorTexture && !mesh.gpuTexture) {
          // Create texture
          mesh.gpuTexture = device->newTexture();
          mesh.gpuTexture->setType(PhGpuTextureType::Texture2D);

          // Map PhImage format to GPU texture format
          PhGpuTextureFormat texFormat = PhGpuTextureFormat::RGBA8;
          switch (mesh.baseColorTexture->format()) {
          case PhImage::Format::R8:
            texFormat = PhGpuTextureFormat::R8;
            break;
          case PhImage::Format::RGB8:
            texFormat = PhGpuTextureFormat::RGBA8; // RGB8 not supported, use RGBA8
            break;
          case PhImage::Format::RGBA8:
            texFormat = PhGpuTextureFormat::RGBA8;
            break;
          default:
            break;
          }

          mesh.gpuTexture->setFormat(texFormat);
          mesh.gpuTexture->setSize(mesh.baseColorTexture->width(),
                                   mesh.baseColorTexture->height());
          mesh.gpuTexture->setUsage(PhGpuTextureUsage::Sampler);
          mesh.gpuTexture->setMipLevels(1);

          if (mesh.gpuTexture->create()) {
            // Upload texture data
            auto cmdBuffer = device->acquireCommandBuffer();
            if (cmdBuffer) {
              mesh.gpuTexture->uploadFromImage(*cmdBuffer,
                                               *mesh.baseColorTexture);
              cmdBuffer->submit();
            }
          } else {
            std::cerr << "Error: Failed to create GPU texture for mesh."
                      << std::endl;
          }

          // Create sampler
          mesh.gpuSampler = device->newSampler();
          mesh.gpuSampler->setMinFilter(PhGpuSamplerFilter::Linear);
          mesh.gpuSampler->setMagFilter(PhGpuSamplerFilter::Linear);
          mesh.gpuSampler->setAddressModeU(PhGpuSamplerAddressMode::Repeat);
          mesh.gpuSampler->setAddressModeV(PhGpuSamplerAddressMode::Repeat);
          mesh.gpuSampler->setAddressModeW(PhGpuSamplerAddressMode::Repeat);

          if (!mesh.gpuSampler->create()) {
            std::cerr << "Error: Failed to create GPU sampler for mesh."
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
    if (mesh.gpuTexture) {
      mesh.gpuTexture->destroy();
      mesh.gpuTexture.reset();
    }
    if (mesh.gpuSampler) {
      mesh.gpuSampler->destroy();
      mesh.gpuSampler.reset();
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

      // TEXCOORD_0属性を取得（オプション）
      const float *texCoords = nullptr;
      auto texIt = primitive.attributes.find("TEXCOORD_0");
      if (texIt != primitive.attributes.end()) {
        const tinygltf::Accessor &texAccessor = model.accessors[texIt->second];
        const tinygltf::BufferView &texBufferView =
            model.bufferViews[texAccessor.bufferView];
        const tinygltf::Buffer &texBuffer = model.buffers[texBufferView.buffer];
        texCoords = reinterpret_cast<const float *>(
            &texBuffer
                 .data[texBufferView.byteOffset + texAccessor.byteOffset]);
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

        // Texture coordinates
        if (texCoords) {
          v.texCoord = PhVector2f(texCoords[i * 2 + 0], texCoords[i * 2 + 1]);
        } else {
          v.texCoord = PhVector2f(0.0f, 0.0f);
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

      // Load texture from material
      if (primitive.material >= 0 &&
          primitive.material < model.materials.size()) {
        const auto &material = model.materials[primitive.material];
        const auto &pbr = material.pbrMetallicRoughness;

        std::cout << "Checking material " << primitive.material << " for texture..." << std::endl;

        if (pbr.baseColorTexture.index >= 0 &&
            pbr.baseColorTexture.index < model.textures.size()) {
          const auto &texture = model.textures[pbr.baseColorTexture.index];

          std::cout << "Found baseColorTexture, source index: " << texture.source << std::endl;

          if (texture.source >= 0 && texture.source < model.images.size()) {
            const auto &gltfImage = model.images[texture.source];

            std::cout << "Loading image: " << gltfImage.width << "x" << gltfImage.height
                      << ", components: " << gltfImage.component << std::endl;

            // Create PhImage from glTF image data
            auto phImage = std::make_shared<PhImage>();
            bool loaded = false;

            if (!gltfImage.image.empty()) {
              // Image data is already loaded
              PhImage::Format format = PhImage::Format::Unknown;
              switch (gltfImage.component) {
              case 1:
                format = PhImage::Format::R8;
                break;
              case 3:
                format = PhImage::Format::RGB8;
                break;
              case 4:
                format = PhImage::Format::RGBA8;
                break;
              }

              if (format != PhImage::Format::Unknown) {
                *phImage = PhImage(gltfImage.width, gltfImage.height, format);
                std::memcpy(phImage->data(), gltfImage.image.data(),
                            gltfImage.image.size());
                loaded = true;
              }
            }

            if (loaded) {
              mesh.baseColorTexture = phImage;
              mesh.hasTexture = true;
              std::cout << "Successfully loaded texture for mesh!" << std::endl;
            } else {
              std::cout << "Failed to load texture for mesh" << std::endl;
            }
          }
        }
      } else {
        std::cout << "No material or texture found for this mesh" << std::endl;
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
