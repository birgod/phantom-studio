#include "PhSceneContainer3d.hpp"
#include "Ph3dCodecRegistry.hpp"
#include "PhImage.hpp"
#include "PhImageTexture.hpp"
#include "PhMaterial3d.hpp"
#include "PhMesh3d.hpp"
#include "PhPbrMaterial3d.hpp"
#include "PhReflection.hpp"
#include "PhTexture.hpp"
#include <cctype>
#include <cstring>

struct PhSceneContainer3d::Impl {
  std::vector<MeshEntry> meshes;
  std::vector<MaterialEntry> materials;
  std::vector<TextureEntry> textures;
  std::vector<CameraEntry> cameras;
  std::vector<LightEntry> lights;
  std::vector<Primitive> primitives;
  std::vector<Node> nodes;
  bool loaded = false;
  bool gpuReady = false;
};

PhSceneContainer3d::PhSceneContainer3d() : _impl(std::make_unique<Impl>()) {}

PhSceneContainer3d::~PhSceneContainer3d() = default;

bool PhSceneContainer3d::addMesh(const std::string &id, const std::string &name,
                                 std::shared_ptr<PhMesh3d> mesh) {
  if (id.empty() || !mesh) {
    return false;
  }
  _impl->meshes.push_back({id, name, mesh});
  addResource(id, name, "PhMesh3d", mesh);
  return true;
}

bool PhSceneContainer3d::addMaterial(
    const std::string &id, const std::string &name,
    std::shared_ptr<PhPbrMaterial3d> material) {
  if (id.empty() || !material) {
    return false;
  }
  _impl->materials.push_back({id, name, material});
  addResource(id, name, "PhPbrMaterial3d", material);
  return true;
}

bool PhSceneContainer3d::addTexture(const std::string &id,
                                    const std::string &name,
                                    std::shared_ptr<PhTexture> texture) {
  if (id.empty() || !texture) {
    return false;
  }
  _impl->textures.push_back({id, name, texture});
  addResource(id, name, "PhTexture", texture);
  return true;
}

bool PhSceneContainer3d::addCamera(
    const std::string &id, const std::string &name,
    std::shared_ptr<PhCameraComponent3d> camera) {
  if (id.empty() || !camera) {
    return false;
  }
  _impl->cameras.push_back({id, name, std::move(camera)});
  markDirty();
  incrementVersion();
  return true;
}

bool PhSceneContainer3d::addLight(const std::string &id,
                                  const std::string &name,
                                  std::shared_ptr<PhLightComponent3d> light) {
  if (id.empty() || !light) {
    return false;
  }
  _impl->lights.push_back({id, name, std::move(light)});
  markDirty();
  incrementVersion();
  return true;
}

bool PhSceneContainer3d::addPrimitive(Primitive primitive) {
  if (primitive.id.empty() || primitive.meshId.empty()) {
    return false;
  }
  _impl->primitives.push_back(std::move(primitive));
  markDirty();
  incrementVersion();
  return true;
}

bool PhSceneContainer3d::addNode(Node node) {
  if (node.id.empty()) {
    return false;
  }
  _impl->nodes.push_back(std::move(node));
  markDirty();
  incrementVersion();
  return true;
}

