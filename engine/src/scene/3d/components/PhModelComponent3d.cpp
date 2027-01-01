#include "scene/3d/components/PhModelComponent3d.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetMeta.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhLease.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhVariantCast.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshCopiesComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhMorphTargetsComponent3d.hpp"
#include "scene/3d/components/PhMovingMeshComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"
#include "scene/3d/components/physics/PhActuatorComponent3d.hpp"
#include "scene/3d/components/physics/PhColliderComponent3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/prefab/PhPrefabUse.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhIdRemap.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using Members = std::map<std::string, PhVariant>;
using Material = std::shared_ptr<PhMaterial3dResource>;

// What makes a node one of the model's.
constexpr uint32_t kMade = static_cast<uint32_t>(PhNodeFlag::OfModel) |
                           static_cast<uint32_t>(PhNodeFlag::NotSerializable);
constexpr uint32_t kHidden = static_cast<uint32_t>(PhNodeFlag::OfPrefab);

// Where in the model a thing is: the names down to its node, and the type of
// the component it is, or none for the node itself. The second of a name, or a
// type, is "Name#2".
struct Place {
  std::string node;
  std::string component;
  auto operator<=>(const Place &) const = default;
};
using Parts = std::map<Place, PhObject *>;
// What is another there than in the file, by the properties' names.
using Values = std::map<Place, PhArchive>;
// What the file puts on a node, of what the model's root has; the rest is there
// for a person to set.
bool isOfTheFile(const PhComponent &component) {
  const auto isAny = [&]<typename... Types>() {
    return (dynamic_cast<const Types *>(&component) || ...);
  };
  return isAny.template operator()<
      PhMeshComponent3d, PhMeshRendererComponent3d, PhMovingMeshComponent3d,
      PhMorphTargetsComponent3d, PhSkinComponent3d, PhMeshCopiesComponent3d,
      PhCameraComponent3d, PhLightComponent3d, PhRigidBodyComponent3d,
      PhColliderComponent3d, PhJointComponent3d, PhActuatorComponent3d>();
}

void forEachNode(PhNode3d &node, const std::function<void(PhNode3d &)> &tell) {
  tell(node);
  for (auto *child : node.children())
    forEachNode(*child, tell);
}

std::string nth(const std::string &name, int before) {
  return before == 0 ? name : std::format("{}#{}", name, before + 1);
}

// As it is registered, whatever script runs on it.
std::string typeOf(const PhObject &object) {
  const PhTypeInfo *type = PhTypeRegistry::findType(&typeid(object));
  return type ? type->name() : object.typeName();
}

// Each thing the model made on a node and under it, and the seat its id follows
// from.
using Tell =
    std::function<void(const Place &, const std::string &seat, PhObject &)>;
void forEachPart(PhNode3d &node, const Tell &tell, const std::string &path = {},
                 const std::string &seat = {}) {
  std::unordered_map<std::string, int> seen;
  for (PhComponent *component : node.nodeComponents()) {
    if (!component->hasFlag(PhComponentFlag::OfModel))
      continue;
    const std::string type = typeOf(*component);
    const int before = seen[type]++;
    tell({path, nth(type, before)}, std::format("{}:{}#{}", seat, type, before),
         *component);
  }
  seen.clear();
  for (PhNode3d *child : node.children()) {
    if (!child->hasFlag(PhNodeFlag::OfModel))
      continue;
    const std::string &name = child->name();
    const int before = seen[name]++;
    const std::string at =
        (path.empty() ? std::string() : path + "/") + nth(name, before);
    const std::string below = std::format("{}/{}#{}", seat, name, before);
    tell({at, {}}, below, *child);
    forEachPart(*child, tell, at, below);
  }
}

Parts partsOf(PhNode3d &node) {
  Parts parts;
  forEachPart(node, [&](const Place &place, const std::string &,
                        PhObject &part) { parts.emplace(place, &part); });
  return parts;
}

// Whether something that is not the model's is on one of its parts below
// `node`.
bool isPutOnBelow(const PhSceneNode &node) {
  for (size_t i = 0; i < node.childCount(); ++i) {
    const PhSceneNode &part = *node.childNode(i);
    if (!part.hasFlag(PhNodeFlag::OfModel))
      continue;
    for (size_t at = 0; at < part.componentCount(); ++at)
      if (!part.nodeComponentShared(at)->hasFlag(PhComponentFlag::OfModel))
        return true;
    for (size_t at = 0; at < part.childCount(); ++at)
      if (!part.childNode(at)->hasFlag(PhNodeFlag::OfModel))
        return true;
    if (isPutOnBelow(part))
      return true;
  }
  return false;
}

// Marks a model that was just built as such, and gives its things ids that
// follow from `seed` and where in it each is: made again, here or on another
// machine, it is known by the same.
void claim(PhNode3d &root, const std::string &seed) {
  forEachNode(root, [&](PhNode3d &node) {
    if (&node != &root)
      node.setFlags(node.flags() | kMade);
    for (PhComponent *component : node.nodeComponents())
      if (&node != &root || isOfTheFile(*component))
        component->setFlag(PhComponentFlag::OfModel);
  });
  std::unordered_map<std::string, std::string> now;
  forEachPart(root,
              [&](const Place &, const std::string &seat, PhObject &part) {
                std::string id = PhIdRemap::derived(seed, seat);
                now.emplace(part.id(), id);
                part.setId(std::move(id));
              });
  // The one reference that is kept as an id.
  forEachNode(root, [&](PhNode3d &node) {
    for (auto *body : node.getComponents<PhRigidBodyComponent3d>()) {
      std::vector<std::string> passes = body->collisionExclusions();
      if (passes.empty())
        continue;
      for (std::string &id : passes)
        if (const auto found = now.find(id); found != now.end())
          id = found->second;
      body->setCollisionExclusions(std::move(passes));
    }
  });
}

