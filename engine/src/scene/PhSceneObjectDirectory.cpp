#include "PhSceneObjectDirectory.hpp"
#include "PhEngine.hpp"
#include "PhPhysicsServer.hpp"
#include "PhPhysicsWorldComponent3d.hpp"

#include "PhComponent3d.hpp"
#include "PhContainerInfo.hpp"
#include "PhGraphInterfaceNode.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhGroupNode.hpp"
#include "PhLayer.hpp"
#include "PhLayerComponent.hpp"
#include "PhNode3d.hpp"
#include "PhObject.hpp"
#include "PhPropertyInfo.hpp"
#include "PhReflection.hpp"
#include "PhResource.hpp"
#include "PhScene.hpp"
#include "PhScene3d.hpp"
#include "PhSceneComposite.hpp"
#include "PhScriptHost.hpp"
#include "PhScriptSource.hpp"
#include "PhSceneNode.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <algorithm>
#include <optional>

namespace {
// The properties an object's row shows: its type's own, then -- for a node or
// a component -- those every node (PhSceneNode) or every component
// (PhNodeComponent) has, which its type inherits rather than declares. `fn`
// gets each with the object pointer its getter takes.
template <class Fn> void forEachRowProperty(const PhObject &object, Fn &&fn) {
  auto *type = object.getTypeInfo();
  if (!type)
    return;
  void *self = const_cast<PhObject *>(&object);
  for (size_t i = 0; i < type->getPropertyCount(); ++i)
    fn(*type->getPropertyAt(i), self);

  static PhTypeInfo *const shared[] = {PhTypeRegistry::getType<PhSceneNode>(),
                                       PhTypeRegistry::getType<PhNodeComponent>()};
  // The kinds in between (Node3d for a scripted node) and the shared base,
  // nearest first, each once.
  std::vector<PhTypeInfo *> bases;
  std::vector<PhTypeInfo *> pending{type};
  while (!pending.empty()) {
    PhTypeInfo *at = pending.back();
    pending.pop_back();
    for (const auto &base : at->getBaseClasses()) {
      PhTypeInfo *baseType = base.getType();
      if (!baseType || std::ranges::find(bases, baseType) != bases.end())
        continue;
      const bool sharedKind = std::ranges::any_of(shared, [&](PhTypeInfo *s) {
        return s && (baseType == s || baseType->isDerivedFrom(s));
      });
      if (!sharedKind)
        continue;
      bases.push_back(baseType);
      pending.push_back(baseType);
    }
  }
  for (PhTypeInfo *base : bases) {
    void *basePtr = type->castTo(self, base);
    if (!basePtr)
      continue;
    for (size_t i = 0; i < base->getPropertyCount(); ++i)
      fn(*base->getPropertyAt(i), basePtr);
  }
}

std::vector<std::string> editablePropertyNames(const PhObject &object) {
  std::vector<std::string> out;
  forEachRowProperty(object, [&](const PhPropertyInfo &property, void *) {
    const std::string name = property.getName();
    if (property.isReadOnly() || name == "id" || name == "runtimeId" ||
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
    const std::string name = property.getName();
    if (name.empty() || name == "id" || name == "runtimeId" || out.contains(name))
      return;
    PhVariant value = property.getValue(at);
    if (value.isValid())
      out.emplace(name, std::move(value));
  });
  return out;
}

// Choices for properties whose type declares an options_method (a backend list,
// a device list, ...). Evaluated while the object is reachable, since the panel
// only ever sees this snapshot.
std::unordered_map<std::string, std::string>
mirroredPropertyOptions(const PhObject &object) {
  std::unordered_map<std::string, std::string> out;
  auto *type = object.getTypeInfo();
  if (!type)
    return out;

  for (size_t i = 0; i < type->getPropertyCount(); ++i) {
    auto *property = type->getPropertyAt(i);
    if (!property->hasMetadata("options_method"))
      continue;
    const PhVariant method = property->getMetadata("options_method");
    if (!method.isValid())
      continue;
    PhVariant options =
        type->invoke(method.toString(), const_cast<PhObject *>(&object));
    if (options.isString())
      out.emplace(property->getName(), options.toString());
  }
  return out;
}

// Resolve capabilities the same way simulation resolves the owning world, so
// the panel and provider agree about the backend applying to this component.
std::optional<PhPhysicsCapabilities>
physicsCapabilitiesFor(const PhObject &object) {
  const auto *component = dynamic_cast<const PhComponent3d *>(&object);
  const PhNode3d *node = component ? component->getNode() : nullptr;
  if (!node)
    return std::nullopt;
  auto *scene = dynamic_cast<PhScene3d *>(node->getScene());
  if (!scene)
    return std::nullopt;

  const PhPhysicsWorldComponent3d *world = nullptr;
  for (const PhNode3d *n = node; n && !world; n = n->getParent())
    for (auto *candidate : n->getComponents<PhPhysicsWorldComponent3d>())
      if (candidate && candidate->isEnabled()) {
        world = candidate;
        break;
      }
  if (!world) {
    const auto worlds = scene->getPhysicsWorlds();
    if (worlds.empty())
      return std::nullopt;
    world = worlds.front();
  }

  auto *server = PhEngine::getInstance().getSubsystem<PhPhysicsServer>();
  if (!server)
    return std::nullopt;
  const std::string requested = world->getProviderName();
  PhPhysicsProvider *provider = requested.empty()
                                    ? server->getDefaultProvider()
                                    : server->getProvider(requested);
  if (!provider)
    return std::nullopt;
  return provider->capabilities();
}

std::string unsupportedPhysicsFeature(const PhObject &object) {
  auto *type = object.getTypeInfo();
  if (!type)
    return {};
  const PhVariant required = type->getMetadata("requiresFeature");
  if (!required.isValid())
    return {};
  PhPhysicsFeature feature{};
  if (!phPhysicsFeatureFromName(required.toString(), feature))
    return {};
  const auto capabilities = physicsCapabilitiesFor(object);
  return !capabilities || capabilities->supports(feature)
             ? std::string()
             : std::string(phPhysicsFeatureName(feature));
}

std::unordered_map<std::string, std::string>
unsupportedPhysicsProperties(const PhObject &object) {
  std::unordered_map<std::string, std::string> out;
  auto *type = object.getTypeInfo();
  const auto capabilities = physicsCapabilitiesFor(object);
  if (!type || !capabilities)
    return out;
  for (size_t i = 0; i < type->getPropertyCount(); ++i) {
    auto *property = type->getPropertyAt(i);
    const PhVariant required = property->getMetadata("requiresFeature");
    if (!required.isValid())
      continue;
    PhPhysicsFeature feature{};
    if (!phPhysicsFeatureFromName(required.toString(), feature) ||
        capabilities->supports(feature))
      continue;
    out[property->getName()] = phPhysicsFeatureName(feature);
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
  ref.resourceId = resource->getId();
  ref.resourceName =
      resource->getName().empty() ? resource->getId() : resource->getName();
  ref.elementIndex = elementIndex;
  out.push_back(std::move(ref));
}

std::vector<PhSceneResourceReference>
resourceReferences(const PhObject &object) {
  std::vector<PhSceneResourceReference> out;
  auto *type = object.getTypeInfo();
  if (!type)
    return out;

  for (size_t i = 0; i < type->getPropertyCount(); ++i) {
    auto *property = type->getPropertyAt(i);
    const std::string name = property->getName();
    PhVariant value = property->getValue(const_cast<PhObject *>(&object));

    if (property->hasMetadata("refType")) {
      appendResourceReference(out, name,
                              property->getMetadata("refType").toString(),
                              value.getObjectRef());
      continue;
    }

    if (!property->hasMetadata("refElement"))
      continue;

    void *containerPtr =
        value.isRawRef() ? value.getRawPtr() : value.getObjectRef().get();
    if (!containerPtr)
      continue;
    auto *containerType = PhTypeRegistry::getType(&value.getTypeInfo());
    auto *containerInfo = containerType && containerType->isContainer()
                              ? containerType->getContainerInfo()
                              : nullptr;
    if (!containerInfo)
      continue;

    const std::string refTypeName =
        property->getMetadata("refElement").toString();
    const size_t count = containerInfo->getSize(containerPtr);
    for (size_t index = 0; index < count; ++index) {
      appendResourceReference(
          out, name, refTypeName,
          containerInfo->getAt(containerPtr, index).getObjectRef(),
          static_cast<int>(index));
    }
  }
  return out;
}

template <typename Node> int siblingIndexOf(const Node *node) {
  if (!node || !node->getParent())
    return -1;
  auto children = node->getParent()->getChildren();
  const auto it = std::find(children.begin(), children.end(), node);
  return it == children.end() ? -1 : static_cast<int>(it - children.begin());
}

const PhNode3d *ownerOf(const PhComponent3d *component) {
  return component->getNode();
}
const PhLayer *ownerOf(const PhLayerComponent *component) {
  return component->getLayer();
}

template <typename Component> int componentIndexOf(const Component *component) {
  if (!component || !ownerOf(component))
    return -1;
  auto components = ownerOf(component)->getAllComponents();
  const auto it = std::find(components.begin(), components.end(), component);
  return it == components.end() ? -1
                                : static_cast<int>(it - components.begin());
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

PhSceneObjectDirectoryEntry describeSceneObject(const PhObject &object) {
  PhSceneObjectDirectoryEntry entry;
  entry.id = object.getId();

  auto *type = object.getTypeInfo();
  entry.typeName = type ? type->getName() : "Object";
  entry.name = object.getName().empty() ? entry.typeName : object.getName();
  entry.objectKind = PhSceneObjectKind::Object;
  entry.editableProperties = editablePropertyNames(object);
  entry.propertyValues = mirroredPropertyValues(object);
  entry.propertyOptions = mirroredPropertyOptions(object);
  // Through scriptHost(), not a cast: a host is something an object *has*, and
  // has been since any object could be scripted. The cast this used to do never
  // matched, so nothing broken ever said so here.
  if (const PhScriptHost *host = object.scriptHost()) {
    entry.error = host->scriptDiagnostic();
    if (host->scriptMissing() && entry.error.empty())
      entry.error = "The script is missing";
    if (!host->scriptSource().empty()) {
      entry.scriptClass = host->scriptClassName().empty()
                              ? host->scriptClass()
                              : host->scriptClassName();
      entry.scriptEmbedded = host->scriptMode() == PhScriptSourceMode::Embedded;
      entry.scriptMissing = host->scriptMissing();
    }
  }
  entry.unsupportedFeature = unsupportedPhysicsFeature(object);
  entry.unsupportedProperties = unsupportedPhysicsProperties(object);
  entry.resourceReferences = resourceReferences(object);
  if (auto *so = dynamic_cast<const PhSceneObject *>(&object)) {
    entry.locked = so->isLocked();
    entry.lockedInHierarchy = so->isLockedInHierarchy();
  }
  if (auto *node = dynamic_cast<const PhNode3d *>(&object)) {
    entry.objectKind = PhSceneObjectKind::Node3d;
    entry.transformLocked = node->isTransformLocked();
    if (auto *parent = node->getParent())
      entry.parentId = parent->getId();
    entry.active = node->isActive();
    entry.tag = node->getTag();
    entry.siblingIndex = siblingIndexOf(node);
    entry.hiddenInHierarchy = node->hasFlag(PhNodeFlag::HiddenInHierarchy);
  } else if (auto *node = dynamic_cast<const PhLayer *>(&object)) {
    entry.objectKind = PhSceneObjectKind::Layer;
    entry.transformLocked = node->isTransformLocked();
    if (auto *parent = node->getParent())
      entry.parentId = parent->getId();
    entry.active = node->isActive();
    entry.tag = node->getTag();
    entry.siblingIndex = siblingIndexOf(node);
    entry.hiddenInHierarchy = node->hasFlag(PhNodeFlag::HiddenInHierarchy);
  } else if (auto *component = dynamic_cast<const PhComponent3d *>(&object)) {
    entry.objectKind = PhSceneObjectKind::Component3d;
    if (auto *node = component->getNode())
      entry.parentId = node->getId();
    entry.active = component->isEnabled();
    entry.siblingIndex = componentIndexOf(component);
    entry.hiddenInHierarchy = component->hasFlag(PhComponentFlag::EditorOnly);
  } else if (auto *component =
                 dynamic_cast<const PhLayerComponent *>(&object)) {
    entry.objectKind = PhSceneObjectKind::LayerComponent;
    if (auto *node = component->getLayer())
      entry.parentId = node->getId();
    entry.active = component->isEnabled();
    entry.siblingIndex = componentIndexOf(component);
    entry.hiddenInHierarchy = component->hasFlag(PhComponentFlag::EditorOnly);
  } else if (auto *node = dynamic_cast<const PhGraphNode *>(&object)) {
    entry.objectKind = PhSceneObjectKind::GraphNode;
    // Groups nest their sub-graph: report the owning group so the outliner
    // shows parent/child. Interface anchors are structural, hidden here.
    if (auto *parent = node->getParent())
      entry.parentId = parent->getId();
    entry.hiddenInHierarchy =
        dynamic_cast<const PhGraphInterfaceNode *>(&object) != nullptr;
    for (const PhGraphPort *port : node->getAllPorts())
      entry.ports.push_back({.id = port->getId(),
                             .name = port->getName(),
                             .direction = port->direction(),
                             .kind = port->kind(),
                             .dataType = port->dataType(),
                             .drivesProperty = port->drivesProperty()});
  }
  return entry;
}

PhSceneObjectDirectory buildSceneObjectDirectory(const PhScene &scene) {
  PhSceneObjectDirectory directory;
  if (auto *scene3d = dynamic_cast<const PhScene3d *>(&scene);
      scene3d && scene3d->getRootNode()) {
    directory.rootObjectId = scene3d->getRootNode()->getId();
    directory.rootObjectKind = PhSceneObjectKind::Node3d;
  } else if (auto *sceneComposite =
                 dynamic_cast<const PhSceneComposite *>(&scene);
             sceneComposite && sceneComposite->getRootLayer()) {
    directory.rootObjectId = sceneComposite->getRootLayer()->getId();
    directory.rootObjectKind = PhSceneObjectKind::Layer;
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
      .property("locked", &PhSceneObjectDirectoryEntry::locked)
      .property("transformLocked",
                &PhSceneObjectDirectoryEntry::transformLocked)
      .property("error", &PhSceneObjectDirectoryEntry::error)
      .property("scriptClass", &PhSceneObjectDirectoryEntry::scriptClass)
      .property("editableProperties",
                &PhSceneObjectDirectoryEntry::editableProperties)
      .property("properties", &PhSceneObjectDirectoryEntry::propertyValues)
      .property("unsupportedFeature",
                &PhSceneObjectDirectoryEntry::unsupportedFeature)
      .property("unsupportedProperties",
                &PhSceneObjectDirectoryEntry::unsupportedProperties)
      .property("ports", &PhSceneObjectDirectoryEntry::ports);

  PhType<PhSceneObjectDirectory>("SceneObjectDirectory")
      .module("Scene")
      .constructor<>()
      .property("rootId", &PhSceneObjectDirectory::rootObjectId)
      .property("objects", &PhSceneObjectDirectory::objects);
}
