#include "scene/PhSceneObjectDirectory.hpp"

#include "PhEngine.hpp"
#include "animation/PhPreviewValues.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectChanges.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraphInterfaceNode.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "physics/PhPhysicsProvider.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/PhResource.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp"
#include "scene/PhAbsentComponent.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scripting/PhScriptHost.hpp"
#include "scripting/PhScriptSource.hpp"

#include <algorithm>
#include <numeric>
#include <optional>
#include <set>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace {

// What a row shows of the objects of one type, looked up once for all of them:
// a model can be thousands, and a scene is described after every edit.
struct RowsOfType {
  struct Property {
    const PhPropertyInfo *info = nullptr;
    size_t base = 0;      // which of `bases` declares it
    bool isNamed = true;  // shown as a value: not the id
    bool repeats = false; // another before it has its name
    // Holds a reference, or a list of them, that no other before it does.
    bool refers = false;
  };
  struct Needed {
    const PhPropertyInfo *info = nullptr;
    PhPhysicsFeature feature{};
  };

  std::string typeName;
  std::vector<const PhTypeInfo *> bases; // the type itself first
  std::vector<Property> properties;
  std::vector<std::string> editable;
  // What offers choices, and the method that names them.
  std::vector<std::pair<std::string, std::string>> options;
  std::optional<PhPhysicsFeature> feature;
  std::vector<Needed> features;

  // The properties: its type's own, then -- for a node or a component -- those
  // every node (PhSceneNode) or every component (PhComponent) has, which its
  // type inherits rather than declares.
  explicit RowsOfType(const PhTypeInfo &type) : typeName(type.name()) {
    static const PhTypeInfo *const shared[] = {
        PhTypeRegistry::getType<PhSceneNode>(),
        PhTypeRegistry::getType<PhComponent>()};
    bases.push_back(&type);
    // The kinds in between (Node3d for a scripted node) and the shared base.
    for (const PhTypeInfo *base : type.lineage())
      if (base != &type &&
          std::ranges::any_of(shared, [base](const PhTypeInfo *kind) {
            return base->isDerivedFrom(kind);
          }))
        bases.push_back(base);

    std::unordered_set<std::string_view> names;
    std::unordered_set<std::string_view> references;
    for (size_t base = 0; base < bases.size(); ++base)
      for (size_t i = 0; i < bases[base]->propertyCount(); ++i) {
        const PhPropertyInfo &info = *bases[base]->getPropertyAt(i);
        const std::string &name = info.name();
        Property property;
        property.info = &info;
        property.base = base;
        property.isNamed = !name.empty() && name != "id";
        property.repeats = !names.insert(name).second;
        property.refers = (info.refType() || info.elementRefType()) &&
                          references.insert(name).second;
        properties.push_back(property);
        if (!info.isReadOnly() && name != "id" &&
            std::ranges::find(editable, name) == editable.end())
          editable.push_back(name);
      }

    PhPhysicsFeature needed{};
    if (phPhysicsFeatureFromName(type.meta(PhMeta::RequiresFeature), needed))
      feature = needed;
    for (size_t i = 0; i < type.propertyCount(); ++i) {
      const PhPropertyInfo &info = *type.getPropertyAt(i);
      if (std::string method = info.meta(PhMeta::OptionsMethod);
          !method.empty())
        options.emplace_back(info.name(), std::move(method));
      if (phPhysicsFeatureFromName(info.meta(PhMeta::RequiresFeature), needed))
        features.push_back({&info, needed});
    }
  }
};

// Each resource a reference, or a list of them, is to: `tell(held, index)`,
// where the index is -1 for what is no list.
template <typename Tell>
void forEachResource(const PhPropertyInfo &property, const PhVariant &value,
                     Tell &&tell) {
  const auto tellOf = [&](const std::shared_ptr<void> &held, int index) {
    if (held)
      tell(std::static_pointer_cast<const PhResource>(held), index);
  };
  if (property.refType()) {
    tellOf(value.objectRef(), -1);
    return;
  }

  void *containerPtr =
      value.isRawRef() ? value.rawPtr() : value.objectRef().get();
  if (!containerPtr)
    return;
  auto *containerType = PhTypeRegistry::findType(&value.typeInfo());
  auto *containerInfo = containerType && containerType->isContainer()
                            ? containerType->containerInfo()
                            : nullptr;
  if (!containerInfo)
    return;

  const size_t count = containerInfo->getSize(containerPtr);
  for (size_t index = 0; index < count; ++index)
    tellOf(containerInfo->getAt(containerPtr, index).objectRef(),
           static_cast<int>(index));
}

