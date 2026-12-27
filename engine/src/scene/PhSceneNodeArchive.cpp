#include "scene/PhSceneNodeArchive.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhLog.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectRegistry.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "reflection/PhVariantCast.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/PhAbsentComponent.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhPartHolder.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneNode.hpp"
#include "serialization/PhAbsentValues.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "serialization/PhIdRemap.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <unordered_set>

PhArchiveRefResolver
PhSceneNodeArchive::resolver(PhResourceServer *rs, PhAssetServer *as,
                             PhArchiveRefTable *capture,
                             const PhArchiveRefTable *lookup) {
  PhArchiveRefResolver r;
  r.idOf = [capture, next = std::make_shared<uint64_t>(0)](
               const PhVariant &v) -> std::string {
    // A PhRef getter yields a raw-pointer variant (objectRef() reads only
    // shared/weak holders), so fall back to the raw pointer -- otherwise an
    // object reference serializes as an empty id and is silently lost on load.
    auto sp = v.objectRef();
    PhObject *obj =
        sp ? static_cast<PhObject *>(sp.get())
           : (v.isRawRef() ? static_cast<PhObject *>(v.rawPtr()) : nullptr);
    if (!obj)
      return {};
    std::string id = obj->id();
    if (!capture) {
      // Persisting a reference to an object with no id writes a key nothing can
      // resolve, so the reference is silently gone on load. Importers that
      // generate resources in memory (MJCF -> meshes/materials) hit this.
      if (id.empty())
        PH_LOG_WARN("Scene archive: reference to an object without an id is "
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

    const std::type_info *want = type ? &type->nativeTypeInfo() : &typeid(void);

    // A remembered instance wins: it is the object the archive was made from,
    // and it may never have been published to the servers at all. Re-tag it to
    // the requested type -- the table holds the concrete type, while the
    // property may be declared in terms of a base.
    if (lookup)
      if (auto it = lookup->find(id); it != lookup->end()) {
        if (auto sp = it->second.objectRef())
          return PhVariant::fromSharedPtr(std::static_pointer_cast<void>(sp),
                                          want);
        return it->second;
      }
    PhResourceServer *res =
        rs ? rs : PhEngine::instance().findSubsystem<PhResourceServer>();
    PhAssetServer *assets =
        as ? as : PhEngine::instance().findSubsystem<PhAssetServer>();
    // A resource already loaded comes from its server, owned: whoever holds
    // the reference keeps it alive, and a weak pointer made from it lives as
    // long as it does. Resources are in the object registry too, so asking it
    // first handed them out unowned -- a webcam another asset had opened
    // reached its Media Player as a pointer whose weak half was born expired,
    // and no picture ever came.
    if (res)
      if (auto obj = res->findById(id))
        return PhVariant::fromSharedPtr(std::static_pointer_cast<void>(obj),
                                        want);
    // An intra-scene reference (a coupling -> joint, a joint -> body) targets a
    // live scene object, not a resource: registered by id, owned by the scene.
    if (PhObject *live = PhObjectRegistry::find(id).get())
      return PhVariant::fromSharedPtr(
          std::shared_ptr<void>(std::shared_ptr<void>{}, live), want);
    if (!res)
      return {};

    // Generic id resolution. A container's subresources (id "<owner>#<local>")
    // are published into the ResourceServer when their owner asset is opened,
    // so the only special handling is knowing which asset to open on a cache
    // miss — the owner is the id up to '#'.
    auto obj = res->findById(id);
    if (!obj && assets) {
      assets->openAssetById(PhSubAsset::ownerOf(id));
      obj = res->findById(id);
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
                         PhObject *owner, void *obj, PhPropertyInfo *prop,
                         const std::string &id, PhTypeInfo *type) {
    fixups->push_back([resolve, owner, obj, prop, id, type] {
      PhVariant resolved = resolve(id, type);
      if (resolved.isValid() && prop->setValue(obj, resolved) && owner)
        PhAbsentValues::forget(*owner, prop->name());
    });
  };
  return r;
}

namespace {

std::string archivedId(const PhArchive &node) {
  const PhArchive *id = node.find("id");
  return id ? id->asString() : std::string();
}

// The component a reflected create made, as the base every kind's components
// share; null when it is not a component, or one only the editor puts on (it
// was never meant to be saved, and the editor adds its own).
std::shared_ptr<PhComponent> asComponent(const PhVariant &created) {
  auto component =
      PhVariantCast::convert<std::shared_ptr<PhComponent>>(created).value_or(
          nullptr);
  if (!component || component->hasFlag(PhComponentFlag::EditorOnly))
    return nullptr;
  return component;
}

// Whether `component` is of a type nothing registers: its plugin is off for
// the project or not installed. Such a one is kept as read, not dropped.
bool ofAbsentType(const PhArchive &component) {
  const PhArchive *type = component.find("__type");
  if (!type || !type->isString() || PhTypeRegistry::findType(type->asString()))
    return false;
  PH_LOG_WARN("Scene archive: no loaded plugin makes a {} -- it is kept as "
              "saved and comes back when its plugin is on",
              type->asString());
  return true;
}

// The components `comps` lists put on `node`, those `skip` says are already
// there aside; the ones of absent types it keeps as read.
template <typename Skip>
void addComponents(PhSceneNode &node, const PhArchive *comps,
                   const PhArchiveRefResolver &refs, Skip skip) {
  std::vector<PhAbsentComponent> absent;
  if (comps && comps->isArray())
    for (size_t index = 0; index < comps->size(); ++index) {
      const PhArchive &elem = comps->elements()[index];
      if (skip(elem))
        continue;
      if (auto component =
              asComponent(PhReflectionArchive::create(elem, &refs)))
        node.insertNodeComponent(std::move(component), SIZE_MAX);
      else if (ofAbsentType(elem))
        absent.push_back({index, elem});
    }
  node.setAbsentComponents(std::move(absent));
}

// The strings in it, and the names of objects in the expressions among them
// ("@[id].value").
void collectNames(const PhArchive &archive,
                  std::unordered_set<std::string> &names) {
  if (archive.isString()) {
    const std::string text = archive.asString();
    names.insert(text);
    for (size_t at = text.find("@["); at != std::string::npos;
         at = text.find("@[", at + 2))
      if (const size_t end = text.find(']', at); end != std::string::npos)
        names.insert(text.substr(at + 2, end - at - 2));
  } else if (archive.isObject()) {
    for (const auto &member : archive.members())
      collectNames(member.second, names);
  } else if (archive.isArray()) {
    for (const PhArchive &element : archive.elements())
      collectNames(element, names);
  }
}

bool isSavedChild(const PhSceneNode &child) {
  return !child.hasFlag(PhNodeFlag::NotSerializable);
}

} // namespace

void PhSceneNodeArchive::restoreNode(PhSceneNode &node,
                                     const PhArchive &archive,
                                     const PhArchiveRefResolver &refs,
                                     const NodeFactory &make) {
  if (PhTypeInfo *type = node.typeInfo())
    PhReflectionArchive::load(&node, type, archive, &refs);

  // Only components the archive could have represented are candidates for
  // removal. Editor-only ones, a model's and those of unregistered types are
  // skipped on save, so treating them as "missing from the archive" would
  // delete them.
  std::map<std::string, PhComponent *> existing;
  for (auto *c : node.nodeComponents())
    if (c && phIsSaved(*c) && c->typeInfo())
      existing[c->id()] = c;

  addComponents(
      node, archive.find("components"), refs, [&](const PhArchive &elem) {
        auto it = existing.find(archivedId(elem));
        if (it == existing.end())
          return false;
        PhTypeInfo *ct = it->second->typeInfo();
        const PhArchive *type = elem.find("__type");
        // An id can outlive its type when a component is swapped out;
        // reuse the live instance only while the type still agrees.
        if (!ct || !type || PhTypeRegistry::findType(type->asString()) != ct)
          return false;
        PhReflectionArchive::load(it->second, ct, elem, &refs);
        existing.erase(it);
        return true;
      });

  for (auto &[id, stale] : existing)
    node.removeComponent(stale);

  if (auto *holder = PhPartHolder::of(node))
    holder->loadParts(archive.find("parts"), refs);
  restoreChildren(node, archive.find("children"), refs, make);
}

PhArchive PhSceneNodeArchive::saveNode(const PhSceneNode &node,
                                       const PhArchiveRefResolver &refs) {
  PhTypeInfo *type = node.typeInfo();
  PhArchive n = type ? PhReflectionArchive::save(
                           const_cast<PhSceneNode *>(&node), type, &refs)
                     : PhArchive::object();
  node.writeSavedState(n, refs);
  // One a model made, saved by itself, is a node as any.
  const bool isPart = node.hasFlag(PhNodeFlag::OfModel);
  if (isPart)
    n["flags"] = 0;
  const auto *holder = PhPartHolder::of(node);

  PhArchive comps = PhArchive::array();
  for (auto *c : node.nodeComponents()) {
    if (isPart ? c->hasFlag(PhComponentFlag::EditorOnly) : !phIsSaved(*c))
      continue;
    if (PhTypeInfo *ct = c->typeInfo())
      comps.push(PhReflectionArchive::save(c, ct, &refs));
  }
  // Those no loaded plugin makes go back where they sat (they are in index
  // order, so each lands among the ones before it as it was read).
  for (const auto &absent : node.absentComponents()) {
    auto &elements = comps.elements();
    elements.insert(elements.begin() + static_cast<std::ptrdiff_t>(std::min(
                                           absent.index, elements.size())),
                    absent.archive);
  }
  n["components"] = std::move(comps);

  if (holder)
    if (PhArchive parts = holder->saveParts(refs); !parts.isNull())
      n["parts"] = std::move(parts);

  PhArchive children = PhArchive::array();
  for (auto *child : node.childNodes())
    if (child &&
        (isSavedChild(*child) ||
         (isPart && child->hasFlag(PhNodeFlag::OfModel))) &&
        !(holder && holder->savesNode(*child)))
      children.push(saveNode(*child, refs));
  n["children"] = std::move(children);
  return n;
}

PhArchive PhSceneNodeArchive::saveForCopy(const PhSceneNode &node,
                                          const PhArchiveRefResolver &refs) {
  PhArchive saved = saveNode(node, refs);
  std::unordered_set<std::string> names;
  collectNames(saved, names);
  PhArchive made = PhArchive::array();
  const std::function<void(const PhSceneNode &)> walk =
      [&](const PhSceneNode &each) {
        for (PhComponent *component : each.nodeComponents())
          if (const auto *holder = dynamic_cast<PhPartHolder *>(component))
            for (const auto &[place, id] : holder->madePlaces())
              if (names.contains(id))
                made.push(PhArchive::object(
                    {{"of", component->id()}, {"place", place}, {"was", id}}));
        for (const PhSceneNode *child : each.childNodes())
          walk(*child);
      };
  walk(node);
  if (!made.empty())
    saved[PhIdRemap::kMadeIds] = std::move(made);
  return saved;
}

std::unique_ptr<PhSceneNode>
PhSceneNodeArchive::createNode(const PhArchive &node,
                               const PhArchiveRefResolver &refs,
                               const NodeFactory &make) {
  std::unique_ptr<PhSceneNode> n = make();
  if (!n)
    return nullptr;
  if (PhTypeInfo *type = n->typeInfo())
    PhReflectionArchive::load(n.get(), type, node, &refs);

  addComponents(*n, node.find("components"), refs,
                [](const PhArchive &) { return false; });
  // Made here already, for what in the scene names one of its parts to find it.
  if (auto *holder = PhPartHolder::of(*n))
    holder->loadParts(node.find("parts"), refs);

  if (const PhArchive *ch = node.find("children"); ch && ch->isArray())
    for (const auto &elem : ch->elements())
      if (auto child = createNode(elem, refs, make))
        n->insertChildNode(std::move(child));
  return n;
}

void PhSceneNodeArchive::restoreChildren(PhSceneNode &parent,
                                         const PhArchive *children,
                                         const PhArchiveRefResolver &refs,
                                         const NodeFactory &make) {
  const auto *holder = PhPartHolder::of(parent);
  std::map<std::string, PhSceneNode *> existing;
  for (auto *child : parent.childNodes())
    if (child && isSavedChild(*child) && !(holder && holder->savesNode(*child)))
      existing[child->id()] = child;

  if (children && children->isArray())
    for (const auto &elem : children->elements()) {
      auto it = existing.find(archivedId(elem));
      if (it != existing.end()) {
        restoreNode(*it->second, elem, refs, make);
        existing.erase(it);
      } else {
        // Joining the tree loads and starts it as far as its parent is.
        parent.insertChildNode(createNode(elem, refs, make));
      }
    }

  for (auto &[id, stale] : existing)
    parent.takeChildNode(stale);
}

std::unique_ptr<PhSceneNode>
PhSceneNodeArchive::instantiateNode(const PhArchive &node,
                                    const NodeFactory &make) {
  PhArchive fresh = node;
  PhIdRemap::freshen(fresh);
  PhArchiveRefResolver refs = resolver();
  auto root = createNode(fresh, refs, make);
  refs.runDeferred();
  return root;
}

size_t PhSceneNodeArchive::reviveAbsentComponents(PhSceneNode &root) {
  PhArchiveRefResolver refs = resolver();
  size_t revived = 0;
  const std::function<void(PhSceneNode &)> walk = [&](PhSceneNode &node) {
    if (!node.absentComponents().empty()) {
      // An index counts the absent ones too; those still absent are not among
      // the components, so one made now goes that many places earlier.
      std::vector<PhAbsentComponent> still;
      for (const auto &absent : node.absentComponents()) {
        const PhArchive *type = absent.archive.find("__type");
        auto component = type && PhTypeRegistry::findType(type->asString())
                             ? asComponent(PhReflectionArchive::create(
                                   absent.archive, &refs))
                             : nullptr;
        if (!component) {
          still.push_back(absent);
          continue;
        }
        node.insertNodeComponent(std::move(component),
                                 absent.index - still.size());
        ++revived;
      }
      node.setAbsentComponents(std::move(still));
    }
    for (auto *child : node.childNodes())
      if (child)
        walk(*child);
  };
  walk(root);
  refs.runDeferred();
  return revived;
}

size_t PhSceneNodeArchive::reviveAbsentValues(PhScene &scene,
                                              PhSceneNode &root) {
  const PhArchiveRefResolver refs = resolver();
  size_t revived = PhReflectionArchive::reviveAbsentValues(scene, &refs);
  const std::function<void(PhSceneNode &)> walk = [&](PhSceneNode &node) {
    revived += PhReflectionArchive::reviveAbsentValues(node, &refs);
    for (auto *component : node.nodeComponents())
      if (component)
        revived += PhReflectionArchive::reviveAbsentValues(*component, &refs);
    for (auto *child : node.childNodes())
      if (child)
        walk(*child);
  };
  walk(root);
  refs.runDeferred();
  return revived;
}

PhArchive::Format PhSceneNodeArchive::fileFormat(const std::string &path) {
  if (path.ends_with(".scene") || path.ends_with(".prefab"))
    return PhArchive::Format::YAML;
  return PhArchive::inferFormat(path);
}

bool PhSceneNodeArchive::savePrefab(const PhSceneNode &node,
                                    const std::string &path) {
  return PhArchiveFile::write(path, saveForCopy(node, resolver()),
                              fileFormat(path));
}

PhArchive PhSceneNodeArchive::saveComponent(const PhComponent &component) {
  PhTypeInfo *type = component.typeInfo();
  if (!type)
    return {};
  PhArchiveRefResolver refs = resolver();
  return PhReflectionArchive::save(const_cast<PhComponent *>(&component), type,
                                   &refs);
}

std::shared_ptr<PhComponent>
PhSceneNodeArchive::instantiateComponent(const PhArchive &component) {
  PhArchive fresh = component;
  PhIdRemap::freshen(fresh);
  PhArchiveRefResolver refs = resolver();
  auto created = asComponent(PhReflectionArchive::create(fresh, &refs));
  refs.runDeferred();
  return created;
}

PhArchive PhSceneNodeArchive::saveScene(const PhScene &scene,
                                        PhTypeInfo *sceneType,
                                        const PhSceneNode &root,
                                        PhArchiveRefTable *refsOut) {
  PhArchiveRefResolver refs = resolver(nullptr, nullptr, refsOut);
  PhArchive archive = PhReflectionArchive::save(const_cast<PhScene *>(&scene),
                                                sceneType, &refs);
  // A scene is named by its asset's file (PhSceneServer); a copy here would
  // only go stale when the file is renamed.
  archive.remove("name");

  PhArchive nodes = PhArchive::array();
  for (auto *child : root.childNodes())
    if (child && isSavedChild(*child))
      nodes.push(saveNode(*child, refs));
  archive["nodes"] = std::move(nodes);
  return archive;
}

bool PhSceneNodeArchive::loadScene(PhScene &scene, PhTypeInfo *sceneType,
                                   PhSceneNode &root, const PhArchive &node,
                                   const NodeFactory &make,
                                   PhResourceServer *rs, PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchiveRefResolver refs = resolver(rs, as);
  PhReflectionArchive::load(&scene, sceneType, node, &refs);

  while (root.childCount() > 0)
    root.takeChildNode(root.childNode(0));

  if (const PhArchive *nodes = node.find("nodes"); nodes && nodes->isArray())
    for (const auto &elem : nodes->elements())
      if (auto child = createNode(elem, refs, make))
        root.insertChildNode(std::move(child));

  // Now every object exists and is registered, so references that pointed at
  // objects not yet built on the first pass can be reconnected.
  refs.runDeferred();
  return true;
}

bool PhSceneNodeArchive::restoreScene(PhScene &scene, PhTypeInfo *sceneType,
                                      PhSceneNode &root, const PhArchive &node,
                                      const NodeFactory &make,
                                      const PhArchiveRefTable *refsIn,
                                      PhResourceServer *rs, PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchiveRefResolver refs = resolver(rs, as, nullptr, refsIn);
  PhReflectionArchive::load(&scene, sceneType, node, &refs);
  restoreChildren(root, node.find("nodes"), refs, make);
  refs.runDeferred();
  return true;
}