// The part at a place; else the only one of its name, which was moved in the
// file, or lost an empty node above it.
Parts::const_iterator findPart(const Parts &parts, const Place &place) {
  if (const auto exact = parts.find(place);
      exact != parts.end() || place.node.empty())
    return exact;
  const auto leafOf = [](const std::string &path) {
    return std::string_view(path).substr(path.rfind('/') + 1);
  };
  auto only = parts.end();
  for (auto it = parts.begin(); it != parts.end(); ++it)
    if (it->first.component == place.component &&
        leafOf(it->first.node) == leafOf(place.node)) {
      if (only != parts.end())
        return parts.end();
      only = it;
    }
  return only;
}

PhNode3d *nodeAt(const Parts &parts, const std::string &path) {
  const auto found = findPart(parts, {path, {}});
  return found == parts.end() ? nullptr
                              : dynamic_cast<PhNode3d *>(found->second);
}

// Says which object a reference is to, to tell one from another: also one that
// no server knows.
const PhArchiveRefResolver &tellingApart() {
  static const PhArchiveRefResolver refs = [] {
    PhArchiveRefResolver tells;
    tells.idOf = [](const PhVariant &value) {
      const auto held = value.objectRef();
      const auto *object = static_cast<const PhObject *>(
          held ? held.get() : (value.isRawRef() ? value.rawPtr() : nullptr));
      return !object ? std::string()
             : object->id().empty()
                 ? std::format("{}", static_cast<const void *>(object))
                 : object->id();
    };
    tells.resolve = [](const std::string &, PhTypeInfo *) {
      return PhVariant();
    };
    return tells;
  }();
  return refs;
}

// What of a part a person may make another.
PhArchive valuesOf(const PhObject &part, const PhArchiveRefResolver &refs) {
  auto &object = const_cast<PhObject &>(part);
  PhArchive values = PhReflectionArchive::save(dynamic_cast<void *>(&object),
                                               object.typeInfo(), &refs);
  for (const char *each : {"__type", "id", "flags"})
    values.remove(each);
  if (const auto *node = dynamic_cast<const PhSceneNode *>(&part)) {
    node->writeSavedState(values, refs);
    values.remove("name");
  }
  return values;
}

void giveValues(PhObject &part, const PhArchive &values,
                const PhArchiveRefResolver &refs) {
  void *object = dynamic_cast<void *>(&part);
  PhTypeInfo *type = part.typeInfo();
  PhReflectionArchive::load(object, type, values, &refs);
  // A reference to nothing is read as one that is not told.
  for (const auto &[name, value] : values.members())
    if (value.isString() && value.asString().empty()) {
      void *at = object;
      if (auto *property = type->resolveProperty(name, object, &at);
          property && property->refType())
        property->setValue(at, PhVariant());
    }
}

PhArchive entryAt(const std::string &path) {
  PhArchive entry = PhArchive::object();
  entry["at"] = path;
  return entry;
}

const std::vector<PhArchive> &entriesOf(const PhArchive *parts,
                                        const char *name) {
  static const std::vector<PhArchive> none;
  const PhArchive *list = parts ? parts->find(name) : nullptr;
  return list && list->isArray() ? list->elements() : none;
}
Material findMaterial(const std::string &id) {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  if (id.empty() || !resources)
    return nullptr;
  auto found = resources->findById(id);
  if (!found)
    if (auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>()) {
      assets->openAssetById(PhSubAsset::ownerOf(id));
      found = resources->findById(id);
    }
  return std::dynamic_pointer_cast<PhMaterial3dResource>(found);
}

// What draws with a material: a renderer, or the copies of a mesh.
std::vector<Material> materialsOn(const PhComponent3d &drawer) {
  if (const auto *renderer =
          dynamic_cast<const PhMeshRendererComponent3d *>(&drawer))
    return renderer->materials();
  std::vector<Material> all;
  if (const auto *copies =
          dynamic_cast<const PhMeshCopiesComponent3d *>(&drawer))
    for (const auto &each : copies->materials())
      all.push_back(each);
  return all;
}

void setMaterialOn(PhComponent3d &drawer, uint32_t slot,
                   const Material &material) {
  if (auto *renderer = dynamic_cast<PhMeshRendererComponent3d *>(&drawer)) {
    if (renderer->getMaterialAt(slot) != material)
      renderer->setMaterialAt(slot, material);
    return;
  }
  auto *copies = dynamic_cast<PhMeshCopiesComponent3d *>(&drawer);
  auto surface =
      std::dynamic_pointer_cast<PhSurfaceMaterial3dResource>(material);
  if (!copies || !surface)
    return;
  auto all = copies->materials();
  if (slot >= all.size() || all[slot] == surface)
    return;
  all[slot] = std::move(surface);
  copies->setMaterials(std::move(all));
}

} // namespace

struct PhModelComponent3d::Impl {
  // One place of a drawer a material of the model's is in.
  struct Worn {
    PhRef<PhComponent3d> drawer;
    uint32_t slot = 0;
    std::string name;
    Material own;
    Material now; // what was put there; another is a person's choice there
  };
  // What a person put on a part, by where that is.
  struct Attached {
    std::string at;
    PhRef<PhSceneNode> node;
  };
  struct Loose {
    std::string at;
    std::shared_ptr<PhComponent> component;
  };