void appendResourceReferences(std::vector<PhSceneResourceReference> &out,
                              const PhPropertyInfo &property,
                              const PhVariant &value) {
  const PhTypeInfo *referred =
      property.refType() ? property.refType() : property.elementRefType();
  forEachResource(
      property, value,
      [&](const std::shared_ptr<const PhResource> &resource, int index) {
        out.push_back({.propertyName = property.name(),
                       .refTypeName = referred->name(),
                       .resourceId = resource->id(),
                       .resourceName = resource->name().empty()
                                           ? resource->id()
                                           : resource->name(),
                       .elementIndex = index});
      });
}

// Describes objects of a scene that does not change meanwhile, keeping what
// they have in common.
class Describer {
public:
  PhSceneObjectDirectoryEntry describe(const PhObject &object);

  const RowsOfType *rowsOf(const PhObject &object);
  // `guess`: where it probably is.
  int siblingIndexOf(const PhSceneNode &node, int guess = -1);

private:
  std::optional<PhPhysicsCapabilities>
  physicsCapabilitiesFor(const PhObject &object);
  void describeProperties(const PhObject &object, const RowsOfType &rows,
                          PhSceneObjectDirectoryEntry &entry);

  std::unordered_map<const PhTypeInfo *, RowsOfType> _rows;
  std::unordered_map<const PhSceneNode *, int> _siblingIndices;
  // The world of what has none above it, by scene.
  std::unordered_map<const PhScene3d *, const PhPhysicsWorldComponent3d *>
      _defaultWorlds;
};

const RowsOfType *Describer::rowsOf(const PhObject &object) {
  const PhTypeInfo *type = object.typeInfo();
  return type ? &_rows.try_emplace(type, *type).first->second : nullptr;
}

int Describer::siblingIndexOf(const PhSceneNode &node, int guess) {
  const PhSceneNode *parent = node.parentNode();
  if (!parent)
    return -1;
  if (guess >= 0 && parent->childNode(static_cast<size_t>(guess)) == &node)
    return guess;
  // All of a parent's at once: asked one by one, each would count through its
  // siblings.
  if (!_siblingIndices.contains(&node))
    for (size_t i = 0; i < parent->childCount(); ++i)
      _siblingIndices[parent->childNode(i)] = static_cast<int>(i);
  const auto found = _siblingIndices.find(&node);
  return found == _siblingIndices.end() ? -1 : found->second;
}

// Resolve capabilities the same way simulation resolves the owning world, so
// the panel and provider agree about the backend applying to this component.
std::optional<PhPhysicsCapabilities>
Describer::physicsCapabilitiesFor(const PhObject &object) {
  const auto *component = dynamic_cast<const PhComponent3d *>(&object);
  const PhNode3d *node = component ? component->node() : nullptr;
  if (!node)
    return std::nullopt;
  auto *scene = dynamic_cast<PhScene3d *>(node->scene());
  if (!scene)
    return std::nullopt;

  const PhPhysicsWorldComponent3d *world = nullptr;
  for (const PhNode3d *n = node; n && !world; n = n->parent())
    for (auto *candidate : n->getComponents<PhPhysicsWorldComponent3d>())
      if (candidate && candidate->isEnabled()) {
        world = candidate;
        break;
      }
  if (!world) {
    const auto [found, isNew] = _defaultWorlds.try_emplace(scene, nullptr);
    if (isNew)
      if (const auto worlds = scene->physicsWorlds(); !worlds.empty())
        found->second = worlds.front();
    world = found->second;
  }
  if (!world)
    return std::nullopt;

  const auto provider = phPhysicsProvider(world->providerName());
  if (!provider)
    return std::nullopt;
  return provider->capabilities();
}

