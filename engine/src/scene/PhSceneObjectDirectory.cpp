#include "scene/PhSceneObjectDirectory.hpp"

#include "PhEngine.hpp"
#include "animation/PhPreviewValues.hpp"
#include "core/PhObject.hpp"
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
#include <optional>

namespace {
// The properties an object's row shows: its type's own, then -- for a node or
// a component -- those every node (PhSceneNode) or every component
// (PhComponent) has, which its type inherits rather than declares. `fn`
// gets each with the object pointer its getter takes.
template <class Fn> void forEachRowProperty(const PhObject &object, Fn &&fn) {
  auto *type = object.typeInfo();
  if (!type)
    return;
  void *self = const_cast<PhObject *>(&object);
  for (size_t i = 0; i < type->propertyCount(); ++i)
    fn(*type->getPropertyAt(i), self);

  static PhTypeInfo *const shared[] = {PhTypeRegistry::getType<PhSceneNode>(),
                                       PhTypeRegistry::getType<PhComponent>()};
  // The kinds in between (Node3d for a scripted node) and the shared base.
  for (PhTypeInfo *base : type->lineage()) {
    if (base == type ||
        std::ranges::none_of(shared, [base](const PhTypeInfo *kind) {
          return base->isDerivedFrom(kind);
        }))
      continue;
    void *basePtr = type->castTo(self, base);
    for (size_t i = 0; i < base->propertyCount(); ++i)
      fn(*base->getPropertyAt(i), basePtr);
  }
}

std::vector<std::string> editablePropertyNames(const PhObject &object) {
  std::vector<std::string> out;
  forEachRowProperty(object, [&](const PhPropertyInfo &property, void *) {
    const std::string name = property.name();
    if (property.isReadOnly() || name == "id" ||
        std::ranges::find(out, name) != out.end())
      return;
    out.push_back(name);
  });
  return out;
}

std::unordered_map<std::string, PhVariant>
mirroredPropertyValues(const PhObject &object) {
  std::unordered_map<std::string, PhVariant> out;
  forEachRowProperty(object, [&](const PhPropertyInfo &property, void *at) {
    const std::string name = property.name();
    if (name.empty() || name == "id" || out.contains(name))
      return;
    PhVariant value = property.getValue(at);
    if (value.isValid())
      out.emplace(name, std::move(value));
  });
  return out;
}

// Choices for properties whose type declares a PhMeta::OptionsMethod (a backend
// list, a device list, ...). Evaluated while the object is reachable, since the
// panel only ever sees this snapshot.
std::unordered_map<std::string, std::string>
mirroredPropertyOptions(const PhObject &object) {
  std::unordered_map<std::string, std::string> out;
  auto *type = object.typeInfo();
  if (!type)
    return out;

  for (size_t i = 0; i < type->propertyCount(); ++i) {
    auto *property = type->getPropertyAt(i);
    const std::string method = property->meta(PhMeta::OptionsMethod);
    if (method.empty())
      continue;
    PhVariant options = type->invoke(method, const_cast<PhObject *>(&object));
    if (options.isString())
      out.emplace(property->name(), options.toString());
  }
  return out;
}

// Resolve capabilities the same way simulation resolves the owning world, so
// the panel and provider agree about the backend applying to this component.
std::optional<PhPhysicsCapabilities>
physicsCapabilitiesFor(const PhObject &object) {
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
    const auto worlds = scene->physicsWorlds();
    if (worlds.empty())
      return std::nullopt;
    world = worlds.front();
  }

  const auto provider = phPhysicsProvider(world->providerName());
  if (!provider)
    return std::nullopt;
  return provider->capabilities();
}

std::string unsupportedPhysicsFeature(const PhObject &object) {
  auto *type = object.typeInfo();
  if (!type)
    return {};
  PhPhysicsFeature feature{};
  if (!phPhysicsFeatureFromName(type->meta(PhMeta::RequiresFeature), feature))
    return {};
  const auto capabilities = physicsCapabilitiesFor(object);
  return !capabilities || capabilities->supports(feature)
             ? std::string()
             : std::string(phPhysicsFeatureName(feature));
}

std::unordered_map<std::string, std::string>
unsupportedPhysicsProperties(const PhObject &object) {
  std::unordered_map<std::string, std::string> out;
  auto *type = object.typeInfo();
  const auto capabilities = physicsCapabilitiesFor(object);
  if (!type || !capabilities)
    return out;
  for (size_t i = 0; i < type->propertyCount(); ++i) {
    auto *property = type->getPropertyAt(i);
    PhPhysicsFeature feature{};
    if (!phPhysicsFeatureFromName(property->meta(PhMeta::RequiresFeature),
                                  feature) ||
        capabilities->supports(feature))
      continue;
    out[property->name()] = phPhysicsFeatureName(feature);
  }
  return out;
}

