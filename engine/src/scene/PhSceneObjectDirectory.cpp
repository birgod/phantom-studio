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
#include "scene/PhTreeChanges.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scripting/PhScriptHost.hpp"
#include "scripting/PhScriptSource.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <climits>
#include <deque>
#include <list>
#include <mutex>
#include <numeric>
#include <optional>
#include <stdexcept>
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
    size_t slot = 0; // in PhSceneObjectNames::values
  };
  struct Needed {
    const PhPropertyInfo *info = nullptr;
    PhPhysicsFeature feature{};
  };

  std::string typeName;
  std::vector<const PhTypeInfo *> bases; // the type itself first
  std::vector<Property> properties;
  std::shared_ptr<const PhSceneObjectNames> names;
  // What offers choices, and the method that names them.
  std::vector<std::pair<std::string, std::string>> options;
  std::optional<PhPhysicsFeature> feature;
  std::vector<Needed> features;

  // The properties: its type's own, then -- for a node or a component -- those
  // every node (PhSceneNode) or every component (PhComponent) has, which its
  // type inherits rather than declares.
  //
  // `known` are the names of its last time, kept if they are still those.
  RowsOfType(const PhTypeInfo &type,
             std::shared_ptr<const PhSceneObjectNames> &known)
      : typeName(type.name()) {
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

    PhSceneObjectNames shown;
    std::unordered_set<std::string_view> seen;
    std::unordered_set<std::string_view> references;
    for (size_t base = 0; base < bases.size(); ++base)
      for (size_t i = 0; i < bases[base]->propertyCount(); ++i) {
        const PhPropertyInfo &info = *bases[base]->getPropertyAt(i);
        const std::string &name = info.name();
        Property property;
        property.info = &info;
        property.base = base;
        property.isNamed = !name.empty() && name != "id";
        property.repeats = !seen.insert(name).second;
        property.refers = (info.refType() || info.elementRefType()) &&
                          references.insert(name).second;
        properties.push_back(property);
        if (!info.isReadOnly() && name != "id" &&
            std::ranges::find(shown.editable, name) == shown.editable.end())
          shown.editable.push_back(name);
        if (property.isNamed && !property.repeats)
          shown.values.push_back(name);
      }
    std::ranges::sort(shown.values);
    for (Property &property : properties)
      if (property.isNamed)
        property.slot = static_cast<size_t>(
            std::ranges::lower_bound(shown.values, property.info->name()) -
            shown.values.begin());
    if (!known || *known != shown)
      known = std::make_shared<const PhSceneObjectNames>(std::move(shown));
    names = known;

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
  // By type, from one describer to the next, so that their entries share them.
  // ⚠️ Nothing else of a type may be kept: a script's class is defined anew.
  using Names = std::unordered_map<const PhTypeInfo *,
                                   std::shared_ptr<const PhSceneObjectNames>>;

  explicit Describer(Names &names) : _names(names) {}

  void describe(const PhObject &object, PhSceneObjectDirectoryEntry &entry);
  std::shared_ptr<const PhSceneObjectDirectoryEntry>
  describe(const PhObject &object) {
    auto entry = std::make_shared<PhSceneObjectDirectoryEntry>();
    describe(object, *entry);
    return entry;
  }

  const RowsOfType *rowsOf(const PhObject &object);
  // `guess`: where it probably is.
  int siblingIndexOf(const PhSceneNode &node, int guess = -1);

private:
  std::optional<PhPhysicsCapabilities>
  physicsCapabilitiesFor(const PhObject &object);
  void describeProperties(const PhObject &object, const RowsOfType &rows,
                          PhSceneObjectDirectoryEntry &entry);

  Names &_names;
  std::unordered_map<const PhTypeInfo *, RowsOfType> _rows;
  std::unordered_map<const PhSceneNode *, int> _siblingIndices;
  int _siblingsSought = 0;
  // The world of what has none above it, by scene.
  std::unordered_map<const PhScene3d *, const PhPhysicsWorldComponent3d *>
      _defaultWorlds;
};

const RowsOfType *Describer::rowsOf(const PhObject &object) {
  const PhTypeInfo *type = object.typeInfo();
  if (!type)
    return nullptr;
  if (const auto found = _rows.find(type); found != _rows.end())
    return &found->second;
  return &_rows.try_emplace(type, *type, _names[type]).first->second;
}

