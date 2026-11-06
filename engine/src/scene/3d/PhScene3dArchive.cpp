#include "PhScene3dArchive.hpp"
#include "PhAnimationClipResource.hpp"
#include "PhAnimationComponent3d.hpp"
#include "PhArchiveFile.hpp"
#include "PhAsset.hpp"
#include "PhAssetServer.hpp"
#include "PhBonesComponent3d.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhFile.hpp"
#include "PhLog.hpp"
#include "PhMaterial3dResource.hpp"
#include "PhMesh3dResource.hpp"
#include "PhMeshComponent3d.hpp"
#include "PhMeshRendererComponent3d.hpp"
#include "PhMorphTargetsComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhObject.hpp"
#include "PhObjectRegistry.hpp"
#include "PhPbrMaterial3dResource.hpp"
#include "PhRef.hpp"
#include "PhReflectionArchive.hpp"
#include "PhResourceServer.hpp"
#include "PhScene3d.hpp"
#include "PhSceneContainer3dResource.hpp"
#include "PhSceneIdRemap.hpp"
#include "PhSkin3dResource.hpp"
#include "PhSkinComponent3d.hpp"
#include "PhTransform.hpp"
#include "PhTypeChain.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <functional>
#include <map>
#include <unordered_set>

namespace {

// Bridge object references <-> stable ids using the resource/asset servers.
// `capture` records every reference written (in-process round trips reconnect
// through it); `lookup` is consulted before the servers when restoring.
PhArchiveRefResolver makeResolver(PhResourceServer *rs, PhAssetServer *as,
                                  PhArchiveRefTable *capture = nullptr,
                                  const PhArchiveRefTable *lookup = nullptr) {
  PhArchiveRefResolver r;
  r.idOf = [capture, next = std::make_shared<uint64_t>(0)](
               const PhVariant &v) -> std::string {
    // A PhRef getter yields a raw-pointer variant (getObjectRef() reads only
    // shared/weak holders), so fall back to the raw pointer -- otherwise an
    // object reference serializes as an empty id and is silently lost on load.
    auto sp = v.getObjectRef();
    PhObject *obj =
        sp ? static_cast<PhObject *>(sp.get())
           : (v.isRawRef() ? static_cast<PhObject *>(v.getRawPtr()) : nullptr);
    if (!obj)
      return {};
    std::string id = obj->getId();
    if (!capture) {
      // Persisting a reference to an object with no id writes a key nothing can
      // resolve, so the reference is silently gone on load. Importers that
      // generate resources in memory (MJCF -> meshes/materials) hit this.
      if (id.empty())
        PH_LOG_WARN("PhScene3dArchive: reference to an object without an id is "
                    "not restorable from a saved scene");
      return id;
    }
    // An unidentified object (an importer's generated material, say) has no key
    // to write. For an in-process round trip a synthetic one is enough, since
    // the table -- not a server lookup -- is what reconnects it. Such keys are
    // meaningless on disk, which is why they are minted only while capturing.
    if (id.empty())
      id = "__live_" + std::to_string((*next)++);
    capture->insert_or_assign(id, v);
    return id;
  };
  r.resolve = [rs, as, lookup](const std::string &id,
                               PhTypeInfo *type) -> PhVariant {
    if (id.empty())
      return {};

    const std::type_info *want = type ? &type->getTypeInfo() : &typeid(void);

    // A remembered instance wins: it is the object the archive was made from,
    // and it may never have been published to the servers at all. Re-tag it to
    // the requested type -- the table holds the concrete type, while the
    // property may be declared in terms of a base.
    if (lookup)
      if (auto it = lookup->find(id); it != lookup->end()) {
        if (auto sp = it->second.getObjectRef())
          return PhVariant::fromSharedPtr(std::static_pointer_cast<void>(sp),
                                          want);
        return it->second;
      }
    PhResourceServer *res =
        rs ? rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
    PhAssetServer *assets =
        as ? as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
    // A resource already loaded comes from its server, owned: whoever holds
    // the reference keeps it alive, and a weak pointer made from it lives as
    // long as it does. Resources are in the object registry too, so asking it
    // first handed them out unowned -- a webcam another asset had opened
    // reached its Media Player as a pointer whose weak half was born expired,
    // and no picture ever came.
    if (res)
      if (auto obj = res->getById(id))
        return PhVariant::fromSharedPtr(std::static_pointer_cast<void>(obj),
                                        want);
    // An intra-scene reference (a coupling -> joint, a joint -> body) targets a
    // live scene object, not a resource: registered by id, owned by the scene.
    if (PhObject *live = PhObjectRegistry::resolve(id))
      return PhVariant::fromSharedPtr(
          std::shared_ptr<void>(std::shared_ptr<void>{}, live), want);
    if (!res)
      return {};

    // Generic id resolution. A container's subresources (id "<owner>#<local>")
    // are published into the ResourceServer when their owner asset is opened,
    // so the only special handling is knowing which asset to open on a cache
    // miss — the owner is the id up to '#'.
    auto obj = res->getById(id);
    if (!obj && assets) {
      assets->openAssetById(PhSubAsset::ownerOf(id));
      obj = res->getById(id);
    }
    if (!obj)
      return {};
    return PhVariant::fromSharedPtr(std::static_pointer_cast<void>(obj), want);
  };
  // Deferral: a reference to an object that is not built yet (a root joint
  // coupling naming joints on deep descendant bodies) resolves to nothing on
  // the first pass. Record it and retry once the whole scene exists, when the
  // target is registered.
  r.deferredFixups = std::make_shared<std::vector<std::function<void()>>>();
  r.deferReference = [resolve = r.resolve, fixups = r.deferredFixups](
                         void *obj, PhPropertyInfo *prop, const std::string &id,
                         PhTypeInfo *type) {
    fixups->push_back([resolve, obj, prop, id, type] {
      PhVariant resolved = resolve(id, type);
      if (resolved.isValid())
        prop->setValue(obj, resolved);
    });
  };
  return r;
}

PhArchive saveNodeImpl(const PhNode3d &node, const PhArchiveRefResolver &refs) {
  PhTypeInfo *nodeType = node.getTypeInfo();
  if (!nodeType)
    nodeType = PhTypeRegistry::getType<PhNode3d>();

  PhArchive n =
      PhReflectionArchive::save(const_cast<PhNode3d *>(&node), nodeType, &refs);
  if (const PhTransformf *pose = node.savedPose()) {
    PhNode3d posed;
    posed.transform() = *pose;
    PhArchive written = PhReflectionArchive::save(
        &posed, PhTypeRegistry::getType<PhNode3d>(), &refs);
    n["position"] = written["position"];
    n["rotation"] = written["rotation"];
  }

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
    if (child && !child->hasFlag(PhNodeFlag::NotSerializable))
      children.push(saveNodeImpl(*child, refs));
  n["children"] = std::move(children);

  return n;
}

std::unique_ptr<PhNode3d> createNodeImpl(const PhArchive &node,
                                         const PhArchiveRefResolver &refs) {
  auto n = std::make_unique<PhNode3d>();
  PhReflectionArchive::load(n.get(), PhTypeRegistry::getType<PhNode3d>(), node,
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
      if (auto child = createNodeImpl(elem, refs))
        n->addChild(std::move(child));

  return n;
}

std::string archivedId(const PhArchive &node) {
  const PhArchive *id = node.find("id");
  return id ? id->asString() : std::string();
}

// PhScene3d::runtimeCamera is a raw pointer with no destruction hook, so a
// subtree about to be deleted has to give it up first.
void releaseRuntimeCamera(PhNode3d &doomed) {
  auto *scene = dynamic_cast<PhScene3d *>(doomed.getScene());
  if (!scene)
    return;
  const PhCameraComponent3d *camera = scene->getRuntimeCamera();
  if (!camera)
    return;

  auto contains = [](auto &self, const PhNode3d &node,
                     const PhCameraComponent3d *target) -> bool {
    for (auto *c : node.getComponents<PhCameraComponent3d>())
      if (c == target)
        return true;
    for (auto *child : node.getChildren())
      if (child && self(self, *child, target))
        return true;
    return false;
  };

  if (contains(contains, doomed, camera))
    scene->setRuntimeCamera(nullptr);
}

void restoreNodeImpl(PhNode3d &node, const PhArchive &archive,
                     const PhArchiveRefResolver &refs);

// Diffs the serializable children of `parent` against the archive array by
// object id. Sibling order is intentionally not restored: only the editor
// reorders siblings, and it does so outside of a play session.
void restoreChildrenImpl(PhNode3d &parent, const PhArchive *children,
                         const PhArchiveRefResolver &refs) {
  std::map<std::string, PhNode3d *> existing;
  for (auto *child : parent.getChildren())
    if (child && !child->hasFlag(PhNodeFlag::NotSerializable))
      existing[child->getId()] = child;

  if (children && children->isArray())
    for (const auto &elem : children->elements()) {
      auto it = existing.find(archivedId(elem));
      if (it != existing.end()) {
        restoreNodeImpl(*it->second, elem, refs);
        existing.erase(it);
      } else if (auto *created =
                     parent.addChild(createNodeImpl(elem, refs))) {
        // Parenting alone does not run lifecycle, and the subtree was built
        // detached, so components never saw load(). Catch it up to its new
        // home.
        if (parent.isLoaded())
          created->load();
        if (parent.isStarted())
          created->start();
      }
    }

  for (auto &[id, stale] : existing) {
    releaseRuntimeCamera(*stale);
    parent.takeChild(stale);
  }
}

void restoreNodeImpl(PhNode3d &node, const PhArchive &archive,
                     const PhArchiveRefResolver &refs) {
  PhTypeInfo *nodeType = node.getTypeInfo();
  if (!nodeType)
    nodeType = PhTypeRegistry::getType<PhNode3d>();
  PhReflectionArchive::load(&node, nodeType, archive, &refs);

  // Only components the archive could have represented are candidates for
  // removal. Editor-only ones and those of unregistered types are skipped on
  // save, so treating them as "missing from the archive" would delete them.
  std::map<std::string, PhComponent3d *> existing;
  for (auto *c : node.getAllComponents())
    if (c && !c->hasFlag(PhComponentFlag::EditorOnly) && c->getTypeInfo())
      existing[c->getId()] = c;

  if (const PhArchive *comps = archive.find("components");
      comps && comps->isArray())
    for (const auto &elem : comps->elements()) {
      PhComponent3d *reused = nullptr;
      if (auto it = existing.find(archivedId(elem)); it != existing.end()) {
        PhTypeInfo *ct = it->second->getTypeInfo();
        const PhArchive *type = elem.find("__type");
        // An id can outlive its type when a component is swapped out; reuse the
        // live instance only while the type still agrees.
        if (ct && type && ct->getName() == type->asString()) {
          reused = it->second;
          PhReflectionArchive::load(reused, ct, elem, &refs);
          existing.erase(it);
        }
      }
      if (!reused) {
        PhVariant cv = PhReflectionArchive::create(elem, &refs);
        if (auto sp = cv.getObjectRef())
          node.addComponent(std::static_pointer_cast<PhComponent3d>(sp));
      }
    }

  for (auto &[id, stale] : existing)
    node.removeComponent(stale);

  restoreChildrenImpl(node, archive.find("children"), refs);
}

} // namespace

namespace {

// One mesh (geometry) + renderer (materials) pair per primitive, referencing
// the container's published mesh + material (which already carry stable global
// ids). Split mirrors Unity's MeshFilter/MeshRenderer.
void addPrimitiveComponents(PhNode3d &node,
                            const PhSceneContainer3dResource &container,
                            const PhSceneContainer3dResource::Primitive &prim,
                            const std::string &skinId) {
  auto meshResource = container.getMesh(prim.meshId);
  const bool morphs =
      meshResource && !meshResource->getMesh()->getMorphTargets().empty();
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(std::move(meshResource)));
  node.addComponent(std::move(mesh));
  // Its blend shapes, at the weights the file gives them.
  if (morphs)
    node.addComponent(std::make_shared<PhMorphTargetsComponent3d>());

