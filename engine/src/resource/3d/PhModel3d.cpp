#include "PhModel3d.hpp"
#include "PhEngine.hpp"
#include "PhImage.hpp"
#include "PhMaterial3d.hpp"
#include "PhMesh3d.hpp"
#include "PhModelCodecServer.hpp"
#include "PhReflection.hpp"
#include "PhTexture.hpp"
#include <cctype>
#include <cstring>
#include <iostream>

struct PhModel3d::Impl {
  std::vector<SubMesh> subMeshes;
  bool loaded = false;
  bool gpuReady = false;
};

PhModel3d::PhModel3d() : _impl(std::make_unique<Impl>()) {}

PhModel3d::~PhModel3d() = default;

bool PhModel3d::loadFromFile(const std::string &filepath) {
  auto *codecServer = PhEngine::getInstance().getServer<PhModelCodecServer>();
  if (!codecServer) {
    std::cerr << "PhModel3d: PhModelCodecServer not available" << std::endl;
    return false;
  }

  std::string ext;
  auto dot = filepath.rfind('.');
  if (dot != std::string::npos) {
    ext = filepath.substr(dot + 1);
    for (char &c : ext) {
      c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
  }

  auto *codec = codecServer->findCodec(ext.empty() ? nullptr : ext.c_str());
  if (!codec) {
    std::cerr << "PhModel3d: no codec found for: " << filepath << std::endl;
    return false;
  }

  PhModelDecodeResult result;
  if (!codec->decode(filepath, result)) {
    return false;
  }

  return applyResult(std::move(result));
}

void PhModel3d::prepareGpuResources() {
  if (_impl->loaded && !_impl->gpuReady) {
    for (auto &subMesh : _impl->subMeshes) {
      if (subMesh.mesh) {
        subMesh.mesh->prepareGpuResources();
      }
      if (subMesh.texture) {
        subMesh.texture->prepareGpuResources();
      }
    }

    _impl->gpuReady = true;
    clearDirty();
    incrementVersion();

    std::cout << "PhModel3d: GPU resources prepared for "
              << _impl->subMeshes.size() << " submeshes" << std::endl;
  }
}

size_t PhModel3d::getSubMeshCount() const { return _impl->subMeshes.size(); }

const PhModel3d::SubMesh &PhModel3d::getSubMesh(size_t index) const {
  return _impl->subMeshes[index];
}

const std::vector<PhModel3d::SubMesh> &PhModel3d::getSubMeshes() const {
  if (_impl->loaded && !_impl->gpuReady)
    const_cast<PhModel3d *>(this)->prepareGpuResources();
  return _impl->subMeshes;
}

bool PhModel3d::isLoaded() const { return _impl->loaded; }

bool PhModel3d::isGpuReady() const { return _impl->gpuReady; }

void PhModel3d::enabled() {
  if (isDirty() && _impl->loaded) {
    prepareGpuResources();
  }
}

void PhModel3d::disabled() {}

bool PhModel3d::applyResult(PhModelDecodeResult &&result) {
  _impl->subMeshes.clear();

  for (auto &subMeshData : result.subMeshes) {
    SubMesh subMesh;

    auto mesh = std::make_shared<PhMesh3d>();

    uint32_t vertexCount =
        static_cast<uint32_t>(subMeshData.mesh.vertices.size());
    std::vector<PhMesh3d::Vertex> vertices(vertexCount);
    for (uint32_t i = 0; i < vertexCount; ++i) {
      const auto &src = subMeshData.mesh.vertices[i];
      vertices[i] = {src.position, src.normal, src.color, src.texCoord};
    }
    PhByteArray vertexData(
        reinterpret_cast<const uint8_t *>(vertices.data()),
        vertexCount * sizeof(PhMesh3d::Vertex));
    mesh->setVertexData(vertexData, vertexCount);

    uint32_t indexCount =
        static_cast<uint32_t>(subMeshData.mesh.indices.size());
    if (indexCount > 0) {
      PhByteArray indexData(
          reinterpret_cast<const uint8_t *>(subMeshData.mesh.indices.data()),
          indexCount * sizeof(uint32_t));
      mesh->setIndexData(indexData, indexCount);
    }

    subMesh.mesh = mesh;

    if (subMeshData.hasTexture) {
      const auto &texData = subMeshData.texture;
      PhImage::Format format = PhImage::Format::Unknown;
      switch (texData.channels) {
      case 1:
        format = PhImage::Format::R8;
        break;
      case 3:
        format = PhImage::Format::RGB8;
        break;
      case 4:
        format = PhImage::Format::RGBA8;
        break;
      default:
        break;
      }

      if (format != PhImage::Format::Unknown) {
        auto phImage =
            std::make_shared<PhImage>(texData.width, texData.height, format);
        std::memcpy(phImage->data(), texData.data.data(), texData.data.size());

        auto phTexture = std::make_shared<PhTexture>();
        phTexture->setImage(phImage);
        subMesh.texture = phTexture;

        auto phMaterial = std::make_shared<PhMaterial3d>();
        phMaterial->setTexture("colorTexture", phTexture);
        subMesh.material = phMaterial;
      }
    }

    _impl->subMeshes.push_back(std::move(subMesh));
  }

  _impl->loaded = true;
  prepareGpuResources();
  return true;
}

PH_REGISTRATION {
  PhType<PhModel3d>("PhModel3d")
      .constructor<>()
      .base_class<PhResource>()
      .method("loadFromFile", &PhModel3d::loadFromFile)
      .method("prepareGpuResources", &PhModel3d::prepareGpuResources)
      .method("getSubMeshCount", &PhModel3d::getSubMeshCount)
      .readonly_property("isLoaded", &PhModel3d::isLoaded)
      .readonly_property("isGpuReady", &PhModel3d::isGpuReady);
}