void Describer::describeProperties(const PhObject &object,
                                   const RowsOfType &rows,
                                   PhSceneObjectDirectoryEntry &entry) {
  auto *self = const_cast<PhObject *>(&object);
  entry.editableProperties = rows.editable;

  std::vector<void *> at;
  at.reserve(rows.bases.size());
  for (const PhTypeInfo *base : rows.bases)
    at.push_back(rows.bases.front()->castTo(self, base));

  auto &values = entry.propertyValues;
  values.reserve(rows.properties.size());
  for (const RowsOfType::Property &property : rows.properties) {
    const std::string &name = property.info->name();
    const bool isShown =
        property.isNamed && !(property.repeats && values.contains(name));
    if (!isShown && !property.refers)
      continue;
    PhVariant value = property.info->getValue(at[property.base]);
    if (property.refers)
      appendResourceReferences(entry.resourceReferences, *property.info, value);
    if (isShown && value.isValid())
      values.emplace(name, std::move(value));
  }

  // Choices for properties whose type declares a PhMeta::OptionsMethod (a
  // backend list, a device list, ...). Evaluated while the object is reachable,
  // since the panel only ever sees this snapshot.
  for (const auto &[name, method] : rows.options)
    if (const PhVariant options = object.typeInfo()->invoke(method, self);
        options.isString())
      entry.propertyOptions.emplace(name, options.toString());

  // ⚠️ Asked only by what needs a feature: finding the world of a component
  // with none above it goes through the whole scene.
  if (!rows.feature && rows.features.empty())
    return;
  const auto capabilities = physicsCapabilitiesFor(object);
  if (!capabilities)
    return;
  if (rows.feature && !capabilities->supports(*rows.feature))
    entry.unsupportedFeature = phPhysicsFeatureName(*rows.feature);
  for (const RowsOfType::Needed &needed : rows.features)
    if (!capabilities->supports(needed.feature))
      entry.unsupportedProperties[needed.info->name()] =
          phPhysicsFeatureName(needed.feature);
}
int componentIndexOf(const PhComponent *component) {
  const PhSceneNode *owner = component ? component->ownerNode() : nullptr;
  if (!owner)
    return -1;
  const size_t index = owner->getComponentIndex(component);
  return index == SIZE_MAX ? -1 : static_cast<int>(index);
}
bool ownSwitch(const PhObject &object, const char *name, bool current) {
  const PhPropertyInfo *property =
      object.previewValues()
          ? object.typeInfo()->resolveProperty(name, nullptr, nullptr)
          : nullptr;
  return property
             ? PhPreviewValues::savedValue(object, *property, current).toBool()
             : current;
}

// What is on a part of a model that is not shown is shown under the model.
const PhSceneNode *shownUnder(const PhSceneNode &node) {
  const PhSceneNode *parent = node.parentNode();
  return parent && phIsListed(node) ? phPickedAs(parent) : parent;
}

// The order children are shown in: those with a place by it, then the others.
std::pair<bool, int> placeOf(const PhSceneObjectDirectoryEntry &entry) {
  return entry.siblingIndex < 0 ? std::pair(true, 0)
                                : std::pair(false, entry.siblingIndex);
}

} // namespace

void PhSceneObjectDirectory::index() {
  auto index = std::make_shared<Index>();
  index->byId.resize(objects.size());
  std::iota(index->byId.begin(), index->byId.end(), 0u);
  index->byParent = index->byId;
  std::ranges::stable_sort(index->byId, {}, [this](uint32_t at) {
    return std::string_view(objects[at].id);
  });
  std::ranges::stable_sort(index->byParent, {}, [this](uint32_t at) {
    return std::tuple(std::string_view(objects[at].parentId),
                      placeOf(objects[at]));
  });
  _index = std::move(index);
}

const PhSceneObjectDirectoryEntry *
PhSceneObjectDirectory::findObject(std::string_view id) const {
  if (_index) {
    const auto at =
        std::ranges::lower_bound(_index->byId, id, {}, [this](uint32_t each) {
          return std::string_view(objects[each].id);
        });
    return at == _index->byId.end() || objects[*at].id != id ? nullptr
                                                             : &objects[*at];
  }
  const auto it = std::find_if(objects.begin(), objects.end(),
                               [id](const PhSceneObjectDirectoryEntry &entry) {
                                 return entry.id == id;
                               });
  return it == objects.end() ? nullptr : &*it;
}

