#include "scene/composite/PhSceneCompositeArchive.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhObject.hpp"
#include "os/PhFile.hpp"
#include "reflection/PhTypeChain.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/PhSceneIdRemap.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>

namespace {

PhArchiveRefResolver makeResolver(PhAssetServer *as) {
  return PhSceneNodeArchive::resolver(nullptr, as);
}

std::unique_ptr<PhSceneNode> makeLayer() { return std::make_unique<PhLayer>(); }

PhArchive saveLayerImpl(const PhLayer &node, const PhArchiveRefResolver &refs) {
  return PhSceneNodeArchive::saveNode(node, refs);
}

std::unique_ptr<PhLayer> createLayerImpl(const PhArchive &node,
                                         const PhArchiveRefResolver &refs) {
  return std::unique_ptr<PhLayer>(static_cast<PhLayer *>(
      PhSceneNodeArchive::createNode(node, refs, makeLayer).release()));
}

} // namespace

PhArchive PhSceneCompositeArchive::saveLayer(const PhLayer &node) {
  return saveLayerImpl(node, makeResolver(nullptr));
}

std::unique_ptr<PhLayer>
PhSceneCompositeArchive::createLayer(const PhArchive &node) {
  PhArchiveRefResolver refs = makeResolver(nullptr);
  auto layer = createLayerImpl(node, refs);
  refs.runDeferred();
  return layer;
}

std::unique_ptr<PhLayer>
PhSceneCompositeArchive::instantiateLayer(const PhArchive &node) {
  PhArchive fresh = node;
  PhSceneIdRemap::freshen(fresh);
  PhArchiveRefResolver refs = makeResolver(nullptr);
  auto layer = createLayerImpl(fresh, refs);
  refs.runDeferred();
  return layer;
}

PhArchive
PhSceneCompositeArchive::saveComponent(const PhLayerComponent &component) {
  PhTypeInfo *type = component.getTypeInfo();
  if (!type)
    return {};
  PhArchiveRefResolver refs = makeResolver(nullptr);
  return PhReflectionArchive::save(const_cast<PhLayerComponent *>(&component),
                                   type, &refs);
}

std::shared_ptr<PhLayerComponent>
PhSceneCompositeArchive::instantiateComponent(const PhArchive &component) {
  PhArchive fresh = component;
  PhSceneIdRemap::freshen(fresh);
  PhArchiveRefResolver refs = makeResolver(nullptr);
  PhVariant created = PhReflectionArchive::create(fresh, &refs);
  auto object = created.getObjectRef();
  PhTypeInfo *type = PhTypeRegistry::getType(&created.getTypeInfo());
  void *base =
      object && type
          ? PhTypeChain::upcast(
                type, PhTypeRegistry::getType<PhLayerComponent>(), object.get())
          : nullptr;
  if (!base)
    return nullptr;
  return std::shared_ptr<PhLayerComponent>(
      object, static_cast<PhLayerComponent *>(base));
}

PhArchive PhSceneCompositeArchive::saveScene(const PhSceneComposite &scene) {
  return PhSceneNodeArchive::saveScene(
      scene, PhTypeRegistry::getType<PhSceneComposite>(),
      *scene.getRootLayer());
}

bool PhSceneCompositeArchive::loadScene(PhSceneComposite &scene,
                                        const PhArchive &node,
                                        PhAssetServer *as) {
  return PhSceneNodeArchive::loadScene(
      scene, PhTypeRegistry::getType<PhSceneComposite>(), *scene.getRootLayer(),
      node, makeLayer, nullptr, as);
}

namespace {
PhArchive::Format formatForScene(const std::string &path) {
  if (path.ends_with(".scene") || path.ends_with(".prefab"))
    return PhArchive::Format::YAML;
  return PhArchive::inferFormat(path);
}

std::optional<PhArchive> readFile(const std::string &path) {
  return PhArchiveFile::read(path, formatForScene(path));
}
} // namespace

bool PhSceneCompositeArchive::savePrefab(const PhLayer &node,
                                         const std::string &path) {
  return PhArchiveFile::write(path, saveLayer(node), formatForScene(path));
}

std::unique_ptr<PhLayer>
PhSceneCompositeArchive::instantiatePrefab(const std::string &path) {
  const std::optional<PhArchive> node = readFile(path);
  if (!node)
    return nullptr;
  return instantiateLayer(*node);
}

bool PhSceneCompositeArchive::saveToFile(const PhSceneComposite &scene,
                                         const std::string &path) {
  return PhArchiveFile::write(path, saveScene(scene), formatForScene(path));
}

bool PhSceneCompositeArchive::loadFromFile(PhSceneComposite &scene,
                                           const std::string &path,
                                           PhAssetServer *as) {
  const std::optional<PhArchive> node = readFile(path);
  if (!node)
    return false;
  return loadScene(scene, *node, as);
}

bool PhSceneCompositeArchive::instantiateScene(PhSceneComposite &scene,
                                               const PhArchive &node,
                                               PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchive fresh = node;
  PhSceneIdRemap::freshen(fresh);
  return loadScene(scene, fresh, as);
}

bool PhSceneCompositeArchive::instantiateSceneFromFile(PhSceneComposite &scene,
                                                       const std::string &path,
                                                       PhAssetServer *as) {
  const std::optional<PhArchive> node = readFile(path);
  if (!node)
    return false;
  return instantiateScene(scene, *node, as);
}