  PhModelComponent3d &owner;
  PhRef<PhSceneContainer3dResource> model;
  Members materials;
  float scale = 1.0f;
  bool showsParts = false;

  PhRef<PhNode3d> host;
  std::vector<Worn> worn;
  std::vector<std::string> slots; // the names of those that are worn

  // The parts as the file has them; none while no one made one another.
  Values base;
  // What was for a part that is not there: values, the things put on it --
  // nodes, which are on the host meanwhile -- and components, on nothing.
  Values lost;
  std::vector<Attached> strays;
  std::vector<Loose> lostComponents;
  // Components no loaded plugin makes, as they were read.
  std::vector<PhArchive> unread;
  std::string said; // of those that are not there
  std::string told; // by status(), as of the last change of it

  // What was another when the scene was started, which poses the parts.
  std::optional<Values> beforePlay;
  PhArchiveRefTable beforePlayRefs;
  // What is to be another, whatever is now (loadParts).
  std::optional<Values> given;
  const PhArchiveRefResolver *givenRefs = nullptr;

  std::shared_ptr<PhSceneContainer3dResource> builtFrom;
  uint64_t builtVersion = 0;
  bool isStale = true;
  bool isLetGo = false;
  std::vector<PhRef<PhSceneNode>> letGoNodes;
  std::vector<PhRef<PhComponent>> letGoComponents;
  bool isAsked = false; // for a build, by the next step

  explicit Impl(PhModelComponent3d &owner) : owner(owner) {}

  bool isBehind() const {
    const auto from = model.shared();
    return isStale || from != builtFrom ||
           (from && (from->contentsVersion() != builtVersion ||
                     (from->isLoaded() && from->scale() != scale)));
  }

  Parts parts() const {
    PhNode3d *on = host.get();
    return on ? partsOf(*on) : Parts();
  }

  // --- What is another here than in the file --------------------------------

  // Whether a drawer has a material a person chose for it alone.
  bool wearsItsOwn(const PhObject &drawer, const PhArchive &now,
                   const PhArchive *before) const {
    bool isWorn = false;
    for (const Worn &each : worn)
      if (PhComponent3d *on = each.drawer.get(); on == &drawer) {
        isWorn = true;
        if (const auto all = materialsOn(*on);
            each.slot >= all.size() || all[each.slot] != each.now)
          return true;
      }
    return isWorn ? !before || before->size() != now.size()
                  : !before || *before != now;
  }

  Values differing(const PhArchiveRefResolver &refs) const {
    if (beforePlay)
      return *beforePlay;
    Values values = lost;
    if (base.empty())
      return values;
    for (const auto &[place, part] : parts()) {
      const auto file = base.find(place);
      if (file == base.end())
        continue;
      const PhArchive now = valuesOf(*part, tellingApart());
      std::vector<std::string> changed;
      for (const auto &[name, value] : now.members()) {
        const PhArchive *before = file->second.find(name);
        if (name == "materials" ? wearsItsOwn(*part, value, before)
                                : !before || *before != value)
          changed.push_back(name);
      }
      if (changed.empty())
        continue;
      const PhArchive whole = valuesOf(*part, refs);
      PhArchive told = PhArchive::object();
      for (const std::string &name : changed)
        if (const PhArchive *value = whole.find(name))
          told[name] = *value;
      values[place] = std::move(told);
    }
    return values;
  }

  void apply(const Values &values, const PhArchiveRefResolver &refs) {
    lost.clear();
    const Parts here = parts();
    for (const auto &[place, told] : values)
      if (const auto part = findPart(here, place); part != here.end())
        giveValues(*part->second, told, refs);
      else
        lost.emplace(place, told);
  }

  // --- What is put on the parts ---------------------------------------------

  // The parts, where something is put on one of them; else none, which a save
  // finds out without naming each of a big model's.
  Parts partsPutOn() const {
    PhNode3d *on = host.get();
    return on && isPutOnBelow(*on) ? partsOf(*on) : Parts();
  }

  std::vector<Attached> attached() const {
    std::vector<Attached> all;
    PhNode3d *on = host.get();
    for (const auto &[place, part] : partsPutOn())
      if (const auto *node = dynamic_cast<const PhSceneNode *>(part))
        for (PhSceneNode *child : node->childNodes())
          if (!child->hasFlag(PhNodeFlag::OfModel))
            all.push_back({place.node, PhRef<PhSceneNode>(child)});
    for (const Attached &each : strays)
      if (const PhSceneNode *node = each.node.get();
          node && on && node->parentNode() == on)
        all.push_back(each);
    return all;
  }
  std::vector<Loose> loose() const {
    std::vector<Loose> all;
    for (const auto &[place, part] : partsPutOn())
      if (const auto *node = dynamic_cast<const PhSceneNode *>(part))
        for (size_t i = 0; i < node->componentCount(); ++i)
          if (auto component = node->nodeComponentShared(i);
              !component->hasFlag(PhComponentFlag::OfModel))
            all.push_back({place.node, std::move(component)});
    std::ranges::copy(lostComponents, std::back_inserter(all));
    return all;
  }