std::vector<const PhSceneObjectDirectoryEntry *>
PhSceneObjectDirectory::childObjects(std::string_view parentId,
                                     std::string_view objectKind,
                                     bool includeHidden) const {
  std::vector<const PhSceneObjectDirectoryEntry *> entries;
  const auto take = [&](const PhSceneObjectDirectoryEntry &entry) {
    if (entry.objectKind == objectKind &&
        (includeHidden || !entry.hiddenInHierarchy))
      entries.push_back(&entry);
  };
  if (_index) {
    for (const uint32_t at : std::ranges::equal_range(
             _index->byParent, parentId, {}, [this](uint32_t at) {
               return std::string_view(objects[at].parentId);
             }))
      take(objects[at]);
    return entries;
  }
  for (const auto &entry : objects)
    if (entry.parentId == parentId)
      take(entry);
  std::ranges::stable_sort(
      entries, {},
      [](const PhSceneObjectDirectoryEntry *entry) { return placeOf(*entry); });
  return entries;
}

std::vector<PhSceneObjectExpression>
describeExpressions(const PhObject &object) {
  std::vector<PhSceneObjectExpression> out;
  for (const auto &[key, entry] : PhObjectExpressions::of(object))
    out.push_back({.key = key,
                   .text = entry.text,
                   .result = entry.result,
                   .error = entry.error,
                   .driving = PhObjectExpressions::isDriving(object, key)});
  return out;
}

PhSceneObjectDirectoryEntry Describer::describe(const PhObject &object) {
  PhSceneObjectDirectoryEntry entry;
  entry.id = object.id();

  const RowsOfType *rows = rowsOf(object);
  entry.typeName = rows ? rows->typeName : "Object";
  entry.name = object.name().empty() ? entry.typeName : object.name();
  entry.objectKind = PhSceneObjectKind::Object;
  if (rows)
    describeProperties(object, *rows, entry);
  if (const PhScriptHost *host = PhScriptHost::find(object)) {
    entry.error = host->scriptDiagnostic();
    if (host->scriptMissing() && entry.error.empty())
      entry.error = "The script is missing";
    if (!host->scriptSource().empty()) {
      entry.scriptClass = host->scriptClassName().empty()
                              ? host->scriptClass()
                              : host->scriptClassName();
      if (const auto *asset = host->scriptSource().asset.get())
        entry.scriptAsset = asset->id();
      entry.scriptMissing = host->scriptMissing();
    }
  }
  entry.expressions = describeExpressions(object);
  if (auto *so = dynamic_cast<const PhNode *>(&object)) {
    entry.locked = so->isLocked();
    entry.lockedInHierarchy = so->isLockedInHierarchy();
  }
  if (auto *node = dynamic_cast<const PhSceneNode *>(&object)) {
    entry.objectKind = PhSceneObjectKind::Node;
    entry.transformLocked = node->isTransformLocked();
    if (const auto *layer = dynamic_cast<const PhLayer *>(node))
      entry.decidedProperties = layer->placedProperties();
    if (const PhSceneNode *above = shownUnder(*node))
      entry.parentId = above->id();
    entry.ofModel = node->hasFlag(PhNodeFlag::OfModel);
    entry.active = ownSwitch(object, "active", node->isActive());
    entry.tag = node->tag();
    entry.siblingIndex = siblingIndexOf(*node);
    entry.hiddenInHierarchy = !phIsListed(*node);
    for (const PhAbsentComponent &absent : node->absentComponents())
      entry.absentComponents.push_back(
          {.typeName = absent.archive.value("__type", std::string()),
           .id = absent.archive.value("id", std::string()),
           .index = static_cast<int>(absent.index)});
  } else if (auto *component = dynamic_cast<const PhComponent *>(&object)) {
    entry.objectKind = PhSceneObjectKind::Component;
    if (auto *node = component->ownerNode())
      entry.parentId = node->id();
    entry.active = ownSwitch(object, "enabled", component->isEnabled());
    entry.siblingIndex = componentIndexOf(component);
    entry.hiddenInHierarchy = !phIsListed(*component);
    entry.ofModel = component->hasFlag(PhComponentFlag::OfModel);
  } else if (auto *node = dynamic_cast<const PhGraphNode *>(&object)) {
    entry.objectKind = PhSceneObjectKind::GraphNode;
    // Groups nest their sub-graph: report the owning group so the outliner
    // shows parent/child. Interface anchors are structural, hidden here.
    if (auto *parent = node->parent())
      entry.parentId = parent->id();
    entry.hiddenInHierarchy =
        dynamic_cast<const PhGraphInterfaceNode *>(&object) != nullptr;
    for (const PhGraphPort *port : node->allPorts())
      entry.ports.push_back({.id = port->id(),
                             .name = port->name(),
                             .direction = port->direction(),
                             .kind = port->kind(),
                             .dataType = port->dataType(),
                             .drivesProperty = port->drivesProperty()});
  }
  return entry;
}