bool PhSceneContainer3d::loadFromFile(const std::string &filepath) {
  auto &codecRegistry = Ph3dCodecRegistry::getInstance();

  std::string ext;
  auto dot = filepath.rfind('.');
  if (dot != std::string::npos) {
    ext = filepath.substr(dot + 1);
    for (char &c : ext) {
      c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
  }

  auto *codec = codecRegistry.findCodec(ext.empty() ? nullptr : ext.c_str());
  if (!codec)
    return false;

  Ph3dDecodeResult result;
  if (!codec->decode(filepath, result)) {
    return false;
  }

  return applyDecodeResult(std::move(result));
}

void PhSceneContainer3d::prepareGpuResources() {
  if (!_impl->loaded || _impl->gpuReady) {
    return;
  }

  for (auto &meshEntry : _impl->meshes) {
    if (meshEntry.mesh) {
      meshEntry.mesh->prepareGpuResources();
    }
  }
  for (auto &textureEntry : _impl->textures) {
    if (textureEntry.texture) {
      textureEntry.texture->prepareGpuResources();
    }
  }

  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();
}

std::shared_ptr<PhMesh3d>
PhSceneContainer3d::getMesh(const std::string &id) const {
  for (const auto &entry : _impl->meshes) {
    if (entry.id == id) {
      return entry.mesh;
    }
  }
  return nullptr;
}

std::shared_ptr<PhPbrMaterial3d>
PhSceneContainer3d::getMaterial(const std::string &id) const {
  for (const auto &entry : _impl->materials) {
    if (entry.id == id) {
      return entry.material;
    }
  }
  return nullptr;
}

std::shared_ptr<PhTexture>
PhSceneContainer3d::getTexture(const std::string &id) const {
  for (const auto &entry : _impl->textures) {
    if (entry.id == id) {
      return entry.texture;
    }
  }
  return nullptr;
}

const PhSceneContainer3d::Primitive *
PhSceneContainer3d::getPrimitive(const std::string &id) const {
  for (const auto &primitive : _impl->primitives) {
    if (primitive.id == id) {
      return &primitive;
    }
  }
  return nullptr;
}

const PhSceneContainer3d::Node *
PhSceneContainer3d::getNode(const std::string &id) const {
  for (const auto &node : _impl->nodes) {
    if (node.id == id) {
      return &node;
    }
  }
  return nullptr;
}

const std::vector<PhSceneContainer3d::MeshEntry> &
PhSceneContainer3d::getMeshes() const {
  return _impl->meshes;
}

const std::vector<PhSceneContainer3d::MaterialEntry> &
PhSceneContainer3d::getMaterials() const {
  return _impl->materials;
}

const std::vector<PhSceneContainer3d::TextureEntry> &
PhSceneContainer3d::getTextures() const {
  return _impl->textures;
}

const std::vector<PhSceneContainer3d::CameraEntry> &
PhSceneContainer3d::getCameras() const {
  return _impl->cameras;
}

const std::vector<PhSceneContainer3d::LightEntry> &
PhSceneContainer3d::getLights() const {
  return _impl->lights;
}

const std::vector<PhSceneContainer3d::Primitive> &
PhSceneContainer3d::getPrimitives() const {
  return _impl->primitives;
}

const std::vector<PhSceneContainer3d::Node> &
PhSceneContainer3d::getNodes() const {
  return _impl->nodes;
}

size_t PhSceneContainer3d::getMeshCount() const { return _impl->meshes.size(); }

size_t PhSceneContainer3d::getMaterialCount() const {
  return _impl->materials.size();
}

size_t PhSceneContainer3d::getTextureCount() const {
  return _impl->textures.size();
}

size_t PhSceneContainer3d::getCameraCount() const {
  return _impl->cameras.size();
}

size_t PhSceneContainer3d::getLightCount() const {
  return _impl->lights.size();
}

size_t PhSceneContainer3d::getPrimitiveCount() const {
  return _impl->primitives.size();
}

size_t PhSceneContainer3d::getNodeCount() const { return _impl->nodes.size(); }

bool PhSceneContainer3d::isLoaded() const { return _impl->loaded; }

bool PhSceneContainer3d::isGpuReady() const { return _impl->gpuReady; }

std::shared_ptr<PhMesh3d> PhSceneContainer3d::toMesh3d() const {
  std::vector<PhMesh3d::Vertex> allVertices;
  std::vector<uint32_t> allIndices;

  auto result = std::make_shared<PhMesh3d>();

  for (size_t i = 0; i < _impl->primitives.size(); ++i) {
    const auto &prim = _impl->primitives[i];
    auto mesh = getMesh(prim.meshId);
    if (!mesh) {
      continue;
    }

    const uint32_t vertexBase = static_cast<uint32_t>(allVertices.size());
    const uint32_t firstIndex = static_cast<uint32_t>(allIndices.size());

    const auto &vdata = mesh->getVertexData();
    const uint32_t vCount = mesh->getVertexCount();
    const auto *vptr = reinterpret_cast<const PhMesh3d::Vertex *>(vdata.data());
    for (uint32_t v = 0; v < vCount; ++v) {
      allVertices.push_back(vptr[v]);
    }

    const auto &idata = mesh->getIndexData();
    const uint32_t iCount = mesh->getIndexCount();
    const auto *iptr = reinterpret_cast<const uint32_t *>(idata.data());
    for (uint32_t idx = 0; idx < iCount; ++idx) {
      allIndices.push_back(iptr[idx] + vertexBase);
    }

    PhMesh3d::PhSubMesh3d sub;
    sub.firstIndex = firstIndex;
    sub.indexCount = iCount;
    sub.vertexOffset = 0;
    sub.materialSlotIndex = static_cast<uint32_t>(i);
    result->addSubMesh(sub);

    PhMesh3d::PhMaterialSlot slot;
    slot.index = static_cast<uint32_t>(i);
    slot.name = "Material " + std::to_string(i);
    for (const auto &matEntry : _impl->materials) {
      if (matEntry.id == prim.materialId) {
        slot.name = matEntry.name;
        break;
      }
    }
    result->addMaterialSlot(slot);
  }

  if (!allVertices.empty()) {
    PhByteArray vbytes(reinterpret_cast<const uint8_t *>(allVertices.data()),
                       allVertices.size() * sizeof(PhMesh3d::Vertex));
    result->setVertexData(vbytes, static_cast<uint32_t>(allVertices.size()));
  }

  if (!allIndices.empty()) {
    PhByteArray ibytes(reinterpret_cast<const uint8_t *>(allIndices.data()),
                       allIndices.size() * sizeof(uint32_t));
    result->setIndexData(ibytes, static_cast<uint32_t>(allIndices.size()));
  }

  return result;
}

std::vector<std::shared_ptr<PhMaterial3d>>
PhSceneContainer3d::toMaterialList() const {
  std::vector<std::shared_ptr<PhMaterial3d>> list;
  list.reserve(_impl->primitives.size());
  for (const auto &prim : _impl->primitives) {
    list.push_back(getMaterial(prim.materialId));
  }
  return list;
}

void PhSceneContainer3d::clearSceneContents() {
  _impl->meshes.clear();
  _impl->materials.clear();
  _impl->textures.clear();
  _impl->cameras.clear();
  _impl->lights.clear();
  _impl->primitives.clear();
  _impl->nodes.clear();
  _impl->loaded = false;
  _impl->gpuReady = false;
  clearResources();
}

void PhSceneContainer3d::onEnable() {
  if (isDirty() && _impl->loaded) {
    prepareGpuResources();
  }
}

void PhSceneContainer3d::onDisable() {}

bool PhSceneContainer3d::applyDecodeResult(Ph3dDecodeResult &&result) {
  clearSceneContents();

  for (size_t i = 0; i < result.primitives.size(); ++i) {
    auto &primitiveData = result.primitives[i];
    const std::string index = std::to_string(i);
    const std::string meshId = "meshes/" + index;
    const std::string materialId = "materials/" + index;
    const std::string primitiveId = "primitives/" + index;

    auto mesh = std::make_shared<PhMesh3d>();
    uint32_t vertexCount =
        static_cast<uint32_t>(primitiveData.mesh.vertices.size());
    std::vector<PhMesh3d::Vertex> vertices(vertexCount);
    for (uint32_t vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex) {
      const auto &src = primitiveData.mesh.vertices[vertexIndex];
      vertices[vertexIndex] = {src.position, src.normal, src.color,
                               src.texCoord};
    }
    PhByteArray vertexData(reinterpret_cast<const uint8_t *>(vertices.data()),
                           vertexCount * sizeof(PhMesh3d::Vertex));
    mesh->setVertexData(vertexData, vertexCount);

    uint32_t indexCount =
        static_cast<uint32_t>(primitiveData.mesh.indices.size());
    if (indexCount > 0) {
      PhByteArray indexData(
          reinterpret_cast<const uint8_t *>(primitiveData.mesh.indices.data()),
          indexCount * sizeof(uint32_t));
      mesh->setIndexData(indexData, indexCount);
    }
    const std::string meshName = primitiveData.mesh.name.empty()
                                     ? "Mesh " + index
                                     : primitiveData.mesh.name;
    addMesh(meshId, meshName, mesh);

    auto material = std::make_shared<PhPbrMaterial3d>();
    material->setBaseColor(primitiveData.baseColor);
    if (primitiveData.hasTexture) {
      const auto &texData = primitiveData.texture;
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
        auto image =
            std::make_shared<PhImage>(texData.width, texData.height, format);
        std::memcpy(image->data(), texData.data.data(), texData.data.size());

        auto texture = std::make_shared<PhImageTexture>();
        texture->setImage(image);
        const std::string textureId = "textures/" + index;
        const std::string textureName =
            texData.name.empty() ? "Texture " + index : texData.name;
        addTexture(textureId, textureName, texture);
        material->setAlbedoMap(texture);
      }
    }
    const std::string materialName = primitiveData.materialName.empty()
                                         ? "Material " + index
                                         : primitiveData.materialName;
    addMaterial(materialId, materialName, material);
    addPrimitive({primitiveId, meshId, materialId});
  }

  Node rootNode;
  rootNode.id = "nodes/root";
  rootNode.name = "Root";
  for (const auto &primitive : _impl->primitives) {
    rootNode.primitiveIds.push_back(primitive.id);
  }
  addNode(std::move(rootNode));

  _impl->loaded = true;
  prepareGpuResources();
  return true;
}

bool PhSceneContainer3d::loadSource(const std::string &path) {
  return loadFromFile(path);
}

PH_REGISTRATION {
  PhType<PhSceneContainer3d>("PhSceneContainer3d")
      .constructor<>()
      .base_class<PhResourceContainer>()
      .type_meta("extensions", "glb gltf fbx obj")
      .type_meta("preload", false)
      .method("loadFromFile", &PhSceneContainer3d::loadFromFile)
      .method("prepareGpuResources", &PhSceneContainer3d::prepareGpuResources)
      .method("getMeshCount", &PhSceneContainer3d::getMeshCount)
      .method("getMaterialCount", &PhSceneContainer3d::getMaterialCount)
      .method("getTextureCount", &PhSceneContainer3d::getTextureCount)
      .method("getCameraCount", &PhSceneContainer3d::getCameraCount)
      .method("getLightCount", &PhSceneContainer3d::getLightCount)
      .method("getPrimitiveCount", &PhSceneContainer3d::getPrimitiveCount)
      .method("getNodeCount", &PhSceneContainer3d::getNodeCount)
      .readonly_property("isLoaded", &PhSceneContainer3d::isLoaded)
      .readonly_property("isGpuReady", &PhSceneContainer3d::isGpuReady);
}