  // On the part at `at`; for want of it on the model's own node.
  void seat(PhSceneNode &node, const std::string &at, const Parts &parts) {
    PhNode3d *on = host.get();
    PhSceneNode *part = nodeAt(parts, at);
    if (!part) {
      strays.push_back({at, PhRef<PhSceneNode>(&node)});
      part = on;
    }
    if (part && node.parentNode() && node.parentNode() != part)
      node.moveNodeTo(*part);
  }
  void seat(const Loose &each, const Parts &parts) {
    PhSceneNode *part = nodeAt(parts, each.at);
    if (!part) {
      if (PhSceneNode *on = each.component->ownerNode())
        on->removeComponent(each.component.get());
      if (phIsSaved(*each.component)) // not a gizmo of the editor's
        lostComponents.push_back(each);
    } else if (each.component->ownerNode() != part) {
      part->insertNodeComponent(each.component, SIZE_MAX);
    }
  }

  // --- Building it ----------------------------------------------------------

  // Takes the parts off the host. What a person put on them stays, for when
  // they are back.
  void drop() {
    PhNode3d *on = host.get();
    if (!on)
      return;
    const auto put = attached();
    const auto more = loose();
    strays.clear();
    lostComponents.clear();
    for (const Attached &each : put)
      if (PhSceneNode *node = each.node.get())
        seat(*node, each.at, {});
    for (const Loose &each : more)
      seat(each, {});
    takeOff(*on, on->children());
    for (PhComponent *component : on->nodeComponents())
      if (component->hasFlag(PhComponentFlag::OfModel))
        if (const auto gone = on->detachNodeComponent(component))
          gone->invalidateRefs();
    worn.clear();
    slots.clear();
    base.clear();
  }
  static void takeOff(PhNode3d &on, const std::vector<PhNode3d *> &nodes) {
    for (PhNode3d *node : nodes)
      if (node->hasFlag(PhNodeFlag::OfModel))
        if (const auto gone = on.takeChildNode(node))
          gone->invalidateTreeRefs();
  }

  // Makes the model's nodes and components on the host. What is left of its
  // root, the rest that is on it, is returned; null for a model that is not
  // there, or has nothing in it.
  std::unique_ptr<PhNode3d> build() {
    isStale = false;
    // The same meshes and pictures are shown again: in use all the while, they
    // stay on the GPU.
    std::vector<PhLease<PhResource>> held;
    if (builtFrom) {
      const auto contents = builtFrom->lockContents();
      for (const auto &entry : builtFrom->resourceEntries())
        if (entry.resource && entry.resource->isEnabled())
          held.emplace_back(entry.resource);
    }

    PhArchiveRefTable known;
    if (beforePlay)
      known = beforePlayRefs;
    const Values values =
        given
            ? *std::exchange(given, std::nullopt)
            : differing(PhSceneNodeArchive::resolver(nullptr, nullptr, &known));
    if (!owner.isStarted())
      beforePlay.reset();

    builtFrom = model.shared();
    builtVersion = 0;
    PhNode3d *on = owner.node();
    std::unique_ptr<PhNode3d> root;
    std::unique_lock<std::recursive_mutex> contents;
    if (builtFrom && on) {
      contents = builtFrom->lockContents();
      builtVersion = builtFrom->contentsVersion();
      if (builtFrom->isLoaded())
        root = PhScene3dArchive::instantiateContainer(*builtFrom);
    }
    if (!root) {
      drop();
      lost = values;
      return nullptr;
    }

    if (host.get() != on) {
      drop();
      host = PhRef<PhNode3d>(on);
    }
    follow(*on, builtFrom->scale());
    claim(*root, owner.id());
    forEachNode(*root, [&](PhNode3d &node) {
      for (auto *skin : node.getComponents<PhSkinComponent3d>())
        skin->setSkeleton(host);
    });
    readMaterials(*root);
    for (Worn &each : worn)
      wear(each);
    replace(*on, *root);

    base.clear();
    if (showsParts || !values.empty())
      noteBase();
    if (givenRefs) {
      apply(values, *givenRefs);
    } else {
      const auto refs =
          PhSceneNodeArchive::resolver(nullptr, nullptr, nullptr, &known);
      apply(values, refs);
      refs.runDeferred();
    }
    sayWhatIsGone();
    return root;
  }

  void noteBase() {
    for (const auto &[place, part] : parts())
      base.emplace(place, valuesOf(*part, tellingApart()));
  }

  // Puts what is in `root` on the host in place of what is there of the
  // model's, each thing in that of the one it was, with all that was put on it.
  void replace(PhNode3d &on, PhNode3d &root) {
    const Parts now = partsOf(root);
    const auto put = attached();
    const auto more = loose();
    for (const auto &[place, part] : parts())
      if (const auto same = now.find(place);
          same != now.end() && typeid(*same->second) == typeid(*part))
        same->second->takeRefsOf(*part);

    const std::vector<PhNode3d *> before = on.children();
    for (PhComponent *component : on.nodeComponents())
      if (component->hasFlag(PhComponentFlag::OfModel))
        if (const auto gone = on.detachNodeComponent(component))
          gone->invalidateRefs();
    size_t at = 0;
    for (PhNode3d *child : root.children())
      on.insertChildNode(root.takeChildNode(child), at++);
    for (PhComponent *component : root.nodeComponents())
      if (component->hasFlag(PhComponentFlag::OfModel))
        on.insertNodeComponent(root.detachNodeComponent(component), SIZE_MAX);

    strays.clear();
    lostComponents.clear();
    for (const Loose &each : more)
      seat(each, now);
    for (const Attached &each : put)
      if (PhSceneNode *node = each.node.get())
        seat(*node, each.at, now);
    takeOff(on, before);
    mark();
  }