  // Its skeleton is the model's root, set once the whole model is built.
  if (auto skin = container.getSkin(skinId)) {
    auto skinComponent = std::make_shared<PhSkinComponent3d>();
    skinComponent->setSkin(PhRef<PhSkin3dResource>(std::move(skin)));
    node.addComponent(std::move(skinComponent));
  }

  auto mr = std::make_shared<PhMeshRendererComponent3d>();
  std::vector<std::shared_ptr<PhMaterial3dResource>> materials;
  if (auto mat = container.getMaterial(prim.materialId))
    materials.push_back(std::move(mat));
  mr->setMaterials(std::move(materials));
  node.addComponent(std::move(mr));
}

std::unique_ptr<PhNode3d>
buildContainerNode(const PhSceneContainer3dResource &container,
                   const PhSceneContainer3dResource::Node &cnode) {
  auto node = std::make_unique<PhNode3d>(cnode.name);
  node->transform() = cnode.transform;

  // Single bare primitive: render on this node directly; otherwise give each
  // primitive its own child node (one mesh per node).
  if (PhSceneContainer3dResource::drawsOnItself(cnode.primitiveIds.size(),
                                                cnode.childIds.size())) {
    if (const auto *prim = container.getPrimitive(cnode.primitiveIds[0]))
      addPrimitiveComponents(*node, container, *prim, cnode.skinId);
  } else {
    for (const auto &primId : cnode.primitiveIds) {
      const auto *prim = container.getPrimitive(primId);
      if (!prim)
        continue;
      auto *child = node->createChild(
          PhSceneContainer3dResource::primitiveNodeName(prim->id));
      addPrimitiveComponents(*child, container, *prim, cnode.skinId);
    }
  }

  for (const auto &childId : cnode.childIds)
    if (const auto *child = container.getNode(childId))
      node->addChild(buildContainerNode(container, *child));

  return node;
}

// What makes a model move once it is built: its skins bend under its root, and
// its first animation plays there (the others are the container's to choose).
std::unique_ptr<PhNode3d>
rigContainerNode(const PhSceneContainer3dResource &container,
                 std::unique_ptr<PhNode3d> root) {
  if (!root)
    return nullptr;
  const std::function<void(PhNode3d &)> walk = [&](PhNode3d &node) {
    for (auto *skin : node.getComponents<PhSkinComponent3d>())
      skin->setSkeleton(PhRef<PhNode3d>(root.get()));
    for (auto *child : node.getChildren())
      walk(*child);
  };
  walk(*root);
  // A skeleton with nothing to draw (a BVH) shows its bones, or nothing in
  // the scene says where it is.
  if (container.getPrimitives().empty())
    root->addComponent(std::make_shared<PhBonesComponent3d>());
  if (!container.getAnimations().empty()) {
    auto animation = std::make_shared<PhAnimationComponent3d>();
    animation->setClipResource(
        PhRef<PhAnimationClipResource>(container.getAnimations().front().clip));
    root->addComponent(std::move(animation));
  }
  return root;
}

} // namespace

