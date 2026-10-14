#include "PhSceneContainer3dResource.hpp"
#include "PhCodecs.hpp"
#include "PhFilePath.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhLog.hpp"
#include "PhMaterial3dResource.hpp"
#include "PhMesh3dResource.hpp"
#include "PhPbrMaterial3dResource.hpp"
#include "PhReflection.hpp"
#include "PhTextureResource.hpp"
#include "PhUnlitMaterial3dResource.hpp"
#include <cctype>
#include <cstring>
#include <unordered_map>

struct PhSceneContainer3dResource::Impl {
  std::vector<MeshEntry> meshes;
  std::vector<MaterialEntry> materials;
  std::vector<TextureEntry> textures;
  std::unordered_map<std::string, std::shared_ptr<PhMesh3dResource>> meshById;
  std::unordered_map<std::string, std::shared_ptr<PhMaterial3dResource>>
      materialById;
  std::unordered_map<std::string, std::shared_ptr<PhTextureResource>>
      textureById;
  std::vector<CameraEntry> cameras;
  std::vector<LightEntry> lights;
  std::vector<Primitive> primitives;
  std::vector<Node> nodes;
  bool loaded = false;
  bool gpuReady = false;
};

PhSceneContainer3dResource::PhSceneContainer3dResource()
    : _impl(std::make_unique<Impl>()) {}

PhSceneContainer3dResource::~PhSceneContainer3dResource() = default;

bool PhSceneContainer3dResource::addMesh(
    const std::string &id, const std::string &name,
    std::shared_ptr<PhMesh3dResource> mesh) {
  if (id.empty() || !mesh) {
    return false;
  }
  _impl->meshes.push_back({id, name, mesh});
  _impl->meshById[id] = mesh;
  addResource("mesh:" + id, name, "Mesh3dResource", mesh);
  return true;
}

bool PhSceneContainer3dResource::addMaterial(
    const std::string &id, const std::string &name,
    std::shared_ptr<PhMaterial3dResource> material) {
  if (id.empty() || !material) {
    return false;
  }
  const std::string typeName = material->getTypeInfo()->getName();
  _impl->materials.push_back({id, name, material});
  _impl->materialById[id] = material;
  addResource("mat:" + id, name, typeName, std::move(material));
  return true;
}

bool PhSceneContainer3dResource::addTexture(
    const std::string &id, const std::string &name,
    std::shared_ptr<PhTextureResource> texture) {
  if (id.empty() || !texture) {
    return false;
  }
  _impl->textures.push_back({id, name, texture});
  _impl->textureById[id] = texture;
  addResource("tex:" + id, name, "TextureResource", texture);
  return true;
}