void appendResourceReference(std::vector<PhSceneResourceReference> &out,
                             const std::string &propertyName,
                             const std::string &refTypeName,
                             const std::shared_ptr<void> &ptr,
                             int elementIndex = -1) {
  if (!ptr)
    return;
  auto *resource = static_cast<PhResource *>(ptr.get());
  if (!resource)
    return;
  PhSceneResourceReference ref;
  ref.propertyName = propertyName;
  ref.refTypeName = refTypeName;
  ref.resourceId = resource->id();
  ref.resourceName =
      resource->name().empty() ? resource->id() : resource->name();
  ref.elementIndex = elementIndex;
  out.push_back(std::move(ref));
}

std::vector<PhSceneResourceReference>
resourceReferences(const PhObject &object) {
  std::vector<PhSceneResourceReference> out;
  std::vector<std::string> seen;
  forEachRowProperty(object, [&](const PhPropertyInfo &property, void *at) {
    const PhTypeInfo *referred = property.refType();
    const PhTypeInfo *element = property.elementRefType();
    const std::string name = property.name();
    if ((!referred && !element) || std::ranges::find(seen, name) != seen.end())
      return;
    seen.push_back(name);
    PhVariant value = property.getValue(at);

    if (referred) {
      appendResourceReference(out, name, referred->name(), value.objectRef());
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
    for (size_t index = 0; index < count; ++index) {
      appendResourceReference(
          out, name, element->name(),
          containerInfo->getAt(containerPtr, index).objectRef(),
          static_cast<int>(index));
    }
  });
  return out;
}

int siblingIndexOf(const PhSceneNode *node) {
  const PhSceneNode *parent = node ? node->parentNode() : nullptr;
  if (!parent)
    return -1;
  auto children = parent->childNodes();
  const auto it = std::find(children.begin(), children.end(), node);
  return it == children.end() ? -1 : static_cast<int>(it - children.begin());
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

} // namespace

const PhSceneObjectDirectoryEntry *
PhSceneObjectDirectory::findObject(std::string_view id) const {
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
  for (const auto &entry : objects) {
    if (entry.objectKind == objectKind && entry.parentId == parentId &&
        (includeHidden || !entry.hiddenInHierarchy))
      entries.push_back(&entry);
  }
  std::stable_sort(entries.begin(), entries.end(),
                   [](const PhSceneObjectDirectoryEntry *a,
                      const PhSceneObjectDirectoryEntry *b) {
                     if (a->siblingIndex < 0 || b->siblingIndex < 0)
                       return a->siblingIndex >= 0 && b->siblingIndex < 0;
                     return a->siblingIndex < b->siblingIndex;
                   });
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

PhSceneObjectDirectoryEntry describeSceneObject(const PhObject &object) {
  PhSceneObjectDirectoryEntry entry;
  entry.id = object.id();

  auto *type = object.typeInfo();
  entry.typeName = type ? type->name() : "Object";
  entry.name = object.name().empty() ? entry.typeName : object.name();
  entry.objectKind = PhSceneObjectKind::Object;
  entry.editableProperties = editablePropertyNames(object);
  entry.propertyValues = mirroredPropertyValues(object);
  entry.propertyOptions = mirroredPropertyOptions(object);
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
  entry.unsupportedFeature = unsupportedPhysicsFeature(object);
  entry.unsupportedProperties = unsupportedPhysicsProperties(object);
  entry.resourceReferences = resourceReferences(object);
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
    // What is on a part of a model that is not shown is shown under the model.
    if (auto *parent = node->parentNode())
      entry.parentId = (phIsListed(*node) ? phPickedAs(parent) : parent)->id();
    entry.ofModel = node->hasFlag(PhNodeFlag::OfModel);
    entry.active = ownSwitch(object, "active", node->isActive());
    entry.tag = node->tag();
    entry.siblingIndex = siblingIndexOf(node);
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

PhSceneObjectDirectory buildSceneObjectDirectory(const PhScene &scene) {
  PhSceneObjectDirectory directory;
  if (const PhSceneNode *root = scene.rootSceneNode()) {
    directory.rootObjectId = root->id();
    directory.rootObjectKind = PhSceneObjectKind::Node;
  } else if (dynamic_cast<const PhGraphScene *>(&scene)) {
    directory.rootObjectKind = PhSceneObjectKind::GraphNode;
  }

  for (auto *object : scene.collectObjects()) {
    if (!object)
      continue;
    directory.objects.push_back(describeSceneObject(*object));
  }
  return directory;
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
      .property("objects", &PhSceneObjectDirectory::objects);
}