std::unique_ptr<PhNode3d> PhScene3dArchive::instantiateContainer(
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
    return rigContainerNode(container,
                            buildContainerNode(container, *roots[0]));

  // Multiple roots: wrap them under one node.
  auto wrapper = std::make_unique<PhNode3d>("Model");
  for (const auto *root : roots)
    wrapper->addChild(buildContainerNode(container, *root));
  return rigContainerNode(container, std::move(wrapper));
}

PhArchive PhScene3dArchive::saveNode(const PhNode3d &node) {
  return saveNodeImpl(node, makeResolver(nullptr, nullptr));
}

std::unique_ptr<PhNode3d> PhScene3dArchive::createNode(const PhArchive &node) {
  PhArchiveRefResolver refs = makeResolver(nullptr, nullptr);
  std::unique_ptr<PhNode3d> root = createNodeImpl(node, refs);
  refs.runDeferred(); // reconnect references within the just-built subtree
  return root;
}

std::unique_ptr<PhNode3d>
PhScene3dArchive::instantiateNode(const PhArchive &node) {
  PhArchive fresh = node;
  PhSceneIdRemap::freshen(fresh);
  PhArchiveRefResolver refs = makeResolver(nullptr, nullptr);
  std::unique_ptr<PhNode3d> root = createNodeImpl(fresh, refs);
  refs.runDeferred();
  return root;
}