bool PhSceneContainer3dResource::addCamera(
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

bool PhSceneContainer3dResource::addLight(
    const std::string &id, const std::string &name,
    std::shared_ptr<PhLightComponent3d> light) {
  if (id.empty() || !light) {
    return false;
  }
  _impl->lights.push_back({id, name, std::move(light)});
  markDirty();
  incrementVersion();
  return true;
}

bool PhSceneContainer3dResource::addPrimitive(Primitive primitive) {
  if (primitive.id.empty() || primitive.meshId.empty()) {
    return false;
  }
  _impl->primitives.push_back(std::move(primitive));
  markDirty();
  incrementVersion();
  return true;
}

bool PhSceneContainer3dResource::addNode(Node node) {
  if (node.id.empty()) {
    return false;
  }
  _impl->nodes.push_back(std::move(node));
  markDirty();
  incrementVersion();
  return true;
}

bool PhSceneContainer3dResource::loadFromFile(const std::string &filepath) {
  const std::string extension =
      PhFilePath::toUtf8(PhFilePath::fromUtf8(filepath).extension());
  auto *codec = Ph3dCodecForExtension(extension);
  if (!codec) {
    // Nothing downstream looks like a failure: the container publishes no
    // meshes, so the asset browser expands it to nothing and the mesh picker
    // offers nothing. This is the only place that knows why, and formats come
    // and go with plugins -- an extension read yesterday can be unread today.
    PH_LOG_ERROR("PhSceneContainer3dResource: no 3D codec reads '{}', so '{}' "
                 "holds nothing -- the plugin that reads it may be turned off "
                 "or held back",
                 extension, filepath);
    return false;
  }

  Ph3dDecodeResult result;
  if (!codec->decode(filepath, result)) {
    return false;
  }

  return applyDecodeResult(std::move(result));
}

void PhSceneContainer3dResource::prepareGpuResources() {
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

std::shared_ptr<PhMesh3dResource>
PhSceneContainer3dResource::getMesh(const std::string &id) const {
  const auto it = _impl->meshById.find(id);
  return it == _impl->meshById.end() ? nullptr : it->second;
}

std::shared_ptr<PhMaterial3dResource>
PhSceneContainer3dResource::getMaterial(const std::string &id) const {
  const auto it = _impl->materialById.find(id);
  return it == _impl->materialById.end() ? nullptr : it->second;
}

std::shared_ptr<PhTextureResource>
PhSceneContainer3dResource::getTexture(const std::string &id) const {
  const auto it = _impl->textureById.find(id);
  return it == _impl->textureById.end() ? nullptr : it->second;
}

bool PhSceneContainer3dResource::addMeshAlias(const std::string &alias,
                                              const std::string &meshId) {
  if (alias.empty() || _impl->meshById.contains(alias))
    return false;
  const auto mesh = _impl->meshById.find(meshId);
  if (mesh == _impl->meshById.end())
    return false;
  _impl->meshById.emplace(alias, mesh->second);
  return true;
}

bool PhSceneContainer3dResource::addMaterialAlias(
    const std::string &alias, const std::string &materialId) {
  if (alias.empty() || _impl->materialById.contains(alias))
    return false;
  const auto material = _impl->materialById.find(materialId);
  if (material == _impl->materialById.end())
    return false;
  _impl->materialById.emplace(alias, material->second);
  return true;
}

const PhSceneContainer3dResource::Primitive *
PhSceneContainer3dResource::getPrimitive(const std::string &id) const {
  for (const auto &primitive : _impl->primitives) {
    if (primitive.id == id) {
      return &primitive;
    }
  }
  return nullptr;
}

const PhSceneContainer3dResource::Node *
PhSceneContainer3dResource::getNode(const std::string &id) const {
  for (const auto &node : _impl->nodes) {
    if (node.id == id) {
      return &node;
    }
  }
  return nullptr;
}

const std::vector<PhSceneContainer3dResource::MeshEntry> &
PhSceneContainer3dResource::getMeshes() const {
  return _impl->meshes;
}

const std::vector<PhSceneContainer3dResource::MaterialEntry> &
PhSceneContainer3dResource::getMaterials() const {
  return _impl->materials;
}

const std::vector<PhSceneContainer3dResource::TextureEntry> &
PhSceneContainer3dResource::getTextures() const {
  return _impl->textures;
}

const std::vector<PhSceneContainer3dResource::CameraEntry> &
PhSceneContainer3dResource::getCameras() const {
  return _impl->cameras;
}

const std::vector<PhSceneContainer3dResource::LightEntry> &
PhSceneContainer3dResource::getLights() const {
  return _impl->lights;
}

const std::vector<PhSceneContainer3dResource::Primitive> &
PhSceneContainer3dResource::getPrimitives() const {
  return _impl->primitives;
}

const std::vector<PhSceneContainer3dResource::Node> &
PhSceneContainer3dResource::getNodes() const {
  return _impl->nodes;
}

size_t PhSceneContainer3dResource::getMeshCount() const {
  return _impl->meshes.size();
}

size_t PhSceneContainer3dResource::getMaterialCount() const {
  return _impl->materials.size();
}

size_t PhSceneContainer3dResource::getTextureCount() const {
  return _impl->textures.size();
}

size_t PhSceneContainer3dResource::getCameraCount() const {
  return _impl->cameras.size();
}

size_t PhSceneContainer3dResource::getLightCount() const {
  return _impl->lights.size();
}

size_t PhSceneContainer3dResource::getPrimitiveCount() const {
  return _impl->primitives.size();
}

size_t PhSceneContainer3dResource::getNodeCount() const {
  return _impl->nodes.size();
}

bool PhSceneContainer3dResource::isLoaded() const { return _impl->loaded; }

bool PhSceneContainer3dResource::isGpuReady() const { return _impl->gpuReady; }

void PhSceneContainer3dResource::clearSceneContents() {
  _impl->meshes.clear();
  _impl->materials.clear();
  _impl->textures.clear();
  _impl->meshById.clear();
  _impl->materialById.clear();
  _impl->textureById.clear();
  _impl->cameras.clear();
  _impl->lights.clear();
  _impl->primitives.clear();
  _impl->nodes.clear();
  _impl->loaded = false;
  _impl->gpuReady = false;
  clearResources();
}

void PhSceneContainer3dResource::onEnable() {
  if (isDirty() && _impl->loaded) {
    prepareGpuResources();
  }
}

void PhSceneContainer3dResource::onDisable() {}

namespace {

// The file's pixels as an engine image. Returns null for a channel count the
// engine has no format for, which is the one thing that can go wrong here.
std::shared_ptr<PhImage> toImage(const Ph3dDecodeTexture &texture) {
  PhImage::Format format = PhImage::Format::Unknown;
  switch (texture.channels) {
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
    return nullptr;
  }
  auto image = std::make_shared<PhImage>(texture.width, texture.height, format);
  if (texture.data.size() < image->totalBytes())
    return nullptr;
  std::memcpy(image->data(), texture.data.data(), image->totalBytes());
  return image;
}

} // namespace

bool PhSceneContainer3dResource::applyDecodeResult(Ph3dDecodeResult &&result) {
  clearSceneContents();

  // The file's textures and materials, published once each. They are shared
  // tables in the decode result for exactly this reason: a texture used by
  // twenty primitives is one asset, not twenty copies of one image.
  std::vector<std::shared_ptr<PhTextureResource>> textures(
      result.textures.size());
  for (size_t i = 0; i < result.textures.size(); ++i) {
    auto image = toImage(result.textures[i]);
    if (!image)
      continue;
    const auto &source = result.textures[i];
    auto texture = std::make_shared<PhImageTextureResource>(source.wrapU);
    texture->setWrapV(source.wrapV);
    texture->setMinFilter(source.minFilter);
    texture->setMagFilter(source.magFilter);
    texture->setImage(image);
    const std::string index = std::to_string(i);
    const std::string textureId = "textures/" + index;
    const std::string name = result.textures[i].name.empty()
                                 ? "Texture " + index
                                 : result.textures[i].name;
    addTexture(textureId, name, texture);
    textures[i] = texture;
  }

  auto mapAt = [&textures](int index) -> PhSharedRef<PhTextureResource> {
    if (index < 0 || index >= static_cast<int>(textures.size()) ||
        !textures[index])
      return {};
    return PhSharedRef<PhTextureResource>(textures[index]);
  };

  std::vector<std::string> materialIds(result.materials.size());
  for (size_t i = 0; i < result.materials.size(); ++i) {
    const auto &src = result.materials[i];
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(src.baseColor);
    material->setBaseMetalness(src.baseMetalness);
    material->setBaseDiffuseRoughness(src.baseDiffuseRoughness);
    material->setSpecularRoughness(src.specularRoughness);
    material->setSpecularWeight(src.specularWeight);
    material->setSpecularIor(src.specularIor);
    material->setSpecularColor(src.specularColor);
    material->setCoatWeight(src.coatWeight);
    material->setCoatRoughness(src.coatRoughness);
    material->setCoatIor(src.coatIor);
    material->setEmissionColor(src.emissionColor);
    material->setEmissionLuminance(src.emissionLuminance);
    material->setGeometryOcclusion(src.geometryOcclusion);
    material->setDoubleSided(src.doubleSided);
    material->setTransparent(src.transparent);
    material->setBaseColorMap(mapAt(src.baseColorMap));
    material->setMetalnessRoughnessMap(mapAt(src.metalnessRoughnessMap));
    material->setNormalMap(mapAt(src.normalMap));
    material->setGeometryOcclusionMap(mapAt(src.geometryOcclusionMap));
    material->setEmissionColorMap(mapAt(src.emissionColorMap));

    const std::string index = std::to_string(i);
    materialIds[i] = "materials/" + index;
    addMaterial(materialIds[i],
                src.name.empty() ? "Material " + index : src.name, material);
  }

  for (size_t i = 0; i < result.primitives.size(); ++i) {
    auto &primitiveData = result.primitives[i];
    const std::string index = std::to_string(i);
    const std::string meshId = "meshes/" + index;
    const std::string primitiveId = "primitives/" + index;

    const bool lines = primitiveData.mesh.topology == Ph3dDecodeTopology::Lines;
    auto meshData = std::make_shared<PhMesh3d>();
    meshData->setTopology(lines ? PhMesh3d::Topology::Lines
                                : PhMesh3d::Topology::Triangles);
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
    meshData->setVertexData(std::move(vertexData), vertexCount);

    uint32_t indexCount =
        static_cast<uint32_t>(primitiveData.mesh.indices.size());
    if (indexCount > 0) {
      PhByteArray indexData(
          reinterpret_cast<const uint8_t *>(primitiveData.mesh.indices.data()),
          indexCount * sizeof(uint32_t));
      meshData->setIndexData(std::move(indexData), indexCount);
    }

    auto mesh = std::make_shared<PhMesh3dResource>();
    mesh->setMesh(std::move(meshData));
    const std::string meshName = primitiveData.mesh.name.empty()
                                     ? "Mesh " + index
                                     : primitiveData.mesh.name;
    addMesh(meshId, meshName, mesh);

    // A primitive the file gave no material still has to draw. Publishing one
    // default here rather than leaving the reference empty keeps every
    // primitive answerable in the asset browser and the property panel.
    const bool hasMaterial =
        primitiveData.material >= 0 &&
        primitiveData.material < static_cast<int>(materialIds.size());
    std::string materialId;
    if (lines) {
      // Lines have no normals to shade, so they get an unlit material that
      // keeps what the file said about colour; the vertex colours multiply in.
      auto material = std::make_shared<PhUnlitMaterial3dResource>();
      if (hasMaterial) {
        const auto &src = result.materials[primitiveData.material];
        material->setBaseColor(src.baseColor);
        material->setBaseColorMap(mapAt(src.baseColorMap));
        material->setTransparent(src.transparent);
      }
      materialId = "materials/lines/" + index;
      addMaterial(materialId, "Lines " + index, std::move(material));
    } else if (hasMaterial) {
      materialId = materialIds[primitiveData.material];
    } else {
      materialId = "materials/default/" + index;
      addMaterial(materialId, "Material " + index,
                  std::make_shared<PhPbrMaterial3dResource>());
    }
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

bool PhSceneContainer3dResource::loadSource(const std::string &path) {
  return loadFromFile(path);
}

void PhSceneContainer3dResource::markSceneContentsLoaded() {
  _impl->loaded = true;
}

PH_REGISTRATION {
  PhType<PhSceneContainer3dResource>("SceneContainer3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhResourceContainer>()
      .type_meta(PhMeta::CodecExtensions, "Ph3dCodecInterface")
      .type_meta(PhMeta::Preload, false)
      .type_meta(PhMeta::AssetKind, "scene3d")
      .type_meta(PhMeta::AssetPreview, "scene3d")
      .type_meta(PhMeta::AssetIcon, "package")
      .type_meta(PhMeta::AssetColor, "#4ec9b0")
      .method("loadFromFile", &PhSceneContainer3dResource::loadFromFile)
      .method("prepareGpuResources",
              &PhSceneContainer3dResource::prepareGpuResources)
      .method("getMeshCount", &PhSceneContainer3dResource::getMeshCount)
      .method("getMaterialCount", &PhSceneContainer3dResource::getMaterialCount)
      .method("getTextureCount", &PhSceneContainer3dResource::getTextureCount)
      .method("getCameraCount", &PhSceneContainer3dResource::getCameraCount)
      .method("getLightCount", &PhSceneContainer3dResource::getLightCount)
      .method("getPrimitiveCount",
              &PhSceneContainer3dResource::getPrimitiveCount)
      .method("getNodeCount", &PhSceneContainer3dResource::getNodeCount)
      .readonly_property("isLoaded", &PhSceneContainer3dResource::isLoaded)
      .readonly_property("isGpuReady", &PhSceneContainer3dResource::isGpuReady);
}
