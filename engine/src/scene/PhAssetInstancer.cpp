#include "PhAssetInstancer.hpp"

#include "PhAssetServer.hpp"
#include "PhBaseClassInfo.hpp"
#include "PhEngine.hpp"
#include "PhFilePath.hpp"
#include "PhImage.hpp"
#include "PhMaterial3dResource.hpp"
#include "PhMesh3dResource.hpp"
#include "PhMeshComponent3d.hpp"
#include "PhMeshRendererComponent3d.hpp"
#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhPbrMaterial3dResource.hpp"
#include "PhRef.hpp"
#include "PhRendererComponent2d.hpp"
#include "PhResourceServer.hpp"
#include "PhScene2dArchive.hpp"
#include "PhScene3dArchive.hpp"
#include "PhSceneContainer3dResource.hpp"
#include "PhSpriteComponent2d.hpp"
#include "PhTextureResource.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <algorithm>
#include <cctype>
#include <filesystem>

namespace {

bool endsWith(const std::string &s, const std::string &suffix) {
  return s.size() >= suffix.size() &&
         s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string stemOf(const std::string &path) {
  return PhFilePath::toUtf8(PhFilePath::fromUtf8(path).stem());
}

// Lowercase file extension without the dot (empty if none).
std::string extensionOf(const std::string &path) {
  std::string ext = PhFilePath::toUtf8(PhFilePath::fromUtf8(path).extension());
  if (!ext.empty() && ext.front() == '.')
    ext.erase(ext.begin());
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return ext;
}

// Walk `typeName` and its base classes, returning the first match in `map`.
template <typename Map>
auto lookupByType(const Map &map, const std::string &typeName) ->
    typename Map::mapped_type {
  using Factory = typename Map::mapped_type;
  if (typeName.empty())
    return Factory{};
  auto *type = PhTypeRegistry::getTypeByName(typeName);
  std::function<Factory(PhTypeInfo *)> walk = [&](PhTypeInfo *t) -> Factory {
    if (!t)
      return Factory{};
    if (auto it = map.find(t->getName()); it != map.end())
      return it->second;
    for (size_t i = 0; i < t->getBaseClassCount(); ++i)
      if (auto f = walk(t->getBaseClassAt(i)->getType()))
        return f;
    return Factory{};
  };
  if (auto it = map.find(typeName); it != map.end())
    return it->second;
  return walk(type);
}

} // namespace

bool PhAssetInstancer::initialize() { return true; }

void PhAssetInstancer::finalize() {
  _factories3d.clear();
  _factories2d.clear();
  _fileImporters3d.clear();
}

PhAssetServer *PhAssetInstancer::assetServer() const {
  return PhEngine::getInstance().getSubsystem<PhAssetServer>();
}

PhResourceServer *PhAssetInstancer::resourceServer() const {
  return PhEngine::getInstance().getSubsystem<PhResourceServer>();
}

void PhAssetInstancer::register3d(const std::string &typeName,
                                  Node3dFactory factory) {
  _factories3d[typeName] = std::move(factory);
}

void PhAssetInstancer::register2d(const std::string &typeName,
                                  Node2dFactory factory) {
  _factories2d[typeName] = std::move(factory);
}

void PhAssetInstancer::registerFileImporter3d(const std::string &extension,
                                              Node3dFactory importer) {
  std::string ext = extension;
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  _fileImporters3d[ext] = std::move(importer);
}

void PhAssetInstancer::unregisterFileImporter3d(const std::string &extension) {
  std::string ext = extension;
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  _fileImporters3d.erase(ext);
}

bool PhAssetInstancer::hasFileImporter3d(const std::string &extension) const {
  std::string ext = extension;
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return _fileImporters3d.contains(ext);
}

PhAssetInstancer::Node3dFactory
PhAssetInstancer::lookup3d(const std::string &typeName) const {
  return lookupByType(_factories3d, typeName);
}

PhAssetInstancer::Node2dFactory
PhAssetInstancer::lookup2d(const std::string &typeName) const {
  return lookupByType(_factories2d, typeName);
}

std::shared_ptr<PhResource>
PhAssetInstancer::resolveResource(const PhDropPayload &payload) {
  auto *rs = resourceServer();
  if (!rs)
    return nullptr;

  if (payload.kind == PhDropPayload::Kind::Object)
    return rs->getById(payload.objectId);

  auto *as = assetServer();
  if (!as)
    return nullptr;
  const PhAsset *asset = as->getByPath(payload.path);
  if (!asset)
    return nullptr;
  as->openAsset(payload.path, rs);

  // A plain "#<localId>" fragment targets a container subresource; a "mesh:"
  // fragment is a 3D instancing hint, not a resource id.
  if (!payload.fragment.empty() && payload.fragment.rfind("mesh:", 0) != 0)
    return rs->getById(asset->id + "#" + payload.fragment);
  return rs->getById(asset->id);
}

// ---------------------------------------------------------------------------
// 3D
// ---------------------------------------------------------------------------
namespace {

std::shared_ptr<PhSceneContainer3dResource>
loadContainer(PhAssetInstancer &self, const std::string &assetPath) {
  auto *rs = self.resourceServer();
  if (!rs)
    return nullptr;
  if (auto *as = self.assetServer()) {
    if (const PhAsset *asset = as->getByPath(assetPath)) {
      as->openAsset(assetPath, rs);
      return std::dynamic_pointer_cast<PhSceneContainer3dResource>(
          rs->getById(asset->id));
    }
  }
  // Headless fallback: load the file directly into the resource server.
  auto container = rs->create<PhSceneContainer3dResource>(assetPath);
  if (container && !container->isLoaded())
    container->loadFromFile(assetPath);
  if (container)
    container->publishInto(*rs);
  return container;
}

} // namespace

PhNode3d *PhAssetInstancer::instantiate3d(const PhDropPayload &payload) {
  if (endsWith(payload.path, ".prefab"))
    return PhScene3dArchive::instantiatePrefab(payload.path);

  // Plugin-registered whole-file importers (e.g. MuJoCo MJCF) take precedence
  // over built-in container handling. This handles both a raw file drop and an
  // imported .asset whose backing source file has a registered importer.
  {
    std::string importPath = payload.path;
    if (auto *as = assetServer()) {
      if (const PhAsset *asset = as->getByPath(payload.path);
          asset && !_fileImporters3d.contains(extensionOf(importPath)))
        importPath = PhAssetServer::resolveSource(*asset);
    }
    if (auto it = _fileImporters3d.find(extensionOf(importPath));
        it != _fileImporters3d.end()) {
      // Keep `path` on the asset so the importer can reach its published
      // subresources; the file it reads travels separately.
      PhDropPayload p = payload;
      p.sourcePath = importPath;
      return it->second(p, *this);
    }
  }

  if (auto factory = lookup3d(payload.typeName))
    return factory(payload, *this);

  // Built-in: a 3D scene container becomes either a single mesh node (when a
  // "mesh:<id>" fragment selects one primitive) or its full node hierarchy.
  auto container = loadContainer(*this, payload.path);
  if (!container || !container->isLoaded())
    return nullptr;

  const std::string baseName = stemOf(payload.path);
  if (payload.fragment.rfind("mesh:", 0) == 0) {
    const std::string meshId = payload.fragment.substr(5);
    for (const auto &prim : container->getPrimitives()) {
      if (prim.meshId != meshId)
        continue;
      auto *node = new PhNode3d(baseName);
      auto meshComp = std::make_shared<PhMeshComponent3d>();
      meshComp->setMesh(
          PhSharedRef<PhMesh3dResource>(container->getMesh(prim.meshId)));
      node->addComponent(std::move(meshComp));
      auto mr = std::make_shared<PhMeshRendererComponent3d>();
      std::vector<std::shared_ptr<PhMaterial3dResource>> mats;
      if (auto m = container->getMaterial(prim.materialId))
        mats.push_back(std::move(m));
      mr->setMaterials(std::move(mats));
      node->addComponent(std::move(mr));
      return node;
    }
    return nullptr;
  }
  return PhScene3dArchive::instantiateContainer(*container);
}

// ---------------------------------------------------------------------------
// 2D
// ---------------------------------------------------------------------------
PhNode2d *PhAssetInstancer::instantiate2d(const PhDropPayload &payload,
                                          const PhVector2f *position) {
  PhNode2d *node = nullptr;

  if (endsWith(payload.path, ".prefab")) {
    node = PhScene2dArchive::instantiatePrefab(payload.path);
  } else if (auto factory = lookup2d(payload.typeName)) {
    node = factory(payload, *this);
  } else if (auto *as = assetServer()) {
    // Built-in: a texture becomes a sprite node sized to its native image.
    if (const PhAsset *asset = as->getByPath(payload.path)) {
      PhImage image;
      if (image.load(PhAssetServer::resolveSource(*asset).c_str()) &&
          image.isValid()) {
        if (auto texture = std::dynamic_pointer_cast<PhTextureResource>(
                resolveResource(payload))) {
          node = new PhNode2d(stemOf(payload.path));
          node->setSize(PhVector2f(static_cast<float>(image.width()),
                                   static_cast<float>(image.height())));
          // Source/renderer split: a sprite source supplies the texture, the
          // renderer draws it.
          auto sprite = std::make_shared<PhSpriteComponent2d>();
          sprite->setTexture(texture);
          node->addComponent(sprite);
          node->addComponent(std::make_shared<PhRendererComponent2d>());
        }
      }
    }
  }

  if (node && position)
    node->setPosition(*position);
  return node;
}