PhSceneObjectDirectoryEntry describeSceneObject(const PhObject &object) {
  return Describer().describe(object);
}

namespace {

// What was said of an object, and what that hangs on besides the object's own
// properties, which tell when they change.
struct Known {
  // Where an entry of a thing is from: its scene, not itself.
  struct Place {
    uint32_t flags = 0;
    size_t children = 0;
    size_t components = 0;
    int siblingIndex = -1;
    bool isLoaded = false;
    bool isStarted = false;
    bool isActive = false;
    bool isLocked = false;
    bool operator==(const Place &) const = default;
  };
  // One it refers to, and as of when: given another name, or loaded, it says
  // nothing here.
  struct Resource {
    std::shared_ptr<const PhResource> resource;
    uint64_t revision = 0;
    uint64_t version = 0;
  };

  uint64_t serial = 0;
  uint64_t revision = 0;
  // The object as either, while it is the one of `serial`.
  const PhSceneNode *node = nullptr;
  const PhComponent *component = nullptr;
  Place place;
  std::vector<Resource> resources;
  std::shared_ptr<const PhSceneObjectDirectoryEntry> entry;

  // No script, preview or expression: those have a say in what is shown, and
  // not all of them tell.
  static bool isPlain(const PhObject &object) {
    return !object.script() && !object.previewValues() && !object.expressions();
  }

  Place placeNow(Describer &describer) const {
    Place now;
    const PhNode &object =
        node ? static_cast<const PhNode &>(*node) : *component;
    now.isLoaded = object.isLoaded();
    now.isStarted = object.isStarted();
    now.isLocked = object.isLockedInHierarchy();
    if (node) {
      now.flags = node->flags();
      now.children = node->childCount();
      now.components = node->componentCount();
      now.siblingIndex = describer.siblingIndexOf(*node, place.siblingIndex);
      now.isActive = node->isActiveInHierarchy();
    } else {
      now.flags = (component->hasFlag(PhComponentFlag::EditorOnly) ? 1u : 0u) |
                  (component->hasFlag(PhComponentFlag::OfModel) ? 2u : 0u) |
                  (component->hasFlag(PhComponentFlag::Hidden) ? 4u : 0u);
      now.siblingIndex = componentIndexOf(component);
    }
    return now;
  }

  const std::string &parentIdNow() const {
    static const std::string none;
    const PhSceneNode *above =
        node ? shownUnder(*node) : component->ownerNode();
    return above ? above->id() : none;
  }