  void follow(PhNode3d &on, float now) {
    if (now == scale)
      return;
    PhTransformf &at = on.transform();
    at.setScale(at.scale() * (now / scale));
    scale = now;
    owner.notifyPropertyChanged("modelScale");
  }

  void readMaterials(PhNode3d &root) {
    worn.clear();
    slots.clear();
    // By what the file calls them, not by where in it they are: that is another
    // place once one more comes before it.
    std::unordered_map<const PhMaterial3dResource *, std::string> names;
    std::unordered_map<std::string, int> seen;
    for (const auto &entry : builtFrom->materials()) {
      const std::string &name = entry.name.empty() ? entry.id : entry.name;
      const int nth = ++seen[name];
      names.emplace(entry.material.get(),
                    nth == 1 ? name : std::format("{} ({})", name, nth));
    }
    forEachNode(root, [&](PhNode3d &node) {
      for (PhComponent *component : node.nodeComponents()) {
        auto *drawer = dynamic_cast<PhComponent3d *>(component);
        if (!drawer)
          continue;
        const auto all = materialsOn(*drawer);
        for (uint32_t slot = 0; slot < all.size(); ++slot)
          if (const auto name = names.find(all[slot].get());
              name != names.end())
            worn.push_back({PhRef<PhComponent3d>(drawer), slot, name->second,
                            all[slot], all[slot]});
      }
    });
    for (const auto &entry : builtFrom->materials()) {
      const std::string &name = names[entry.material.get()];
      if (std::ranges::find(worn, name, &Worn::name) != worn.end())
        slots.push_back(name);
    }
  }

  void wear(Worn &each) const {
    PhComponent3d *drawer = each.drawer.get();
    const auto materialNow = [&] {
      const auto all = materialsOn(*drawer);
      return each.slot < all.size() ? all[each.slot] : nullptr;
    };
    if (!drawer || materialNow() != each.now)
      return;
    const auto given = materials.find(each.name);
    const Material other = given != materials.end() && given->second.isString()
                               ? findMaterial(given->second.toString())
                               : nullptr;
    setMaterialOn(*drawer, each.slot, other ? other : each.own);
    each.now = materialNow();
  }

  // --- What a person sees of it ---------------------------------------------

  void mark() {
    PhNode3d *on = host.get();
    if (!on || isLetGo)
      return;
    // A prefab's the host is in shows nothing.
    const bool isAway = on->hasFlag(PhNodeFlag::OfPrefab);
    const bool isHidden = isAway || !showsParts;
    for (const auto &[place, part] : parts())
      if (auto *node = dynamic_cast<PhSceneNode *>(part))
        node->setFlags(isHidden ? node->flags() | kHidden
                                : node->flags() & ~kHidden);
      else if (place.node.empty())
        dynamic_cast<PhComponent &>(*part).setFlag(PhComponentFlag::Hidden,
                                                   isHidden);
    for (const Attached &each : attached())
      if (PhSceneNode *node = each.node.get();
          node && node->hasFlag(PhNodeFlag::OfPrefab) != isAway)
        PhPrefabUse::mark(*node, isAway);
  }

  // The parts something waits for, for a person to read.
  std::string gone() const {
    std::set<std::string> names;
    for (const auto &[place, told] : lost)
      names.insert(place.node.empty() ? place.component : place.node);
    const PhNode3d *on = host.get();
    for (const Attached &each : strays)
      if (const PhSceneNode *node = each.node.get();
          node && node->parentNode() == on)
        names.insert(each.at);
    for (const Loose &each : lostComponents)
      names.insert(each.at);
    std::string all;
    for (const std::string &name : names)
      all += (all.empty() ? "" : ", ") + name;
    return all;
  }
  // Something put on one is moved, or deleted, without a word to this one.
  void tellWhatIsGone(const std::string &now) {
    if (now == told)
      return;
    told = now;
    owner.notifyPropertyChanged("status");
  }
  void sayWhatIsGone() {
    std::string now = gone();
    tellWhatIsGone(now);
    if (now == said)
      return;
    said = std::move(now);
    const PhNode3d *on = host.get();
    if (!said.empty() && on)
      PH_LOG_WARN("'{}': the model no longer has these parts, which something "
                  "was changed on or put on: {}",
                  on->name(), said);
  }
};
PhModelComponent3d::PhModelComponent3d()
    : _impl(std::make_unique<Impl>(*this)) {}
PhModelComponent3d::~PhModelComponent3d() = default;

PhRef<PhSceneContainer3dResource> PhModelComponent3d::model() const {
  return _impl->model;
}

void PhModelComponent3d::setModel(PhRef<PhSceneContainer3dResource> model) {
  if (_impl->model.shared() == model.shared())
    return;
  _impl->model = std::move(model);
  if (isLoaded())
    preparePart();
  notifyPropertyChanged("model");
}

PhVariant PhModelComponent3d::materials() const {
  return PhVariant(std::make_shared<Members>(_impl->materials));
}

void PhModelComponent3d::setMaterials(const PhVariant &materials) {
  const auto given = materials.getAs<Members>();
  _impl->materials = given ? *given : Members();
  for (Impl::Worn &each : _impl->worn)
    _impl->wear(each);
  notifyPropertyChanged("materials");
}

