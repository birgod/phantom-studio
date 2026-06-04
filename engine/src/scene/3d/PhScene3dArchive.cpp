#include "PhScene3dArchive.hpp"
#include "PhAssetServer.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhFile.hpp"
#include "PhNode3d.hpp"
#include "PhObject.hpp"
#include "PhReflectionArchive.hpp"
#include "PhResourceServer.hpp"
#include "PhScene3d.hpp"
#include "PhTransform.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"

namespace {

// Bridge object references <-> stable ids using the resource/asset servers.
PhArchiveRefResolver makeResolver(PhResourceServer *rs, PhAssetServer *as) {
  PhArchiveRefResolver r;
  r.idOf = [](const PhVariant &v) -> std::string {
    if (auto sp = v.getObjectRef())
      return std::static_pointer_cast<PhObject>(sp)->getId();
    return {};
  };
  r.resolve = [rs, as](const std::string &id, PhTypeInfo *type) -> PhVariant {
    if (id.empty())
      return {};
    PhResourceServer *res =
        rs ? rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
    PhAssetServer *assets =
        as ? as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
    if (!res)
      return {};
    auto obj = res->getById(id);
    if (!obj && assets) {
      assets->openAssetById(id, res);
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

PhArchive saveNodeImpl(const PhNode3d &node, const PhArchiveRefResolver &refs) {
  PhTypeInfo *nodeType = PhTypeRegistry::getType(&typeid(node));
  if (!nodeType)
    nodeType = PhTypeRegistry::getType<PhNode3d>();

  PhArchive n =
      PhReflectionArchive::save(const_cast<PhNode3d *>(&node), nodeType, &refs);

  n["transform"] = PhReflectionArchive::save(
      const_cast<PhTransformf *>(&node.transform()),
      PhTypeRegistry::getType<PhTransformf>(), &refs);

  PhArchive comps = PhArchive::array();
  for (auto *c : node.getAllComponents()) {
    if (PhTypeInfo *ct = PhTypeRegistry::getType(&typeid(*c)))
      comps.push(PhReflectionArchive::save(c, ct, &refs));
  }
  n["components"] = std::move(comps);

  PhArchive children = PhArchive::array();
  for (auto *child : node.getChildren())
    if (child && !child->hasFlag(PhNodeFlag::NotSerializable))
      children.push(saveNodeImpl(*child, refs));
  n["children"] = std::move(children);

  return n;
}

PhNode3d *createNodeImpl(const PhArchive &node,
                         const PhArchiveRefResolver &refs) {
  auto *n = new PhNode3d();
  PhReflectionArchive::load(n, PhTypeRegistry::getType<PhNode3d>(), node, &refs);

  if (const PhArchive *t = node.find("transform"))
    PhReflectionArchive::load(&n->transform(),
                              PhTypeRegistry::getType<PhTransformf>(), *t,
                              &refs);

  if (const PhArchive *comps = node.find("components"); comps && comps->isArray())
    for (const auto &elem : comps->elements()) {
      PhVariant cv = PhReflectionArchive::create(elem, &refs);
      if (auto sp = cv.getObjectRef())
        n->addComponent(std::static_pointer_cast<PhComponent3d>(sp));
    }

  if (const PhArchive *ch = node.find("children"); ch && ch->isArray())
    for (const auto &elem : ch->elements())
      if (auto *child = createNodeImpl(elem, refs))
        n->addChild(child);

  return n;
}

} // namespace

PhArchive PhScene3dArchive::saveNode(const PhNode3d &node) {
  return saveNodeImpl(node, makeResolver(nullptr, nullptr));
}

PhNode3d *PhScene3dArchive::createNode(const PhArchive &node) {
  return createNodeImpl(node, makeResolver(nullptr, nullptr));
}

PhArchive PhScene3dArchive::saveScene(const PhScene3d &scene) {
  PhArchiveRefResolver refs = makeResolver(nullptr, nullptr);
  PhArchive root = PhReflectionArchive::save(
      const_cast<PhScene3d *>(&scene), PhTypeRegistry::getType<PhScene3d>(),
      &refs);

  PhArchive nodes = PhArchive::array();
  for (auto *child : scene.getRootNode()->getChildren())
    if (child && !child->hasFlag(PhNodeFlag::NotSerializable))
      nodes.push(saveNodeImpl(*child, refs));
  root["nodes"] = std::move(nodes);
  return root;
}

bool PhScene3dArchive::loadScene(PhScene3d &scene, const PhArchive &node,
                                 PhResourceServer *rs, PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchiveRefResolver refs = makeResolver(rs, as);
  PhReflectionArchive::load(&scene, PhTypeRegistry::getType<PhScene3d>(), node,
                            &refs);

  auto *root = scene.getRootNode();
  while (root->getChildCount() > 0)
    root->removeChild(root->getChild(0));

  if (const PhArchive *nodes = node.find("nodes"); nodes && nodes->isArray())
    for (const auto &elem : nodes->elements())
      if (auto *child = createNodeImpl(elem, refs))
        root->addChild(child);

  if (!scene.getActiveCamera())
    if (auto *cam = root->getComponentInChildren<PhCameraComponent3d>())
      scene.setActiveCamera(cam);

  return true;
}

namespace {
PhArchive::Format formatForScene(const std::string &path) {
  if (path.ends_with(".scene"))
    return PhArchive::Format::YAML;
  return PhArchive::inferFormat(path);
}
} // namespace

bool PhScene3dArchive::saveToFile(const PhScene3d &scene,
                                  const std::string &path) {
  PhFile file(path);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(saveScene(scene).dump(formatForScene(path)));
}

bool PhScene3dArchive::loadFromFile(PhScene3d &scene, const std::string &path,
                                    PhResourceServer *rs, PhAssetServer *as) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return false;
  bool ok = false;
  PhArchive node = PhArchive::parse(file.readAll(), formatForScene(path), &ok);
  if (!ok)
    return false;
  return loadScene(scene, node, rs, as);
}