  // Takes down what `entry`, just made of the object, hangs on; or nothing,
  // where it is not to be told that it changed.
  static Known of(const PhObject &object, const RowsOfType *rows,
                  std::shared_ptr<const PhSceneObjectDirectoryEntry> entry,
                  Describer &describer) {
    Known known;
    known.serial = object.serial();
    if (!rows || !rows->bases.front()->meta(PhMeta::TellsChanges) ||
        rows->feature || !rows->features.empty() || !rows->options.empty() ||
        !isPlain(object) || !entry->absentComponents.empty())
      return known;
    known.node = dynamic_cast<const PhSceneNode *>(&object);
    known.component =
        known.node ? nullptr : dynamic_cast<const PhComponent *>(&object);
    if (!known.node && !known.component)
      return known;
    known.revision = object.propertyRevision();
    known.place = known.placeNow(describer);
    for (const RowsOfType::Property &property : rows->properties)
      if (property.refers)
        forEachResource(
            *property.info,
            property.info->getValue(rows->bases.front()->castTo(
                const_cast<PhObject *>(&object), rows->bases[property.base])),
            [&](std::shared_ptr<const PhResource> resource, int) {
              const uint64_t revision = resource->propertyRevision();
              const uint64_t version = resource->version();
              known.resources.push_back(
                  {std::move(resource), revision, version});
            });
    known.entry = std::move(entry);
    return known;
  }

  bool stillStands(const PhObject &object, Describer &describer) const {
    if (!entry || object.propertyRevision() != revision || !isPlain(object) ||
        (node && !node->absentComponents().empty()) ||
        placeNow(describer) != place || parentIdNow() != entry->parentId)
      return false;
    return std::ranges::all_of(resources, [](const Resource &each) {
      return each.resource->propertyRevision() == each.revision &&
             each.resource->version() == each.version;
    });
  }
};

} // namespace

struct PhSceneObjectDescriber::Impl {
  // Of the last time, in its order.
  std::vector<PhObject *> objects;
  std::vector<Known> known;
  PhSceneObjectDirectory last;

  // When that was. While no more than what an object says itself is another
  // since then, only those that told of a change are looked at.
  uint64_t changesUntil = PhObjectChanges::now();
  uint64_t scene = 0; // PhObject::serial
  uint64_t treeRevision = 0;
  uint64_t stateRevision = 0;

  // Places in the lists above, by the serial() of the object there, and of a
  // resource it refers to (or did); made when they are first asked for.
  bool isLookUpMade = false;
  std::unordered_map<uint64_t, uint32_t> placeOf;
  std::unordered_multimap<uint64_t, uint32_t> usersOf;
  // Those that do not tell.
  std::set<uint32_t> untold;

  void makeLookUp() {
    if (isLookUpMade)
      return;
    isLookUpMade = true;
    placeOf.clear();
    usersOf.clear();
    untold.clear();
    for (uint32_t at = 0; at < known.size(); ++at) {
      placeOf.emplace(known[at].serial, at);
      noteKnown(at);
    }
  }

  void noteKnown(uint32_t at) {
    if (known[at].entry)
      untold.erase(at);
    else
      untold.insert(at);
    for (const Known::Resource &each : known[at].resources) {
      const uint64_t serial = each.resource->serial();
      const auto [first, last] = usersOf.equal_range(serial);
      if (std::none_of(first, last,
                       [at](const auto &user) { return user.second == at; }))
        usersOf.emplace(serial, at);
    }
  }

  // The last directory, with those anew that are not as it says. Nothing when
  // that has a say in what others are: one with another id, which those under
  // it name.
  std::optional<PhSceneObjectDirectory>
  describeAgain(const std::vector<uint64_t> &changed) {
    makeLookUp();
    std::set<uint32_t> asked = untold;
    for (const uint64_t serial : changed) {
      if (const auto it = placeOf.find(serial); it != placeOf.end())
        asked.insert(it->second);
      for (auto [it, end] = usersOf.equal_range(serial); it != end; ++it)
        asked.insert(it->second);
    }
    Describer describer;
    PhSceneObjectDirectory directory = last;
    bool isSameShape = true;
    for (const uint32_t at : asked) {
      const PhObject &object = *objects[at];
      if (known[at].stillStands(object, describer))
        continue;
      auto entry = std::make_shared<const PhSceneObjectDirectoryEntry>(
          describer.describe(object));
      const PhSceneObjectDirectoryEntry &before = last.objects[at];
      if (before.id != entry->id)
        return std::nullopt;
      isSameShape = isSameShape && before.parentId == entry->parentId &&
                    before.siblingIndex == entry->siblingIndex;
      directory.objects.replace(at, entry);
      known[at] = Known::of(object, describer.rowsOf(object), std::move(entry),
                            describer);
      noteKnown(at);
    }
    if (!isSameShape)
      directory.index();
    last = directory;
    return directory;
  }
};