PhVariant PhModelComponent3d::materialSlots() const {
  auto slots = std::make_shared<std::vector<PhVariant>>();
  for (const std::string &name : _impl->slots)
    slots->emplace_back(std::make_shared<Members>(Members{
        {"name", PhVariant(name)},
        {"label", PhVariant(name)},
        {"type", PhVariant(std::string("material"))},
        {"empty", PhVariant(std::string("The model's own"))},
        {"description",
         PhVariant(std::string("What is drawn in place of the model's own."))},
    }));
  return PhVariant(std::move(slots));
}

float PhModelComponent3d::modelScale() const { return _impl->scale; }

void PhModelComponent3d::setModelScale(float scale) {
  if (!std::isfinite(scale) || scale <= 0.0f || scale == _impl->scale)
    return;
  _impl->scale = scale;
  notifyPropertyChanged("modelScale");
}

bool PhModelComponent3d::showParts() const { return _impl->showsParts; }

void PhModelComponent3d::setShowParts(bool show) {
  if (_impl->showsParts == show)
    return;
  _impl->showsParts = show;
  if (_impl->host.get() && node() == _impl->host.get()) {
    // From here on it matters what the file has.
    if (show && _impl->base.empty()) {
      _impl->isStale = true;
      preparePart();
    } else {
      _impl->mark();
    }
  }
  notifyPropertyChanged("showParts");
}

PhDiagnostic PhModelComponent3d::status() const {
  const auto model = _impl->model.shared();
  if (!model)
    return PhDiagnostic::info("Choose a model.");
  if (!model->isLoaded())
    return PhDiagnostic::error("The model's file could not be read.");
  if (_impl->builtFrom != model)
    return PhDiagnostic::ok({});
  std::string text;
  if (const std::string parts = _impl->gone(); !parts.empty())
    text = "The model no longer has these parts, which something here was "
           "changed on or put on: " +
           parts +
           ". It waits for them; what was put on one is on the model "
           "itself meanwhile.";
  std::string materials;
  for (const auto &[name, material] : _impl->materials)
    if (std::ranges::find(_impl->slots, name) == _impl->slots.end())
      materials += (materials.empty() ? "" : ", ") + name;
  if (!materials.empty())
    text += (text.empty() ? "" : " ") +
            ("The model no longer has these materials, which another was to "
             "stand in for: " +
             materials);
  return text.empty() ? PhDiagnostic::ok({}) : PhDiagnostic::warning(text);
}

std::unique_ptr<PhNode3d>
PhModelComponent3d::place(std::shared_ptr<PhSceneContainer3dResource> model) {
  if (!model)
    return nullptr;
  auto node = std::make_unique<PhNode3d>();
  auto part = std::make_shared<PhModelComponent3d>();
  part->_impl->scale = model->scale();
  part->_impl->model = std::move(model);
  node->addComponent(part);
  const auto root = part->_impl->build();
  if (!root)
    return nullptr;
  node->transform() = root->transform();
  for (PhComponent *component : root->nodeComponents())
    node->insertNodeComponent(root->detachNodeComponent(component), SIZE_MAX);
  return node;
}

PhModelComponent3d *PhModelComponent3d::of(const PhSceneNode &part) {
  const PhSceneNode *node = &part;
  while (node && node->hasFlag(PhNodeFlag::OfModel))
    node = node->parentNode();
  return node && node != &part
             ? dynamic_cast<PhModelComponent3d *>(PhPartHolder::of(*node))
             : nullptr;
}

PhModelComponent3d *PhModelComponent3d::madeBy(const PhComponent3d &drawer) {
  if (!drawer.hasFlag(PhComponentFlag::OfModel) || !drawer.node())
    return nullptr;
  auto *model = of(*drawer.node());
  if (!model)
    model = drawer.node()->getComponent<PhModelComponent3d>();
  return model && std::ranges::any_of(model->_impl->worn,
                                      [&](const Impl::Worn &each) {
                                        return each.drawer.get() == &drawer;
                                      })
             ? model
             : nullptr;
}

PhVariant
PhModelComponent3d::materialsWith(const PhMaterial3dResource &material,
                                  const PhComponent3d &drawer,
                                  std::optional<uint32_t> slot) const {
  auto changed = std::make_shared<Members>(_impl->materials);
  for (const Impl::Worn &each : _impl->worn)
    if (each.drawer.get() == &drawer && (!slot || each.slot == *slot))
      (*changed)[each.name] = PhVariant(material.id());
  return PhVariant(std::move(changed));
}

bool PhModelComponent3d::isChanged(const PhSceneNode *part) const {
  const Values values = _impl->differing(tellingApart());
  if (!part)
    return !values.empty() || !_impl->gone().empty();
  const Parts parts = _impl->parts();
  return std::ranges::any_of(values, [&](const auto &each) {
    return nodeAt(parts, each.first.node) == part;
  });
}

void PhModelComponent3d::resetParts(const PhSceneNode *part) {
  PhArchiveRefTable known;
  Values values =
      _impl->differing(PhSceneNodeArchive::resolver(nullptr, nullptr, &known));
  if (part) {
    const Parts parts = _impl->parts();
    std::erase_if(values, [&](const auto &each) {
      return nodeAt(parts, each.first.node) == part;
    });
  } else {
    values.clear();
    _impl->strays.clear();
    _impl->lostComponents.clear();
    _impl->unread.clear();
  }
  const auto refs =
      PhSceneNodeArchive::resolver(nullptr, nullptr, nullptr, &known);
  _impl->given = std::move(values);
  _impl->givenRefs = &refs;
  _impl->isStale = true;
  preparePart();
  _impl->givenRefs = nullptr;
  refs.runDeferred();
}