PhArchive PhScene3dArchive::saveComponent(const PhComponent3d &component) {
  PhTypeInfo *type = component.getTypeInfo();
  if (!type)
    return {};
  PhArchiveRefResolver refs = makeResolver(nullptr, nullptr);
  return PhReflectionArchive::save(const_cast<PhComponent3d *>(&component),
                                   type, &refs);
}

std::shared_ptr<PhComponent3d>
PhScene3dArchive::instantiateComponent(const PhArchive &component) {
  PhArchive fresh = component;
  PhSceneIdRemap::freshen(fresh);
  PhArchiveRefResolver refs = makeResolver(nullptr, nullptr);
  PhVariant created = PhReflectionArchive::create(fresh, &refs);
  refs.runDeferred();
  auto object = created.getObjectRef();
  PhTypeInfo *type = PhTypeRegistry::getType(&created.getTypeInfo());
  void *base =
      object && type
          ? PhTypeChain::upcast(type, PhTypeRegistry::getType<PhComponent3d>(),
                                object.get())
          : nullptr;
  if (!base)
    return nullptr;
  return std::shared_ptr<PhComponent3d>(object,
                                        static_cast<PhComponent3d *>(base));
}

PhArchive PhScene3dArchive::saveScene(const PhScene3d &scene,
                                      PhArchiveRefTable *refsOut) {
  PhArchiveRefResolver refs = makeResolver(nullptr, nullptr, refsOut);
  PhArchive root =
      PhReflectionArchive::save(const_cast<PhScene3d *>(&scene),
                                PhTypeRegistry::getType<PhScene3d>(), &refs);
  // A scene is named by its asset's file (PhSceneServer); a copy here would
  // only go stale when the file is renamed.
  root.remove("name");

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
    root->takeChild(root->getChild(0));

  if (const PhArchive *nodes = node.find("nodes"); nodes && nodes->isArray())
    for (const auto &elem : nodes->elements())
      if (auto child = createNodeImpl(elem, refs))
        root->addChild(std::move(child));

  // Now every object exists and is registered, so references that pointed at
  // objects not yet built on the first pass can be reconnected.
  refs.runDeferred();

  if (!scene.getRuntimeCamera())
    if (auto *cam = root->getComponentInChildren<PhCameraComponent3d>())
      scene.setRuntimeCamera(cam);

  return true;
}

