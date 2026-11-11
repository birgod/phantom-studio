#include "PhSceneCompositeArchive.hpp"
#include "PhArchiveFile.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include "PhFile.hpp"
#include "PhLayer.hpp"
#include "PhLayerComponent.hpp"
#include "PhObject.hpp"
#include "PhReflectionArchive.hpp"
#include "PhResourceServer.hpp"
#include "PhSceneComposite.hpp"
#include "PhSceneIdRemap.hpp"
#include "PhTypeChain.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <algorithm>

namespace {

PhArchiveRefResolver makeResolver(PhAssetServer *as) {
  PhArchiveRefResolver r;
  r.idOf = [](const PhVariant &v) -> std::string {
    if (auto sp = v.getObjectRef())
      return std::static_pointer_cast<PhObject>(sp)->getId();
    return {};
  };
  r.resolve = [as](const std::string &id, PhTypeInfo *type) -> PhVariant {
    if (id.empty())
      return {};
    auto *res = PhEngine::getInstance().getSubsystem<PhResourceServer>();
    PhAssetServer *assets =
        as ? as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
    if (!res)
      return {};
    auto obj = res->getById(id);
    if (!obj && assets) {
      assets->openAssetById(id);
      obj = res->getById(id);
    }
    if (!obj)
      return {};
    return PhVariant::fromSharedPtr(std::static_pointer_cast<void>(obj),
                                    type ? &type->getTypeInfo()
                                         : &typeid(void));
  };
  return r;
}

PhArchive saveLayerImpl(const PhLayer &node, const PhArchiveRefResolver &refs) {
  PhTypeInfo *nodeType = node.getTypeInfo();
  if (!nodeType)
    nodeType = PhTypeRegistry::getType<PhLayer>();

  PhArchive n =
      PhReflectionArchive::save(const_cast<PhLayer *>(&node), nodeType, &refs);

  PhArchive comps = PhArchive::array();
  for (auto *c : node.getAllComponents()) {
    if (c->hasFlag(PhComponentFlag::EditorOnly))
      continue;
    if (PhTypeInfo *ct = c->getTypeInfo())
      comps.push(PhReflectionArchive::save(c, ct, &refs));
  }
  n["components"] = std::move(comps);

  PhArchive children = PhArchive::array();
  for (auto *child : node.getChildren())
    if (child && !child->hasFlag(PhLayerFlag::NotSerializable))
      children.push(saveLayerImpl(*child, refs));
  n["children"] = std::move(children);

  return n;
}

std::unique_ptr<PhLayer> createLayerImpl(const PhArchive &node,
                                         const PhArchiveRefResolver &refs) {
  auto n = std::make_unique<PhLayer>();
  PhReflectionArchive::load(n.get(), PhTypeRegistry::getType<PhLayer>(), node,
                            &refs);

  if (const PhArchive *comps = node.find("components");
      comps && comps->isArray())
    for (const auto &elem : comps->elements()) {
      PhVariant cv = PhReflectionArchive::create(elem, &refs);
      if (auto sp = cv.getObjectRef())
        n->addComponent(std::static_pointer_cast<PhLayerComponent>(sp));
    }

  if (const PhArchive *ch = node.find("children"); ch && ch->isArray())
    for (const auto &elem : ch->elements())
      if (auto child = createLayerImpl(elem, refs))
        n->addChild(std::move(child));

  return n;
}

} // namespace

PhArchive PhSceneCompositeArchive::saveLayer(const PhLayer &node) {
  return saveLayerImpl(node, makeResolver(nullptr));
}

std::unique_ptr<PhLayer>
PhSceneCompositeArchive::createLayer(const PhArchive &node) {
  return createLayerImpl(node, makeResolver(nullptr));
}

std::unique_ptr<PhLayer>
PhSceneCompositeArchive::instantiateLayer(const PhArchive &node) {
  PhArchive fresh = node;
  PhSceneIdRemap::freshen(fresh);
  return createLayerImpl(fresh, makeResolver(nullptr));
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
  PhArchiveRefResolver refs = makeResolver(nullptr);
  PhArchive root = PhReflectionArchive::save(
      const_cast<PhSceneComposite *>(&scene),
      PhTypeRegistry::getType<PhSceneComposite>(), &refs);
  // A scene is named by its asset's file (PhSceneServer); a copy here would
  // only go stale when the file is renamed.
  root.remove("name");

  PhArchive nodes = PhArchive::array();
  for (auto *child : scene.getRootLayer()->getChildren())
    if (child && !child->hasFlag(PhLayerFlag::NotSerializable))
      nodes.push(saveLayerImpl(*child, refs));
  root["nodes"] = std::move(nodes);
  return root;
}

bool PhSceneCompositeArchive::loadScene(PhSceneComposite &scene,
                                        const PhArchive &node,
                                        PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchiveRefResolver refs = makeResolver(as);
  PhReflectionArchive::load(&scene, PhTypeRegistry::getType<PhSceneComposite>(),
                            node, &refs);

  auto *root = scene.getRootLayer();
  while (root->getChildCount() > 0)
    root->takeChild(root->getChild(0));

  if (const PhArchive *nodes = node.find("nodes"); nodes && nodes->isArray())
    for (const auto &elem : nodes->elements())
      if (auto child = createLayerImpl(elem, refs))
        root->addChild(std::move(child));

  return true;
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