void PhModelComponent3d::expectEdits() {
  // What is set while the scene plays goes with the play.
  if (_impl->base.empty() && !_impl->beforePlay && !_impl->isLetGo)
    _impl->noteBase();
}

bool PhModelComponent3d::madeNode(const PhSceneNode &child) const {
  return !_impl->isLetGo && child.hasFlag(PhNodeFlag::OfModel) &&
         child.parentNode() == _impl->host.get();
}

void PhModelComponent3d::preparePart() {
  _impl->isAsked = false;
  // Put on its node again before what it let go is its own (takePartBack).
  if (_impl->isLetGo || !_impl->isBehind() || !node())
    return;
  _impl->build();
  for (const char *each : {"materialSlots", "status"})
    notifyPropertyChanged(each);
}

void PhModelComponent3d::letPartGo() {
  _impl->letGoNodes.clear();
  _impl->letGoComponents.clear();
  _impl->isLetGo = true;
  for (const auto &[place, part] : _impl->parts())
    if (auto *node = dynamic_cast<PhSceneNode *>(part)) {
      node->setFlags(node->flags() & ~(kMade | kHidden));
      _impl->letGoNodes.emplace_back(node);
    } else if (auto *component = dynamic_cast<PhComponent *>(part)) {
      component->setFlag(PhComponentFlag::OfModel, false);
      component->setFlag(PhComponentFlag::Hidden, false);
      _impl->letGoComponents.emplace_back(component);
    }
}

void PhModelComponent3d::takePartBack() {
  _impl->isLetGo = false;
  for (const auto &each : std::exchange(_impl->letGoNodes, {}))
    if (PhSceneNode *part = each.get())
      part->setFlags(part->flags() | kMade);
  for (const auto &each : std::exchange(_impl->letGoComponents, {}))
    if (PhComponent *part = each.get())
      part->setFlag(PhComponentFlag::OfModel);
  _impl->mark();
  if (isLoaded())
    preparePart();
}

void PhModelComponent3d::markParts() { _impl->mark(); }

PhArchive
PhModelComponent3d::saveParts(const PhArchiveRefResolver &refs) const {
  PhArchive values = PhArchive::array();
  for (const auto &[place, told] : _impl->differing(refs)) {
    PhArchive entry = entryAt(place.node);
    if (!place.component.empty())
      entry["component"] = place.component;
    entry["values"] = told;
    values.push(std::move(entry));
  }
  PhArchive components = PhArchive::array();
  for (const Impl::Loose &each : _impl->loose())
    if (PhTypeInfo *type = each.component->typeInfo();
        type && phIsSaved(*each.component)) {
      PhArchive entry = entryAt(each.at);
      entry["component"] =
          PhReflectionArchive::save(each.component.get(), type, &refs);
      components.push(std::move(entry));
    }
  for (const PhArchive &entry : _impl->unread)
    components.push(entry);
  PhArchive nodes = PhArchive::array();
  for (const Impl::Attached &each : _impl->attached())
    if (const PhSceneNode *node = each.node.get()) {
      PhArchive entry = entryAt(each.at);
      entry["node"] = PhSceneNodeArchive::saveNode(*node, refs);
      nodes.push(std::move(entry));
    }

  PhArchive parts;
  if (!values.empty())
    parts["values"] = std::move(values);
  if (!components.empty())
    parts["components"] = std::move(components);
  if (!nodes.empty())
    parts["nodes"] = std::move(nodes);
  return parts;
}

void PhModelComponent3d::loadParts(const PhArchive *parts,
                                   const PhArchiveRefResolver &refs) {
  Values values;
  for (const PhArchive &entry : entriesOf(parts, "values"))
    if (const PhArchive *told = entry.find("values"))
      values[{entry.value("at", std::string()),
              entry.value("component", std::string())}] = *told;
  if (!values.empty() || !_impl->differing(tellingApart()).empty())
    _impl->isStale = true;
  _impl->given = std::move(values);
  _impl->givenRefs = &refs;
  preparePart();
  _impl->given.reset();
  _impl->givenRefs = nullptr;

  PhNode3d *on = node();
  if (!on)
    return;
  _impl->host = PhRef<PhNode3d>(on);
  const Parts here = _impl->parts();

  std::unordered_map<std::string, std::shared_ptr<PhComponent>> components;
  for (const Impl::Loose &each : _impl->loose())
    if (phIsSaved(*each.component))
      components.emplace(each.component->id(), each.component);
  _impl->lostComponents.clear();
  _impl->unread.clear();
  for (const PhArchive &entry : entriesOf(parts, "components")) {
    const PhArchive told = entry.value("component", PhArchive::object());
    const std::string id = told.value("id", std::string());
    std::shared_ptr<PhComponent> component;
    if (const auto found = components.find(id);
        found != components.end() &&
        found->second->typeName() == told.value("__type", std::string())) {
      component = found->second;
      components.erase(found);
      PhReflectionArchive::load(component.get(), component->typeInfo(), told,
                                &refs);
    } else {
      component = PhVariantCast::convert<std::shared_ptr<PhComponent>>(
                      PhReflectionArchive::create(told, &refs))
                      .value_or(nullptr);
    }
    if (component)
      _impl->seat({entry.value("at", std::string()), component}, here);
    else
      _impl->unread.push_back(entry);
  }
  for (const auto &[id, component] : components)
    if (PhSceneNode *part = component->ownerNode())
      part->removeComponent(component.get());

  std::unordered_map<std::string, PhSceneNode *> nodes;
  std::vector<PhRef<PhSceneNode>> before;
  for (const Impl::Attached &each : _impl->attached())
    if (PhSceneNode *put = each.node.get()) {
      nodes.emplace(put->id(), put);
      before.push_back(each.node);
    }
  for (PhSceneNode *child : on->childNodes())
    if (!child->hasFlag(PhNodeFlag::OfModel))
      nodes.emplace(child->id(), child);
  _impl->strays.clear();
  const PhSceneNodeArchive::NodeFactory make = [on] {
    return on->makeNode("Node");
  };
  for (const PhArchive &entry : entriesOf(parts, "nodes")) {
    const PhArchive told = entry.value("node", PhArchive::object());
    PhSceneNode *put = nullptr;
    if (const auto found = nodes.find(told.value("id", std::string()));
        found != nodes.end()) {
      put = found->second;
      std::erase_if(before,
                    [&](const auto &each) { return each.get() == put; });
      PhSceneNodeArchive::restoreNode(*put, told, refs, make);
    } else {
      put =
          on->insertChildNode(PhSceneNodeArchive::createNode(told, refs, make));
    }
    if (put)
      _impl->seat(*put, entry.value("at", std::string()), here);
  }
  for (const auto &each : before)
    if (PhSceneNode *put = each.get(); put && put->parentNode())
      if (const auto gone = put->parentNode()->takeChildNode(put))
        gone->invalidateTreeRefs();
  _impl->mark();
  _impl->sayWhatIsGone();
}