PhSceneObjectDescriber::PhSceneObjectDescriber()
    : _impl(std::make_unique<Impl>()) {}
PhSceneObjectDescriber::~PhSceneObjectDescriber() = default;

PhSceneObjectDirectory PhSceneObjectDescriber::describe(const PhScene &scene) {
  // ⚠️ Taken before anything is read: what changes meanwhile is told of again.
  std::vector<uint64_t> changed;
  const bool isTold = PhObjectChanges::since(_impl->changesUntil, changed);
  const uint64_t treeRevision = scene.treeRevision();
  const uint64_t stateRevision = scene.stateRevision();
  const PhSceneNode *root = scene.rootSceneNode();
  if (isTold && root && _impl->scene == scene.serial() &&
      _impl->treeRevision == treeRevision &&
      _impl->stateRevision == stateRevision &&
      _impl->last.rootObjectId == root->id())
    if (auto directory = _impl->describeAgain(changed))
      return *std::move(directory);
  _impl->scene = scene.serial();
  _impl->treeRevision = treeRevision;
  _impl->stateRevision = stateRevision;
  _impl->isLookUpMade = false;

  PhSceneObjectDirectory directory;
  if (root) {
    directory.rootObjectId = root->id();
    directory.rootObjectKind = PhSceneObjectKind::Node;
  } else if (dynamic_cast<const PhGraphScene *>(&scene)) {
    directory.rootObjectKind = PhSceneObjectKind::GraphNode;
  }

  Describer describer;
  std::vector<PhObject *> &objects = _impl->objects;
  objects = scene.collectObjects();
  std::erase(objects, nullptr);
  directory.objects.reserve(objects.size());
  std::vector<Known> &before = _impl->known;
  std::vector<Known> now;
  now.reserve(objects.size());
  // Where each was, once one is not where it was.
  std::unordered_map<uint64_t, size_t> places;
  const auto knownOf = [&](uint64_t serial) -> Known * {
    const size_t at = now.size();
    if (at < before.size() && before[at].serial == serial)
      return &before[at];
    if (places.empty())
      for (size_t i = 0; i < before.size(); ++i)
        places.emplace(before[i].serial, i);
    const auto found = places.find(serial);
    return found == places.end() ? nullptr : &before[found->second];
  };
  // Each where it was, so that what finds them still does.
  bool isSameShape = true;
  for (auto *object : objects) {
    const size_t at = now.size();
    Known *known = knownOf(object->serial());
    if (known && known->stillStands(*object, describer)) {
      directory.objects.push_back(known->entry);
      now.push_back(std::move(*known));
    } else {
      auto entry = std::make_shared<const PhSceneObjectDirectoryEntry>(
          describer.describe(*object));
      directory.objects.push_back(entry);
      now.push_back(Known::of(*object, describer.rowsOf(*object),
                              std::move(entry), describer));
    }
    const auto &entries = _impl->last.objects;
    isSameShape =
        isSameShape && at < entries.size() &&
        (&entries[at] == &directory.objects[at] ||
         (entries[at].id == directory.objects[at].id &&
          entries[at].parentId == directory.objects[at].parentId &&
          entries[at].siblingIndex == directory.objects[at].siblingIndex));
  }
  if (isSameShape && _impl->last._index &&
      directory.objects.size() == _impl->last.objects.size())
    directory._index = _impl->last._index;
  else
    directory.index();
  before = std::move(now);
  _impl->last = directory;
  return directory;
}

PhSceneObjectDirectory buildSceneObjectDirectory(const PhScene &scene) {
  return PhSceneObjectDescriber().describe(scene);
}