bool PhScene3dArchive::instantiateScene(PhScene3d &scene, const PhArchive &node,
                                        PhResourceServer *rs,
                                        PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchive fresh = node;
  PhSceneIdRemap::freshen(fresh);
  return loadScene(scene, fresh, rs, as);
}

bool PhScene3dArchive::restoreScene(PhScene3d &scene, const PhArchive &node,
                                    const PhArchiveRefTable *refsIn,
                                    PhResourceServer *rs, PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchiveRefResolver refs = makeResolver(rs, as, nullptr, refsIn);
  PhReflectionArchive::load(&scene, PhTypeRegistry::getType<PhScene3d>(), node,
                            &refs);

  restoreChildrenImpl(*scene.getRootNode(), node.find("nodes"), refs);
  refs.runDeferred();

  if (!scene.getRuntimeCamera())
    if (auto *cam =
            scene.getRootNode()->getComponentInChildren<PhCameraComponent3d>())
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
  return PhArchiveFile::write(path, saveNode(node), formatForScene(path));
}

std::unique_ptr<PhNode3d>
PhScene3dArchive::instantiatePrefab(const std::string &path) {
  const std::optional<PhArchive> node =
      PhArchiveFile::read(path, formatForScene(path));
  if (!node)
    return nullptr;
  return instantiateNode(*node);
}

bool PhScene3dArchive::saveToFile(const PhScene3d &scene,
                                  const std::string &path) {
  return PhArchiveFile::write(path, saveScene(scene), formatForScene(path));
}

bool PhScene3dArchive::loadFromFile(PhScene3d &scene, const std::string &path,
                                    PhResourceServer *rs, PhAssetServer *as) {
  const std::optional<PhArchive> node =
      PhArchiveFile::read(path, formatForScene(path));
  if (!node)
    return false;
  return loadScene(scene, *node, rs, as);
}

bool PhScene3dArchive::instantiateSceneFromFile(PhScene3d &scene,
                                                const std::string &path,
                                                PhResourceServer *rs,
                                                PhAssetServer *as) {
  const std::optional<PhArchive> node =
      PhArchiveFile::read(path, formatForScene(path));
  if (!node)
    return false;
  return instantiateScene(scene, *node, rs, as);
}