bool PhModelComponent3d::savesNode(const PhSceneNode &child) const {
  return child.parentNode() == _impl->host.get() &&
         std::ranges::any_of(_impl->strays, [&](const Impl::Attached &each) {
           return each.node.get() == &child;
         });
}

std::vector<std::pair<std::string, std::string>>
PhModelComponent3d::madePlaces() const {
  std::vector<std::pair<std::string, std::string>> places;
  if (PhNode3d *on = _impl->host.get())
    forEachPart(*on,
                [&](const Place &, const std::string &seat, PhObject &part) {
                  places.emplace_back(seat, part.id());
                });
  return places;
}

void PhModelComponent3d::onLoad() {
  PhComponent3d::onLoad();
  preparePart();
}

void PhModelComponent3d::onStart() {
  _impl->beforePlayRefs.clear();
  _impl->beforePlay = _impl->differing(
      PhSceneNodeArchive::resolver(nullptr, nullptr, &_impl->beforePlayRefs));
  PhComponent3d::onStart();
}

// As it was posed while it played: made anew by the next preparePart().
void PhModelComponent3d::onStop() {
  _impl->isStale = true;
  PhComponent3d::onStop();
}

void PhModelComponent3d::onUpdateContent() {
  if (!_impl->told.empty())
    _impl->tellWhatIsGone(_impl->gone());
  if (_impl->isAsked || !_impl->isBehind())
    return;
  // Between two steps, as any other change of what is in the scene.
  if (PhSceneRuntime *runtime = PhSceneRuntime::stepping()) {
    _impl->isAsked = true;
    runtime->postTask([part = PhRef<PhModelComponent3d>(this)](PhScene &) {
      if (PhModelComponent3d *held = part.get())
        held->preparePart();
    });
  } else {
    preparePart();
  }
}

void PhModelComponent3d::onOwnerChanged() {
  PhNode3d *host = _impl->host.get();
  // A node that goes takes all on it along, and still has this one meanwhile.
  if (ownerNode() || !host || _impl->isLetGo ||
      host->getComponentIndex(this) != SIZE_MAX)
    return;
  // Kept for when it is on a node again.
  Values values = _impl->differing(PhSceneNodeArchive::resolver());
  _impl->drop();
  _impl->lost = std::move(values);
  _impl->isStale = true;
}
PH_REGISTRATION {
  using Model = PhModelComponent3d;
  PhType<Model>("ModelComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Label, "Model")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::TellsChanges)
      .typeMeta(PhMeta::Description,
                "An imported model, here as its asset has it: when the file is "
                "read again, or the asset's scale is another, every place it "
                "is used in changes. With its parts shown, each can be given "
                "values of its own and have things put on it, and both stay "
                "when it is read again; unpacked from the Outliner it is nodes "
                "as any.")
      .property("model", &Model::model, &Model::setModel)
      // Its parts are used by what draws them.
      .meta(PhMeta::NoLease)
      .meta(PhMeta::Description, "The model's asset.")
      .property("materials", &Model::materials, &Model::setMaterials)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "materialSlots")
      .meta(PhMeta::Description,
            "Materials that are drawn in place of the model's own, by the "
            "names the file has for those. They stay when it is read again.")
      .readOnlyProperty("materialSlots", &Model::materialSlots)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The model's own materials: a list of {name, label, type, "
            "description, empty}.")
      .property("showParts", &Model::showParts, &Model::setShowParts)
      .meta(PhMeta::Label, "Show Parts")
      .meta(PhMeta::Description,
            "Shows the nodes it is made of in the Outliner, and has a click in "
            "the viewport pick one of them.")
      .property("modelScale", &Model::modelScale, &Model::setModelScale)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The asset's scale the node's own has in it already.")
      .readOnlyProperty("status", &Model::status)
      .meta(PhMeta::Description, "Whether the model is there, and whole.");
}
