#include "PhScene2dArchive.hpp"
#include "PhArchiveFile.hpp"
#include "PhAssetServer.hpp"
#include "PhComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhFile.hpp"
#include "PhNode2d.hpp"
#include "PhObject.hpp"
#include "PhReflectionArchive.hpp"
#include "PhResourceServer.hpp"
#include "PhScene2d.hpp"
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

PhArchive saveNodeImpl(const PhNode2d &node, const PhArchiveRefResolver &refs) {
  PhTypeInfo *nodeType = node.getTypeInfo();
  if (!nodeType)
    nodeType = PhTypeRegistry::getType<PhNode2d>();

  PhArchive n =
      PhReflectionArchive::save(const_cast<PhNode2d *>(&node), nodeType, &refs);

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
    if (child && !child->hasFlag(PhNode2dFlag::NotSerializable))
      children.push(saveNodeImpl(*child, refs));
  n["children"] = std::move(children);

  return n;
}

std::unique_ptr<PhNode2d> createNodeImpl(const PhArchive &node,
                                         const PhArchiveRefResolver &refs) {
  auto n = std::make_unique<PhNode2d>();
  PhReflectionArchive::load(n.get(), PhTypeRegistry::getType<PhNode2d>(), node,
                            &refs);

  if (const PhArchive *comps = node.find("components");
      comps && comps->isArray())
    for (const auto &elem : comps->elements()) {
      PhVariant cv = PhReflectionArchive::create(elem, &refs);
      if (auto sp = cv.getObjectRef())
        n->addComponent(std::static_pointer_cast<PhComponent2d>(sp));
    }

  if (const PhArchive *ch = node.find("children"); ch && ch->isArray())
    for (const auto &elem : ch->elements())
      if (auto child = createNodeImpl(elem, refs))
        n->addChild(std::move(child));

  return n;
}

} // namespace

PhArchive PhScene2dArchive::saveNode(const PhNode2d &node) {
  return saveNodeImpl(node, makeResolver(nullptr));
}

std::unique_ptr<PhNode2d> PhScene2dArchive::createNode(const PhArchive &node) {
  return createNodeImpl(node, makeResolver(nullptr));
}

std::unique_ptr<PhNode2d> PhScene2dArchive::instantiateNode(const PhArchive &node) {
  PhArchive fresh = node;
  PhSceneIdRemap::freshen(fresh);
  return createNodeImpl(fresh, makeResolver(nullptr));
}

PhArchive PhScene2dArchive::saveComponent(const PhComponent2d &component) {
  PhTypeInfo *type = component.getTypeInfo();
  if (!type)
    return {};
  PhArchiveRefResolver refs = makeResolver(nullptr);
  return PhReflectionArchive::save(const_cast<PhComponent2d *>(&component),
                                   type, &refs);
}

std::shared_ptr<PhComponent2d>
PhScene2dArchive::instantiateComponent(const PhArchive &component) {
  PhArchive fresh = component;
  PhSceneIdRemap::freshen(fresh);
  PhArchiveRefResolver refs = makeResolver(nullptr);
  PhVariant created = PhReflectionArchive::create(fresh, &refs);
  auto object = created.getObjectRef();
  PhTypeInfo *type = PhTypeRegistry::getType(&created.getTypeInfo());
  void *base =
      object && type
          ? PhTypeChain::upcast(type, PhTypeRegistry::getType<PhComponent2d>(),
                                object.get())
          : nullptr;
  if (!base)
    return nullptr;
  return std::shared_ptr<PhComponent2d>(object,
                                        static_cast<PhComponent2d *>(base));
}

PhArchive PhScene2dArchive::saveScene(const PhScene2d &scene) {
  PhArchiveRefResolver refs = makeResolver(nullptr);
  PhArchive root =
      PhReflectionArchive::save(const_cast<PhScene2d *>(&scene),
                                PhTypeRegistry::getType<PhScene2d>(), &refs);
  // A scene is named by its asset's file (PhSceneServer); a copy here would
  // only go stale when the file is renamed.
  root.remove("name");

  PhArchive nodes = PhArchive::array();
  for (auto *child : scene.getRootNode()->getChildren())
    if (child && !child->hasFlag(PhNode2dFlag::NotSerializable))
      nodes.push(saveNodeImpl(*child, refs));
  root["nodes"] = std::move(nodes);
  return root;
}

bool PhScene2dArchive::loadScene(PhScene2d &scene, const PhArchive &node,
                                 PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchiveRefResolver refs = makeResolver(as);
  PhReflectionArchive::load(&scene, PhTypeRegistry::getType<PhScene2d>(), node,
                            &refs);

  auto *root = scene.getRootNode();
  while (root->getChildCount() > 0)
    root->takeChild(root->getChild(0));

  if (const PhArchive *nodes = node.find("nodes"); nodes && nodes->isArray())
    for (const auto &elem : nodes->elements())
      if (auto child = createNodeImpl(elem, refs))
        root->addChild(std::move(child));

  return true;
}

namespace {
PhArchive::Format formatForScene(const std::string &path) {
  if (path.ends_with(".scene") || path.ends_with(".prefab"))
    return PhArchive::Format::YAML;
  return PhArchive::inferFormat(path);
}

// Before format 2 the first sibling was in front; now the last one is.
void reverseSiblings(PhArchive &list) {
  if (!list.isArray())
    return;
  auto &nodes = list.elements();
  std::reverse(nodes.begin(), nodes.end());
  for (auto &node : nodes)
    if (node.has("children"))
      reverseSiblings(node["children"]);
}

// `list` names the member holding the top-level nodes: "nodes" in a scene,
// "children" in a prefab (the file is one node).
std::optional<PhArchive> readFile(const std::string &path, const char *list) {
  std::optional<PhArchive> document =
      PhArchiveFile::read(path, formatForScene(path));
  if (document && PhArchiveFile::versionOf(*document) < 2 &&
      document->has(list))
    reverseSiblings((*document)[list]);
  return document;
}
} // namespace

bool PhScene2dArchive::savePrefab(const PhNode2d &node,
                                  const std::string &path) {
  return PhArchiveFile::write(path, saveNode(node), formatForScene(path));
}

std::unique_ptr<PhNode2d>
PhScene2dArchive::instantiatePrefab(const std::string &path) {
  const std::optional<PhArchive> node = readFile(path, "children");
  if (!node)
    return nullptr;
  return instantiateNode(*node);
}

bool PhScene2dArchive::saveToFile(const PhScene2d &scene,
                                  const std::string &path) {
  return PhArchiveFile::write(path, saveScene(scene), formatForScene(path));
}

bool PhScene2dArchive::loadFromFile(PhScene2d &scene, const std::string &path,
                                    PhAssetServer *as) {
  const std::optional<PhArchive> node = readFile(path, "nodes");
  if (!node)
    return false;
  return loadScene(scene, *node, as);
}

bool PhScene2dArchive::instantiateScene(PhScene2d &scene, const PhArchive &node,
                                        PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchive fresh = node;
  PhSceneIdRemap::freshen(fresh);
  return loadScene(scene, fresh, as);
}

bool PhScene2dArchive::instantiateSceneFromFile(PhScene2d &scene,
                                                const std::string &path,
                                                PhAssetServer *as) {
  const std::optional<PhArchive> node = readFile(path, "nodes");
  if (!node)
    return false;
  return instantiateScene(scene, *node, as);
}