// The snapshot a remote caller reads the scene from (SceneServer.
// getObjectDirectory), so its records travel as values.
PH_REGISTRATION {
  PhType<PhSceneResourceReference>("SceneResourceReference")
      .module("Scene")
      .constructor<>()
      .property("propertyName", &PhSceneResourceReference::propertyName)
      .property("refTypeName", &PhSceneResourceReference::refTypeName)
      .property("resourceId", &PhSceneResourceReference::resourceId)
      .property("resourceName", &PhSceneResourceReference::resourceName)
      .property("elementIndex", &PhSceneResourceReference::elementIndex);

  PhType<PhSceneObjectPort>("SceneObjectPort")
      .module("Scene")
      .constructor<>()
      .property("id", &PhSceneObjectPort::id)
      .property("name", &PhSceneObjectPort::name)
      .property("direction", &PhSceneObjectPort::direction)
      .property("kind", &PhSceneObjectPort::kind)
      .property("dataType", &PhSceneObjectPort::dataType)
      .property("drivesProperty", &PhSceneObjectPort::drivesProperty);

  PhType<PhSceneObjectExpression>("SceneObjectExpression")
      .module("Scene")
      .constructor<>()
      .property("key", &PhSceneObjectExpression::key)
      .property("text", &PhSceneObjectExpression::text)
      .property("result", &PhSceneObjectExpression::result)
      .property("error", &PhSceneObjectExpression::error)
      .property("driving", &PhSceneObjectExpression::driving);

  PhType<PhSceneAbsentComponent>("SceneAbsentComponent")
      .module("Scene")
      .constructor<>()
      .property("type", &PhSceneAbsentComponent::typeName)
      .property("id", &PhSceneAbsentComponent::id)
      .property("index", &PhSceneAbsentComponent::index);

  PhType<PhSceneObjectDirectoryEntry>("SceneObjectDirectoryEntry")
      .module("Scene")
      .constructor<>()
      .property("id", &PhSceneObjectDirectoryEntry::id)
      .property("parentId", &PhSceneObjectDirectoryEntry::parentId)
      .property("name", &PhSceneObjectDirectoryEntry::name)
      .property("kind", &PhSceneObjectDirectoryEntry::objectKind)
      .property("type", &PhSceneObjectDirectoryEntry::typeName)
      .property("tag", &PhSceneObjectDirectoryEntry::tag)
      .property("siblingIndex", &PhSceneObjectDirectoryEntry::siblingIndex)
      .property("active", &PhSceneObjectDirectoryEntry::active)
      .property("ofModel", &PhSceneObjectDirectoryEntry::ofModel)
      .property("locked", &PhSceneObjectDirectoryEntry::locked)
      .property("transformLocked",
                &PhSceneObjectDirectoryEntry::transformLocked)
      .property("error", &PhSceneObjectDirectoryEntry::error)
      .property("scriptClass", &PhSceneObjectDirectoryEntry::scriptClass)
      .property("editableProperties",
                &PhSceneObjectDirectoryEntry::editableProperties)
      .property("decidedProperties",
                &PhSceneObjectDirectoryEntry::decidedProperties)
      .property("properties", &PhSceneObjectDirectoryEntry::propertyValues)
      .property("unsupportedFeature",
                &PhSceneObjectDirectoryEntry::unsupportedFeature)
      .property("unsupportedProperties",
                &PhSceneObjectDirectoryEntry::unsupportedProperties)
      .property("ports", &PhSceneObjectDirectoryEntry::ports)
      .property("expressions", &PhSceneObjectDirectoryEntry::expressions)
      .property("absentComponents",
                &PhSceneObjectDirectoryEntry::absentComponents);

  PhType<PhSceneObjectDirectory>("SceneObjectDirectory")
      .module("Scene")
      .constructor<>()
      .property("rootId", &PhSceneObjectDirectory::rootObjectId)
      .property(
          "objects",
          [](const PhSceneObjectDirectory &directory) {
            return std::vector<PhSceneObjectDirectoryEntry>(
                directory.objects.begin(), directory.objects.end());
          },
          [](PhSceneObjectDirectory &directory,
             const std::vector<PhSceneObjectDirectoryEntry> &entries) {
            PhSceneObjectDirectory given;
            given.rootObjectId = std::move(directory.rootObjectId);
            given.rootObjectKind = std::move(directory.rootObjectKind);
            for (const PhSceneObjectDirectoryEntry &entry : entries)
              given.objects.push_back(
                  std::make_shared<const PhSceneObjectDirectoryEntry>(entry));
            directory = std::move(given);
          });
}