int Describer::siblingIndexOf(const PhSceneNode &node, int guess) {
  const PhSceneNode *parent = node.parentNode();
  if (!parent)
    return -1;
  if (guess >= 0 && parent->childNode(static_cast<size_t>(guess)) == &node)
    return guess;
  // A few one by one, and from the end, where what comes mostly goes.
  if (_siblingsSought < 8) {
    ++_siblingsSought;
    for (size_t i = parent->childCount(); i-- > 0;)
      if (parent->childNode(i) == &node)
        return static_cast<int>(i);
    return -1;
  }
  // More of them all of a parent's at once: each would count through its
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
  entry.editableProperties = rows.names;

  std::vector<void *> at;
  at.reserve(rows.bases.size());
  for (const PhTypeInfo *base : rows.bases)
    at.push_back(rows.bases.front()->castTo(self, base));

  std::vector<PhVariant> values(rows.names->values.size());

  for (const RowsOfType::Property &property : rows.properties) {
    const bool isShown = property.isNamed &&
                         !(property.repeats && values[property.slot].isValid());
    if (!isShown && !property.refers)
      continue;
    PhVariant value = property.info->getValue(at[property.base]);
    if (property.refers)
      appendResourceReferences(entry.resourceReferences, *property.info, value);
    if (isShown)
      values[property.slot] = std::move(value);
  }
  entry.propertyValues = PhSceneObjectValues(rows.names, std::move(values));

  // Choices for properties whose type declares a PhMeta::OptionsMethod (a
  // backend list, a device list, ...). Evaluated while the object is reachable,
  // since the panel only ever sees this snapshot.
  for (const auto &[name, method] : rows.options)
    if (const PhVariant options = object.typeInfo()->invoke(method, self);
        options.isString())
      entry.propertyOptions.add(name, options.toString());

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
      entry.unsupportedProperties.add(
          needed.info->name(),
          std::string(phPhysicsFeatureName(needed.feature)));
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

PhSceneObjectEditable::operator const std::vector<std::string> &() const {
  static const std::vector<std::string> none;
  return _names ? _names->editable : none;
}

PhSceneObjectValues::PhSceneObjectValues(const Map &values) {
  auto names = std::make_shared<PhSceneObjectNames>();
  for (const auto &[name, value] : values)
    names->values.push_back(name);
  std::ranges::sort(names->values);
  for (const std::string &name : names->values)
    _values.push_back(values.at(name));
  _names = std::move(names);
}

PhSceneObjectValues::Iterator
PhSceneObjectValues::find(std::string_view name) const {
  if (!_names)
    return end();
  const std::vector<std::string> &names = _names->values;
  const auto found = std::ranges::lower_bound(names, name);
  const auto at = static_cast<size_t>(found - names.begin());
  return found != names.end() && *found == name && _values[at].isValid()
             ? Iterator(*this, at)
             : end();
}

const PhVariant &PhSceneObjectValues::at(std::string_view name) const {
  const Iterator found = find(name);
  if (found == end())
    throw std::out_of_range("no property of that name is shown");
  return found->second;
}

PhSceneObjectValues::Map PhSceneObjectValues::map() const {
  Map all;
  for (const auto &[name, value] : *this)
    all.emplace(name, value);
  return all;
}

struct PhSceneObjectDirectory::Reads {
  std::mutex mutex;
  std::vector<std::string> ids;
};

void PhSceneObjectDirectory::noteRead(
    const PhSceneObjectDirectoryEntry &entry) const {
  if (!_reads || !entry.read.note())
    return;
  const std::lock_guard lock(_reads->mutex);
  _reads->ids.push_back(entry.id);
}

void PhSceneObjectDirectory::index() {
  auto index = std::make_shared<Index>();
  index->byId.resize(objects.size());
  std::iota(index->byId.begin(), index->byId.end(), 0u);
  index->byParent = index->byId;
  std::vector<const PhSceneObjectDirectoryEntry *> entries;
  entries.reserve(objects.size());
  for (const PhSceneObjectDirectoryEntry &entry : objects)
    entries.push_back(&entry);
  std::ranges::sort(index->byId, {}, [&](uint32_t at) {
    return std::tuple(std::string_view(entries[at]->id), at);
  });
  std::ranges::sort(index->byParent, {}, [&](uint32_t at) {
    return std::tuple(std::string_view(entries[at]->parentId),
                      placeOf(*entries[at]), at);
  });
  for (uint32_t at = 0; at < entries.size(); ++at)
    index->byType[entries[at]->typeName].push_back(at);
  _index = std::move(index);
}

void PhSceneObjectDirectory::indexFrom(const PhSceneObjectDirectory &before,
                                       const std::vector<uint32_t> &now,
                                       std::vector<uint32_t> others) {
  std::ranges::sort(others);
  const auto twice = std::ranges::unique(others);
  others.erase(twice.begin(), twice.end());
  if (!before._index || others.size() > objects.size() / 8)
    return index();
  std::vector<char> isOther(objects.size(), 0);
  for (const uint32_t at : others)
    isOther[at] = 1;
  const auto follow = [&](const std::vector<uint32_t> &were,
                          const auto &keyOf) {
    std::vector<uint32_t> kept;
    kept.reserve(objects.size());
    for (const uint32_t was : were)
      if (const uint32_t at = now[was];
          at != PhTreeSpans::kNone && !isOther[at])
        kept.push_back(at);
    std::ranges::sort(others, {}, keyOf);
    std::vector<uint32_t> all;
    all.reserve(objects.size());
    auto from = kept.begin();
    for (const uint32_t at : others) {
      const auto to =
          std::ranges::lower_bound(from, kept.end(), keyOf(at), {}, keyOf);
      all.insert(all.end(), from, to);
      all.push_back(at);
      from = to;
    }
    all.insert(all.end(), from, kept.end());
    return all;
  };
  auto index = std::make_shared<Index>();
  index->byId = follow(before._index->byId, [this](uint32_t at) {
    return std::tuple(std::string_view(objects[at].id), at);
  });
  index->byParent = follow(before._index->byParent, [this](uint32_t at) {
    return std::tuple(std::string_view(objects[at].parentId),
                      placeOf(objects[at]), at);
  });
  for (const auto &[type, were] : before._index->byType) {
    std::vector<uint32_t> kept;
    kept.reserve(were.size());
    for (const uint32_t was : were)
      if (const uint32_t at = now[was];
          at != PhTreeSpans::kNone && !isOther[at])
        kept.push_back(at);
    if (!kept.empty())
      index->byType.emplace(type, std::move(kept));
  }
  for (const uint32_t at : others) {
    std::vector<uint32_t> &all = index->byType[objects[at].typeName];
    all.insert(std::ranges::lower_bound(all, at), at);
  }
  _index = std::move(index);
}

uint32_t PhSceneObjectDirectory::find(std::string_view id) const {
  if (_index) {
    const auto at =
        std::ranges::lower_bound(_index->byId, id, {}, [this](uint32_t each) {
          return std::string_view(objects[each].id);
        });
    return at == _index->byId.end() || objects[*at].id != id ? kNowhere : *at;
  }
  uint32_t at = 0;
  for (const PhSceneObjectDirectoryEntry &entry : objects) {
    if (entry.id == id)
      return at;
    ++at;
  }
  return kNowhere;
}

const PhSceneObjectDirectoryEntry *
PhSceneObjectDirectory::findObject(std::string_view id) const {
  const uint32_t at = find(id);
  if (at == kNowhere)
    return nullptr;
  const PhSceneObjectDirectoryEntry &entry = objects[at];
  noteRead(entry);
  return &entry;
}

std::vector<const PhSceneObjectDirectoryEntry *>
PhSceneObjectDirectory::childObjects(std::string_view parentId,
                                     std::string_view objectKind,
                                     bool includeHidden) const {
  std::vector<const PhSceneObjectDirectoryEntry *> entries;
  const auto take = [&](const PhSceneObjectDirectoryEntry &entry) {
    if (entry.objectKind == objectKind &&
        (includeHidden || !entry.hiddenInHierarchy)) {
      noteRead(entry);
      entries.push_back(&entry);
    }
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

std::vector<const PhSceneObjectDirectoryEntry *>
PhSceneObjectDirectory::objectsOf(std::string_view typeName) const {
  std::vector<const PhSceneObjectDirectoryEntry *> entries;
  if (_index) {
    if (const auto found = _index->byType.find(typeName);
        found != _index->byType.end())
      for (const uint32_t at : found->second)
        entries.push_back(&objects[at]);
    return entries;
  }
  for (const PhSceneObjectDirectoryEntry &entry : objects)
    if (entry.typeName == typeName)
      entries.push_back(&entry);
  return entries;
}

std::vector<const PhSceneObjectDirectoryEntry *>
PhSceneObjectDirectory::oneOfEachType() const {
  std::vector<const PhSceneObjectDirectoryEntry *> entries;
  if (_index) {
    for (const auto &[type, places] : _index->byType)
      entries.push_back(&objects[places.front()]);
    return entries;
  }
  std::unordered_set<std::string_view> seen;
  for (const PhSceneObjectDirectoryEntry &entry : objects)
    if (seen.insert(entry.typeName).second)
      entries.push_back(&entry);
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

void Describer::describe(const PhObject &object,
                         PhSceneObjectDirectoryEntry &entry) {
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
}

PhSceneObjectDirectoryEntry describeSceneObject(const PhObject &object) {
  Describer::Names names;
  PhSceneObjectDirectoryEntry entry;
  Describer(names).describe(object, entry);
  return entry;
}

namespace {

// What was said of an object, and what that hangs on besides the object's own
// properties, which tell when they change -- or not all of them (`tells`).
struct Known {
  using Queue = std::list<Known *>;

  // Where an entry of a thing is from: its scene, not itself.
  struct Place {
    uint32_t flags = 0;
    size_t children = 0;
    size_t components = 0;
    size_t absent = 0;
    int siblingIndex = -1;
    bool isLoaded = false;
    bool isStarted = false;
    bool isActive = false;
    bool isLocked = false;
    bool isPlain = false;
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
  uint32_t at = 0; // in the directory
  PhObject *object = nullptr;
  bool isNode = false;
  bool tells = false;
  bool isChanged = false; // as describeAgain is told
  bool isDue = false;     // waits because it told
  const PhTypeInfo *type = nullptr;
  uint64_t lookedAt = 0; // PhSceneObjectDescriber::Impl::turn
  std::chrono::steady_clock::time_point lookedAtTime;
  // The object as either, while it is the one of `serial`.
  const PhSceneNode *node = nullptr;
  const PhComponent *component = nullptr;
  Place place;
  std::vector<Resource> resources;
  std::shared_ptr<const PhSceneObjectDirectoryEntry> entry;

  Known() = default;
  Known(const Known &) = delete;
  Known &operator=(const Known &) = delete;
  ~Known() { leave(); }

  // Where it waits to be looked at, last.
  void waitIn(Queue &queue) {
    if (_queue)
      queue.splice(queue.end(), *_queue, _spot);
    else
      _spot = queue.insert(queue.end(), this);
    _queue = &queue;
    isDue = false;
  }
  void leave() {
    if (_queue)
      _queue->erase(_spot);
    _queue = nullptr;
    isDue = false;
  }
  bool isWaiting() const { return _queue; }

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
    now.isPlain = isPlain(object);
    if (node) {
      now.absent = node->absentComponents().size();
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

  // Takes down what `made`, just made of the object, hangs on. Of what is
  // neither a node nor a component, nothing: that is made anew each time.
  void take(PhObject &from, const RowsOfType *rows,
            std::shared_ptr<const PhSceneObjectDirectoryEntry> made,
            Describer &describer) {
    object = &from;
    serial = from.serial();
    type = from.typeInfo();
    node = dynamic_cast<const PhSceneNode *>(&from);
    component = node ? nullptr : dynamic_cast<const PhComponent *>(&from);
    isNode = node != nullptr;
    entry = std::move(made);
    resources.clear();
    if (!node && !component)
      return;
    tells = rows && rows->bases.front()->meta(PhMeta::TellsChanges) &&
            !rows->feature && rows->features.empty() && rows->options.empty() &&
            isPlain(from) && entry->absentComponents.empty();
    revision = from.propertyRevision();
    place = placeNow(describer);
    if (!rows)
      return;
    for (const RowsOfType::Property &property : rows->properties)
      if (property.refers)
        forEachResource(
            *property.info,
            property.info->getValue(
                rows->bases.front()->castTo(&from, rows->bases[property.base])),
            [&](std::shared_ptr<const PhResource> resource, int) {
              const uint64_t revision = resource->propertyRevision();
              const uint64_t version = resource->version();
              resources.push_back({std::move(resource), revision, version});
            });
  }

  // Where it was, so that its entry may be of older values but of nothing else.
  bool isInPlace(Describer &describer) const {
    return (node || component) && placeNow(describer) == place &&
           object->id() == entry->id && parentIdNow() == entry->parentId;
  }
  // As far as anything told.
  bool hasSameValues() const {
    return object->propertyRevision() == revision &&
           std::ranges::all_of(resources, [](const Resource &each) {
             return each.resource->propertyRevision() == each.revision &&
                    each.resource->version() == each.version;
           });
  }

private:
  Queue *_queue = nullptr;
  Queue::iterator _spot;
};

// Those that wait, by their type: one of each has its turn before the next of
// any, so that the only one of its kind does not wait for thousands of another.
using Queues = std::unordered_map<const PhTypeInfo *, Known::Queue>;

// When there is no more time, after a number for which there always is.
class Deadline {
public:
  Deadline(std::chrono::steady_clock::time_point until, size_t least)
      : _until(until), _least(least) {}
  bool isOver() {
    const size_t done = _done++;
    return done >= _least && done % 8 == 0 &&
           std::chrono::steady_clock::now() >= _until;
  }

  bool isPastLeast() const { return _done >= _least; }

private:
  std::chrono::steady_clock::time_point _until;
  size_t _least;
  size_t _done = 0;
};

} // namespace

struct PhSceneObjectDescriber::Impl {
  // How often the scene was described, and when for more than the rest.
  uint64_t turn = 0;
  std::chrono::steady_clock::time_point now; // as it began
  uint64_t askedAt = 0;
  Describer::Names names;
  // Those that do not tell, the longest not looked at first; and those that
  // told, and wait. Before `known`, which leave them as they go.
  Queues silent;
  Queues due;
  // Those that are read, by their ids, and for how many more times without
  // anybody reading them.
  std::shared_ptr<PhSceneObjectDirectory::Reads> reads =
      std::make_shared<PhSceneObjectDirectory::Reads>();
  std::unordered_map<std::string, int> wanted;
  std::deque<std::string> wantedNext;

  // Of the last time.
  std::vector<std::unique_ptr<Known>> known; // in the order of the directory
  PhTreeSpans spans;                         // of those
  PhSceneObjectDirectory last;

  // When that was. While something can be told of all that is another since
  // then, only that is looked at.
  uint64_t changesUntil = PhObjectChanges::now();
  uint64_t scene = 0; // PhObject::serial
  uint64_t treeUntil = 0;
  uint64_t stateUntil = 0;

  // By the serial() of the object, and of a resource it refers to; made when
  // they are first asked for.
  bool isLookUpMade = false;
  std::unordered_map<uint64_t, Known *> knownOf;
  std::unordered_map<uint64_t, std::unordered_set<Known *>> usersOf;
  // Of each in `known`, to pass by thousands that move and wait already
  // without going to any of them.
  std::vector<uint64_t> serials;
  std::vector<char> isWaitingAt; // Known::isDue
  // Where each serial is, at the serial or the next free one after it: those of
  // a scene are nearly a row of numbers, so it is there at once.
  std::vector<uint32_t> places; // a power of two, half of it free

  void makeLookUp() {
    if (isLookUpMade)
      return;
    isLookUpMade = true;
    knownOf.clear();
    usersOf.clear();
    serials.clear();
    for (const auto &each : known)
      note(*each);
    noteFrom(0);
  }
  void noteFrom(size_t first) {
    serials.resize(known.size());
    isWaitingAt.resize(known.size());
    places.assign(std::bit_ceil(known.size() * 2 + 1), PhTreeSpans::kNone);
    for (size_t at = first; at < known.size(); ++at) {
      serials[at] = known[at]->serial;
      isWaitingAt[at] = known[at]->isDue;
    }
    for (uint32_t at = 0; at < known.size(); ++at)
      places[spotOf(serials[at])] = at;
  }
  // Where `serial` is in `places`, or would be.
  size_t spotOf(uint64_t serial) const {
    size_t spot = serial & (places.size() - 1);
    while (places[spot] != PhTreeSpans::kNone &&
           serials[places[spot]] != serial)
      spot = (spot + 1) & (places.size() - 1);
    return spot;
  }
  void note(Known &each) {
    knownOf[each.serial] = &each;
    noteUses(each);
  }
  void noteUses(Known &each) {
    for (const Known::Resource &used : each.resources)
      usersOf[used.resource->serial()].insert(&each);
  }
  void forget(Known &each) {
    knownOf.erase(each.serial);
    forgetUses(each);
  }
  void forgetUses(Known &each) {
    for (const Known::Resource &used : each.resources)
      if (const auto users = usersOf.find(used.resource->serial());
          users != usersOf.end() && users->second.erase(&each) &&
          users->second.empty())
        usersOf.erase(users);
  }

  // What is known of `object` from now on, by `entry` that was just made of it.
  std::unique_ptr<Known>
  learn(PhObject &object,
        std::shared_ptr<const PhSceneObjectDirectoryEntry> entry, uint32_t at,
        Describer &describer) {
    auto known = std::make_unique<Known>();
    known->at = at;
    learn(*known, object, std::move(entry), describer);
    return known;
  }
  void learn(Known &known, PhObject &object,
             std::shared_ptr<const PhSceneObjectDirectoryEntry> entry,
             Describer &describer) {
    known.take(object, describer.rowsOf(object), std::move(entry), describer);
    known.lookedAt = turn;
    known.lookedAtTime = now;
    if (known.tells)
      known.leave();
    else
      known.waitIn(silent[known.type]);
  }

  void putDue(Known &each) {
    if (each.isDue)
      return;
    each.waitIn(due[each.type]);
    each.isDue = true;
    if (isLookUpMade)
      isWaitingAt[each.at] = true;
  }

  // Describes it anew in `directory`, and says whether it is the same one at
  // the same place as before.
  struct Renewed {
    bool isSame = true;
    bool isInPlace = true;
  };
  Renewed renew(Known &each, PhSceneObjectDirectory &directory,
                Describer &describer) {
    const uint32_t at = each.at;
    PhObject &object = *each.object;
    auto entry = describer.describe(object);
    const PhSceneObjectDirectoryEntry &before = directory.objects[at];
    const Renewed renewed{.isSame = before.id == entry->id,
                          .isInPlace =
                              before.parentId == entry->parentId &&
                              before.siblingIndex == entry->siblingIndex};
    directory.objects.replace(at, entry);
    if (isLookUpMade)
      forgetUses(each);
    learn(each, object, std::move(entry), describer);
    if (isLookUpMade) {
      noteUses(each);
      isWaitingAt[at] = false;
    }
    return renewed;
  }

  // The directory as PhTreePlan asks it. The root is not in it.
  struct Listed {
    const Impl &impl;
    uint32_t find(uint64_t serial) const {
      const auto found = impl.knownOf.find(serial);
      return found == impl.knownOf.end() ? PhTreeSpans::kNone
                                         : found->second->at;
    }
    uint32_t endOf(uint32_t at) const { return impl.spans.end[at]; }
    bool isIn(const PhSceneNode &) const { return true; }
    uint32_t firstUnder(uint32_t at) const {
      const uint32_t end = impl.spans.end[at++];
      while (at < end && !impl.known[at]->isNode)
        ++at;
      return at;
    }
    uint32_t startOfAll() const { return 0; }
  };

  // What the nodes under one were taken from, and put to.
  struct Moves {
    std::vector<int> from, to;
  };

  // Makes the last directory anew where it is not as it says. False when too
  // much is another, or one has another id, which those under it name.
  bool describeAgain(const PhSceneNode &root,
                     const std::vector<uint64_t> &changed,
                     const std::vector<PhTreeChange> &moved,
                     const std::vector<PhTreeChange> &switched,
                     bool changesWait, Describer &describer) {
    if (moved.size() + switched.size() > 64 + known.size() / 2)
      return false;
    for (const PhTreeChange &change : switched)
      if (change.find() == &root)
        return false;
    makeLookUp();
    const auto plan = phPlanTree(root, moved, Listed{*this});
    if (!plan || plan->cutCount() > known.size() / 2)
      return false;

    PhSceneObjectDirectory directory = last;
    std::vector<uint32_t> now;    // where each of the last is
    std::vector<uint32_t> others; // which are to be found in another way
    std::unordered_map<const PhSceneNode *, Moves> moves;
    if (!plan->isEmpty())
      follow(*plan, root, describer, directory, now, others, moves);

    std::vector<Known *> asked;
    const auto ask = [&](uint64_t serial) {
      if (const auto it = knownOf.find(serial); it != knownOf.end())
        asked.push_back(it->second);
    };
    // One that waits already goes on waiting: what moves tells again and again.
    const auto askChanged = [&](uint32_t at) {
      if (changesWait && isWaitingAt[at])
        return;
      Known &each = *known[at];
      if (!std::exchange(each.isChanged, true))
        asked.push_back(&each);
    };
    for (const uint64_t serial : changed) {
      if (const uint32_t at = places[spotOf(serial)];
          at != PhTreeSpans::kNone) {
        askChanged(at);
      } else if (const auto it = usersOf.find(serial); it != usersOf.end()) {
        for (const Known *each : it->second)
          askChanged(each->at);
      }
    }
    // Those under it go by it.
    for (const PhTreeChange &change : switched)
      if (const auto it = knownOf.find(change.serial); it != knownOf.end())
        for (uint32_t at = it->second->at; at < spans.end[it->second->at]; ++at)
          asked.push_back(known[at].get());
    for (auto &[parent, each] : moves) {
      ask(parent->serial());
      std::ranges::sort(each.from);
      std::ranges::sort(each.to);
      if (each.from == each.to)
        continue;
      // Those after it are at other places among their siblings.
      const int first =
          std::min(each.from.empty() ? INT_MAX : each.from.front(),
                   each.to.empty() ? INT_MAX : each.to.front());
      for (size_t i = static_cast<size_t>(std::max(first, 0));
           i < parent->childCount(); ++i)
        ask(parent->childNode(i)->serial());
    }
    std::ranges::sort(asked, {}, &Known::at);
    const auto twice = std::ranges::unique(asked);
    asked.erase(twice.begin(), twice.end());

    for (Known *each : asked) {
      const bool isChanged = std::exchange(each->isChanged, false);
      if (each->isInPlace(describer)) {
        if (each->tells ? each->hasSameValues() : !isChanged)
          continue;
        if (changesWait) {
          putDue(*each);
          continue;
        }
      }
      const uint32_t at = each->at;
      const Renewed renewed = renew(*each, directory, describer);
      if (!renewed.isSame) {
        for (const auto &one : known)
          one->isChanged = false;
        return false;
      }
      if (!renewed.isInPlace)
        others.push_back(at);
    }
    if (!plan->isEmpty() || !others.empty()) {
      if (now.empty()) {
        now.resize(directory.objects.size());
        std::iota(now.begin(), now.end(), 0u);
      }
      directory.indexFrom(last, now, std::move(others));
    }
    last = std::move(directory);
    return true;
  }

  void follow(const PhTreePlan &plan, const PhSceneNode &root,
              Describer &describer, PhSceneObjectDirectory &directory,
              std::vector<uint32_t> &now, std::vector<uint32_t> &others,
              std::unordered_map<const PhSceneNode *, Moves> &moves) {
    const uint32_t first = plan.first();
    const auto size = static_cast<uint32_t>(known.size());
    // Taken out, they may be put in elsewhere, and be as they were.
    std::unordered_map<uint64_t, std::unique_ptr<Known>> taken;
    for (const PhTreePlan::Cut &cut : plan.cuts) {
      const uint32_t above = spans.above[cut.from];
      const PhSceneNode *parent =
          above == PhTreeSpans::kNone
              ? &root
              : dynamic_cast<const PhSceneNode *>(known[above]->object);
      moves[parent].from.push_back(last.objects[cut.from].siblingIndex);
      for (uint32_t at = cut.from; at < cut.to; ++at) {
        forget(*known[at]);
        const uint64_t serial = known[at]->serial;
        taken.emplace(serial, std::move(known[at]));
      }
    }
    const auto from = static_cast<ptrdiff_t>(first);
    std::vector<std::unique_ptr<Known>> were(
        std::make_move_iterator(known.begin() + from),
        std::make_move_iterator(known.end()));
    known.resize(first);
    const std::vector<uint32_t> aboveWere(spans.above.begin() + from,
                                          spans.above.end());
    spans.above.resize(first);
    now.assign(size, PhTreeSpans::kNone);
    std::iota(now.begin(), now.begin() + from, 0u);
    PhSceneObjectEntries objects;
    objects.append(last.objects, 0, first);

    const auto keep = [&](uint32_t begin, uint32_t end) {
      objects.append(last.objects, begin, end);
      for (uint32_t was = begin; was < end; ++was) {
        const uint32_t above = aboveWere[was - first];
        spans.above.push_back(above == PhTreeSpans::kNone ? above : now[above]);
        now[was] = static_cast<uint32_t>(known.size());
        were[was - first]->at = now[was];
        known.push_back(std::move(were[was - first]));
      }
    };
    const auto add = [&](PhObject &object, uint32_t above) {
      const auto at = static_cast<uint32_t>(known.size());
      std::unique_ptr<Known> own;
      if (const auto it = taken.find(object.serial());
          it != taken.end() && it->second->isInPlace(describer) &&
          (!it->second->tells || it->second->hasSameValues())) {
        own = std::move(it->second);
        own->at = at;
        objects.push_back(own->entry);
      } else {
        auto entry = describer.describe(object);

        objects.push_back(entry);
        own = learn(object, std::move(entry), at, describer);
      }
      note(*own);
      known.push_back(std::move(own));
      spans.above.push_back(above);
      others.push_back(at);
      return at;
    };
    const auto addAll = [&](const auto &self, PhSceneNode &node,
                            uint32_t above) -> void {
      const uint32_t at = add(node, above);
      for (size_t i = 0; i < node.componentCount(); ++i)
        add(*node.nodeComponentAt(i), at);
      for (size_t i = 0; i < node.childCount(); ++i)
        self(self, *node.childNode(i), at);
    };
    const auto come = [&](const PhTreePlan::Put &put) {
      const PhSceneNode *parent = put.node->parentNode();
      moves[parent].to.push_back(static_cast<int>(put.index));
      addAll(addAll, *put.node, Listed{*this}.find(parent->serial()));
    };
    plan.follow(size, keep, come);
    spans.close(first);
    noteFrom(first);
    directory.objects = std::move(objects);
  }

  void describeAll(const PhScene &scene, bool changesWait,
                   Describer &describer);
  void lookAtTheRest(const Limit &limit, Describer &describer);
};

// The values of `last` that may be others by now, for as long as there is time:
// those somebody reads, those that told, and the silent ones.
void PhSceneObjectDescriber::Impl::lookAtTheRest(const Limit &limit,
                                                 Describer &describer) {
  using Clock = std::chrono::steady_clock;
  // As many as a small scene has are always looked at: what it says hangs on
  // no clock.
  constexpr size_t kLeast = 64;
  constexpr int kTimesUnread = 30;

  const Clock::time_point start = Clock::now();
  const bool isEndless = limit.time > std::chrono::hours(1);
  const auto after = [&](std::chrono::nanoseconds time) {
    return isEndless
               ? Clock::time_point::max()
               : start + std::chrono::duration_cast<Clock::duration>(time);
  };

  std::vector<std::string> read;
  {
    const std::lock_guard lock(reads->mutex);
    read.swap(reads->ids);
  }
  for (std::string &id : read)
    if (const auto [it, isNew] = wanted.insert_or_assign(id, kTimesUnread);
        isNew)
      wantedNext.push_back(std::move(id));

  bool isInPlace = true;
  const auto look = [&](Known &each) {
    const Renewed renewed = renew(each, last, describer);
    isInPlace = isInPlace && renewed.isSame && renewed.isInPlace;
  };

  // The last quarter is for the silent ones, whatever else there is.
  const Clock::time_point early = after(limit.time / 4 * 3);
  Deadline forRead(early, kLeast);
  for (size_t left = wantedNext.size(); left > 0 && !forRead.isOver(); --left) {
    std::string id = std::move(wantedNext.front());
    wantedNext.pop_front();
    const auto it = wanted.find(id);
    const uint32_t at = last.find(id);
    // One that tells is as it should be until it waits, which it only does
    // while changes do.
    if (at == PhSceneObjectDirectory::kNowhere || it->second-- <= 0 ||
        (known[at]->tells && !limit.changesWait)) {
      wanted.erase(it);
      continue;
    }
    if (known[at]->isWaiting() && known[at]->lookedAt != turn)
      look(*known[at]);
    wantedNext.push_back(std::move(id));
  }

  const auto goThrough = [&](Queues &queues, Deadline &deadline) {
    std::vector<Known::Queue *> all;
    for (auto &[type, queue] : queues)
      if (!queue.empty())
        all.push_back(&queue);
    for (bool isAny = true; isAny;) {
      isAny = false;
      for (Known::Queue *queue : all) {
        if (queue->empty() || queue->front()->lookedAt == turn)
          continue;
        if (deadline.isPastLeast() && limit.changesWait &&
            now - queue->front()->lookedAtTime < limit.apart)
          continue;
        if (deadline.isOver())
          return;
        look(*queue->front());
        isAny = true;
      }
    }
  };
  Deadline forDue(early, kLeast), forSilent(after(limit.time), kLeast);
  goThrough(due, forDue);
  goThrough(silent, forSilent);

  if (!isInPlace)
    last.index();
}

PhSceneObjectDescriber::PhSceneObjectDescriber()
    : _impl(std::make_unique<Impl>()) {}
PhSceneObjectDescriber::~PhSceneObjectDescriber() = default;

PhSceneObjectDirectory PhSceneObjectDescriber::describe(const PhScene &scene) {
  return describe(scene, Limit());
}

bool PhSceneObjectDescriber::isBehind() const {
  const auto isAny = [](const Queues &queues, const auto &isLate) {
    return std::ranges::any_of(queues, [&](const auto &each) {
      return !each.second.empty() && isLate(*each.second.front());
    });
  };
  return isAny(_impl->due, [](const Known &) { return true; }) ||
         isAny(_impl->silent, [&](const Known &each) {
           return each.lookedAt < _impl->askedAt;
         });
}

PhSceneObjectDirectory PhSceneObjectDescriber::describe(const PhScene &scene,
                                                        const Limit &limit) {
  ++_impl->turn;
  _impl->now = std::chrono::steady_clock::now();
  if (!limit.isRest)
    _impl->askedAt = _impl->turn;
  // ⚠️ Taken before anything is read: what changes meanwhile is told of again.
  std::vector<uint64_t> changed;
  std::vector<PhTreeChange> moved, switched;
  const bool isOther =
      std::exchange(_impl->scene, scene.serial()) != scene.serial();
  const bool isTold[] = {
      PhObjectChanges::since(_impl->changesUntil, changed),
      scene.treeChanges().since(_impl->treeUntil, moved),
      scene.stateChanges().since(_impl->stateUntil, switched)};
  const PhSceneNode *root = scene.rootSceneNode();
  Describer describer(_impl->names);
  if (isOther || std::ranges::count(isTold, false) || !root ||
      _impl->last.rootObjectId != root->id() ||
      !_impl->describeAgain(*root, changed, moved, switched, limit.changesWait,
                            describer))
    _impl->describeAll(scene, limit.changesWait, describer);
  _impl->lookAtTheRest(limit, describer);
  return _impl->last;
}

// Goes through all there are, for what is another as well as for what came.
void PhSceneObjectDescriber::Impl::describeAll(const PhScene &scene,
                                               bool changesWait,
                                               Describer &describer) {
  isLookUpMade = false;
  const PhSceneNode *root = scene.rootSceneNode();
  PhSceneObjectDirectory directory;
  directory._reads = reads;
  if (root) {
    directory.rootObjectId = root->id();
    directory.rootObjectKind = PhSceneObjectKind::Node;
  } else if (dynamic_cast<const PhGraphScene *>(&scene)) {
    directory.rootObjectKind = PhSceneObjectKind::GraphNode;
  }

  std::vector<PhObject *> objects = scene.collectObjects();
  std::erase(objects, nullptr);
  directory.objects.reserve(objects.size());
  std::vector<std::unique_ptr<Known>> &before = known;
  std::vector<std::unique_ptr<Known>> now;
  now.reserve(objects.size());
  // Where each was, once one is not where it was.
  std::unordered_map<uint64_t, size_t> places;
  const auto knownWas = [&](uint64_t serial) -> std::unique_ptr<Known> * {
    const size_t at = now.size();
    if (at < before.size() && before[at] && before[at]->serial == serial)
      return &before[at];
    if (places.empty())
      for (size_t i = 0; i < before.size(); ++i)
        if (before[i])
          places.emplace(before[i]->serial, i);
    const auto found = places.find(serial);
    return found == places.end() || !before[found->second]
               ? nullptr
               : &before[found->second];
  };
  // Each where it was, so that what finds them still does.
  bool isSameShape = true;
  PhTreeSpans under;
  std::vector<std::pair<const PhSceneNode *, uint32_t>> above;
  for (PhObject *object : objects) {
    const auto at = static_cast<uint32_t>(now.size());
    std::unique_ptr<Known> *own = knownWas(object->serial());
    const bool isInPlace = own && (*own)->isInPlace(describer);
    const bool isSame = isInPlace && (*own)->hasSameValues();
    if (isSame || (isInPlace && changesWait)) {
      if (!isSame)
        putDue(**own);
      directory.objects.push_back((*own)->entry);
      now.push_back(std::move(*own));
      now.back()->at = at;
    } else {
      auto entry = describer.describe(*object);

      directory.objects.push_back(entry);
      now.push_back(learn(*object, std::move(entry), at, describer));
    }
    if (const auto *node = dynamic_cast<const PhSceneNode *>(object)) {
      while (!above.empty() && above.back().first != node->parentNode())
        above.pop_back();
      under.above.push_back(above.empty() ? PhTreeSpans::kNone
                                          : above.back().second);
      above.emplace_back(node, at);
    } else {
      under.above.push_back(above.empty() ? PhTreeSpans::kNone
                                          : above.back().second);
    }
    const auto &entries = last.objects;
    isSameShape =
        isSameShape && at < entries.size() &&
        (&entries[at] == &directory.objects[at] ||
         (entries[at].id == directory.objects[at].id &&
          entries[at].parentId == directory.objects[at].parentId &&
          entries[at].siblingIndex == directory.objects[at].siblingIndex));
  }
  under.close(0);
  if (isSameShape && last._index &&
      directory.objects.size() == last.objects.size())
    directory._index = last._index;
  else
    directory.index();
  before = std::move(now);
  spans = std::move(under);
  last = std::move(directory);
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
      .property(
          "editableProperties",
          [](const PhSceneObjectDirectoryEntry &entry) {
            return std::vector<std::string>(entry.editableProperties);
          },
          [](PhSceneObjectDirectoryEntry &entry,
             const std::vector<std::string> &names) {
            entry.editableProperties =
                std::make_shared<const PhSceneObjectNames>(
                    PhSceneObjectNames{.values = {}, .editable = names});
          })
      .property("decidedProperties",
                &PhSceneObjectDirectoryEntry::decidedProperties)
      .property(
          "properties",
          [](const PhSceneObjectDirectoryEntry &entry) {
            return entry.propertyValues.map();
          },
          [](PhSceneObjectDirectoryEntry &entry,
             const PhSceneObjectValues::Map &values) {
            entry.propertyValues = PhSceneObjectValues(values);
          })
      .property("unsupportedFeature",
                &PhSceneObjectDirectoryEntry::unsupportedFeature)
      .property(
          "unsupportedProperties",
          [](const PhSceneObjectDirectoryEntry &entry) {
            return entry.unsupportedProperties.map();
          },
          [](PhSceneObjectDirectoryEntry &entry,
             const PhSceneObjectTexts::Map &texts) {
            entry.unsupportedProperties = PhSceneObjectTexts(texts);
          })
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
