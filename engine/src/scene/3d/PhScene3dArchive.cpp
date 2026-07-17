#include "PhScene3dArchive.hpp"
#include "PhAssetServer.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhFile.hpp"
#include "PhMaterial3dResource.hpp"
#include "PhMesh3dResource.hpp"
#include "PhMeshComponent3d.hpp"
#include "PhMeshRendererComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhObject.hpp"
#include "PhPbrMaterial3dResource.hpp"
#include "PhRef.hpp"
#include "PhReflectionArchive.hpp"
#include "PhResourceServer.hpp"
#include "PhScene3d.hpp"
#include "PhSceneContainer3dResource.hpp"
#include "PhSceneIdRemap.hpp"
#include "PhTransform.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <unordered_set>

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
    const std::type_info *ti = type ? &type->getTypeInfo() : &typeid(void);

    // Generic id resolution. A container's subresources (id "<owner>#<local>")
    // are published into the ResourceServer when their owner asset is opened,
    // so the only special handling is knowing which asset to open on a cache
    // miss — the owner is the id up to '#'.
    auto obj = res->getById(id);
    if (!obj && assets) {
      const auto hash = id.find('#');
      const std::string owner =
          hash == std::string::npos ? id : id.substr(0, hash);
      assets->openAssetById(owner, res);
      obj = res->getById(id);
    }
    if (!obj)
      return {};
    return PhVariant::fromSharedPtr(std::static_pointer_cast<void>(obj), ti);
  };
  return r;
}

PhArchive saveNodeImpl(const PhNode3d &node, const PhArchiveRefResolver &refs) {
  PhTypeInfo *nodeType = PhTypeRegistry::getType(&typeid(node));
  if (!nodeType)
    nodeType = PhTypeRegistry::getType<PhNode3d>();

  PhArchive n =
      PhReflectionArchive::save(const_cast<PhNode3d *>(&node), nodeType, &refs);

  PhArchive comps = PhArchive::array();
  for (auto *c : node.getAllComponents()) {
    if (c->hasFlag(PhComponentFlag::EditorOnly))
      continue;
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
  PhReflectionArchive::load(n, PhTypeRegistry::getType<PhNode3d>(), node,
                            &refs);

  if (const PhArchive *comps = node.find("components");
      comps && comps->isArray())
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

namespace {

// One mesh (geometry) + renderer (materials) pair per primitive, referencing
// the container's published mesh + material (which already carry stable global
// ids). Split mirrors Unity's MeshFilter/MeshRenderer.
void addPrimitiveComponents(PhNode3d &node,
                            const PhSceneContainer3dResource &container,
                            const PhSceneContainer3dResource::Primitive &prim) {
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhSharedRef<PhMesh3dResource>(container.getMesh(prim.meshId)));
  node.addComponent(std::move(mesh));

  auto mr = std::make_shared<PhMeshRendererComponent3d>();
  std::vector<std::shared_ptr<PhMaterial3dResource>> materials;
  if (auto mat = container.getMaterial(prim.materialId))
    materials.push_back(std::move(mat));
  mr->setMaterials(std::move(materials));
  node.addComponent(std::move(mr));
}

PhNode3d *buildContainerNode(const PhSceneContainer3dResource &container,
                             const PhSceneContainer3dResource::Node &cnode) {
  auto *node = new PhNode3d(cnode.name);
  node->transform() = cnode.transform;

  // Single bare primitive: render on this node directly; otherwise give each
  // primitive its own child node (one mesh per node).
  if (cnode.primitiveIds.size() == 1 && cnode.childIds.empty()) {
    if (const auto *prim = container.getPrimitive(cnode.primitiveIds[0]))
      addPrimitiveComponents(*node, container, *prim);
  } else {
    for (const auto &primId : cnode.primitiveIds) {
      const auto *prim = container.getPrimitive(primId);
      if (!prim)
        continue;
      auto *child = new PhNode3d(prim->id);
      addPrimitiveComponents(*child, container, *prim);
      node->addChild(child);
    }
  }

  for (const auto &childId : cnode.childIds)
    if (const auto *child = container.getNode(childId))
      node->addChild(buildContainerNode(container, *child));

  return node;
}

} // namespace

PhNode3d *PhScene3dArchive::instantiateContainer(
    const PhSceneContainer3dResource &container) {
  const auto &nodes = container.getNodes();
  if (nodes.empty()) {
    // No explicit hierarchy: synthesize one node holding every primitive.
    if (container.getPrimitives().empty())
      return nullptr;
    PhSceneContainer3dResource::Node synthetic;
    synthetic.name = "Model";
    for (const auto &prim : container.getPrimitives())
      synthetic.primitiveIds.push_back(prim.id);
    return buildContainerNode(container, synthetic);
  }

  // Roots = nodes never referenced as another node's child.
  std::unordered_set<std::string> childIds;
  for (const auto &n : nodes)
    for (const auto &c : n.childIds)
      childIds.insert(c);
  std::vector<const PhSceneContainer3dResource::Node *> roots;
  for (const auto &n : nodes)
    if (!childIds.contains(n.id))
      roots.push_back(&n);
  if (roots.empty())
    return nullptr;

  if (roots.size() == 1)
    return buildContainerNode(container, *roots[0]);

  // Multiple roots: wrap them under one node.
  auto *wrapper = new PhNode3d("Model");
  for (const auto *root : roots)
    wrapper->addChild(buildContainerNode(container, *root));
  return wrapper;
}

PhArchive PhScene3dArchive::saveNode(const PhNode3d &node) {
  return saveNodeImpl(node, makeResolver(nullptr, nullptr));
}

PhNode3d *PhScene3dArchive::createNode(const PhArchive &node) {
  return createNodeImpl(node, makeResolver(nullptr, nullptr));
}

PhNode3d *PhScene3dArchive::instantiateNode(const PhArchive &node) {
  PhArchive fresh = node;
  PhSceneIdRemap::freshen(fresh);
  return createNodeImpl(fresh, makeResolver(nullptr, nullptr));
}

PhArchive PhScene3dArchive::saveScene(const PhScene3d &scene) {
  PhArchiveRefResolver refs = makeResolver(nullptr, nullptr);
  PhArchive root =
      PhReflectionArchive::save(const_cast<PhScene3d *>(&scene),
                                PhTypeRegistry::getType<PhScene3d>(), &refs);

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
  while (root->getChildCount() > 0) {
    auto *child = root->getChild(0);
    root->removeChild(child);
    delete child;
  }

  if (const PhArchive *nodes = node.find("nodes"); nodes && nodes->isArray())
    for (const auto &elem : nodes->elements())
      if (auto *child = createNodeImpl(elem, refs))
        root->addChild(child);

  if (!scene.getRuntimeCamera())
    if (auto *cam = root->getComponentInChildren<PhCameraComponent3d>())
      scene.setRuntimeCamera(cam);

  return true;
}

namespace {
PhArchive::Format formatForScene(const std::string &path) {
  if (path.ends_with(".scene") || path.ends_with(".prefab"))
    return PhArchive::Format::YAML;
  return PhArchive::inferFormat(path);
}
} // namespace

bool PhScene3dArchive::savePrefab(const PhNode3d &node,
                                  const std::string &path) {
  PhFile file(path);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  return file.write(saveNode(node).dump(formatForScene(path)));
}

PhNode3d *PhScene3dArchive::instantiatePrefab(const std::string &path) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return nullptr;
  bool ok = false;
  PhArchive node = PhArchive::parse(file.readAll(), formatForScene(path), &ok);
  if (!ok)
    return nullptr;
  return instantiateNode(node);
}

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
