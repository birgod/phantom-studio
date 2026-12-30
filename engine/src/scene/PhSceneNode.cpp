#include "scene/PhSceneNode.hpp"

#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhAbsentComponent.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhObjectPreset.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhTreeChanges.hpp"

#include <algorithm>
#include <unordered_map>

struct PhSceneNode::Impl {
  PhScene *scene = nullptr;
  PhSceneNode *parent = nullptr;
  std::vector<std::unique_ptr<PhSceneNode>> children;

  std::vector<std::shared_ptr<PhComponent>> components;
  std::unordered_map<PhComponent *,
                     PhSignal<PhPropertyChangeEvent>::ConnectionId>
      componentPropertyChangeConnections;
  // Saved components no loaded plugin can make, by where they sat.
  std::vector<PhAbsentComponent> absent;

  bool active = true;
  bool transformLocked = false;
  // What the components were last told (refreshActivity). They start out
  // assuming they are active.
  bool activeInHierarchy = true;
  std::string tag;
  uint32_t flags = 0;

  // `node`, this one or one under it, came, or what is on it did; or it left.
  // ⚠️ Said before anybody is told of it: they may look for what is in the
  // scene.
  void noteTreeChange(PhSceneNode &node, bool isThere = true) const {
    if (scene)
      scene->treeChanges().add(node, isThere);
  }

  // Whether a component here decides which children take part.
  bool choosesChildren() const {
    return std::ranges::any_of(
        components, [](const auto &c) { return c && c->choosesChildren(); });
  }
};

namespace {
bool componentTypeMatches(const PhComponent &component,
                          const std::string &typeName) {
  PhTypeInfo *targetType = PhTypeRegistry::findType(typeName);
  if (!targetType)
    return false;
  PhTypeInfo *componentType = component.typeInfo();
  return componentType && componentType->isDerivedFrom(targetType);
}

bool applyReflectedProperties(PhObject &object,
                              const std::map<std::string, PhVariant> &values) {
  for (const auto &[name, value] : values) {
    try {
      if (!object.setProperty(name, value))
        return false;
    } catch (...) {
      return false;
    }
  }
  return true;
}
} // namespace

std::shared_ptr<PhComponent> phMakeNodeComponent(const std::string &typeName) {
  return phCreateComponentInstance<PhComponent>(typeName);
}

PhSceneNode::PhSceneNode() : _impl(std::make_unique<Impl>()) {}

PhSceneNode::~PhSceneNode() {
  // Destroyed while still a child, by something other than the parent that
  // owns it: let go of the ownership without destroying it again.
  if (auto *parent = _impl->parent) {
    auto &siblings = parent->_impl->children;
    if (auto it = std::ranges::find(siblings, this,
                                    &std::unique_ptr<PhSceneNode>::get);
        it != siblings.end()) {
      (void)it->release();
      siblings.erase(it);
      parent->_impl->noteTreeChange(*this, false);
    }
    _impl->parent = nullptr;
    // The siblings moved up one: whichever of them a switcher shows by
    // position may have changed.
    if (parent->_impl->choosesChildren())
      parent->refreshChildren();
  }
  // The children go with this node. Cut each one's way back first, so none
  // looks for itself among siblings that are being destroyed.
  for (const auto &child : _impl->children)
    child->_impl->parent = nullptr;
  _impl->children.clear();
  // Cut the components loose before letting them go: a component destroyed
  // while it still names its node takes itself off that node.
  for (auto &c : _impl->components) {
    if (!c)
      continue;
    if (auto it = _impl->componentPropertyChangeConnections.find(c.get());
        it != _impl->componentPropertyChangeConnections.end())
      c->propertyChanged().disconnect(it->second);
    c->setOwnerNode(nullptr);
  }
  _impl->components.clear();
  _impl->componentPropertyChangeConnections.clear();
}

// --- Tree -------------------------------------------------------------------

void PhSceneNode::releaseLifecycleFor(PhSceneNode &child,
                                      const PhSceneNode *parent) {
  const bool sceneChanges = parent && child.scene() != parent->scene();
  if (child.isStarted() && (sceneChanges || !parent || !parent->isStarted()))
    child.stopNode();
  if (child.isLoaded() && (sceneChanges || !parent || !parent->isLoaded()))
    child.unloadNode();
}

void PhSceneNode::refreshChildren() {
  for (const auto &child : _impl->children)
    child->refreshActivity();
}

PhSceneNode *PhSceneNode::parentNode() const { return _impl->parent; }

PhSceneNode *PhSceneNode::insertChildNode(std::unique_ptr<PhSceneNode> child,
                                          size_t index) {
  if (!child)
    return nullptr;
  if (!acceptsChild(*child)) {
    PH_LOG_WARN("'{}' takes no {} as a child", name(), child->typeName());
    return nullptr;
  }
  PhSceneNode *raw = child.get();
  adoptChildNode(std::move(child), index);
  return raw->parentNode() == this ? raw : nullptr;
}

void PhSceneNode::adoptChildNode(std::unique_ptr<PhSceneNode> child,
                                 size_t index) {
  if (!child)
    return;
  PhSceneNode *raw = child.get();
  for (const PhSceneNode *above = this; above; above = above->_impl->parent)
    if (above == raw) {
      PH_LOG_ERROR("Node '{}' cannot be put under its own descendant '{}'",
                   raw->name(), name());
      // Destroying it would destroy this node too.
      (void)child.release();
      return;
    }
  releaseLifecycleFor(*raw, this);
  index = indexFor(*raw, index);
  _impl->children.insert(_impl->children.begin() +
                             static_cast<std::ptrdiff_t>(index),
                         std::move(child));
  raw->_impl->parent = this;
  _impl->noteTreeChange(*raw);
  raw->onParentChanged();
  raw->setScene(scene());
  syncDriven(*raw);
  if (_impl->choosesChildren())
    refreshChildren();
  else
    raw->refreshActivity();

  raw->notifyPropertyChanged("parent");
  notifyPropertyChanged("children");
}

size_t PhSceneNode::indexFor(const PhSceneNode &child, size_t index) const {
  const auto &children = _impl->children;
  index = std::min(index, children.size());
  if (!child.hasFlag(PhNodeFlag::OfModel))
    while (index < children.size() &&
           children[index]->hasFlag(PhNodeFlag::OfModel))
      ++index;
  return index;
}

void PhSceneNode::moveNodeTo(PhSceneNode &parent, size_t index) {
  PhSceneNode *oldParent = _impl->parent;
  if (!oldParent)
    return;
  for (const PhSceneNode *above = &parent; above; above = above->_impl->parent)
    if (above == this)
      return;

  releaseLifecycleFor(*this, &parent);
  auto &siblings = oldParent->_impl->children;
  auto it =
      std::ranges::find(siblings, this, &std::unique_ptr<PhSceneNode>::get);
  if (oldParent == &parent &&
      static_cast<size_t>(it - siblings.begin()) < index)
    --index;
  std::unique_ptr<PhSceneNode> self = std::move(*it);
  siblings.erase(it);

  auto &children = parent._impl->children;
  index = parent.indexFor(*self, index);
  children.insert(children.begin() + static_cast<std::ptrdiff_t>(index),
                  std::move(self));
  _impl->parent = &parent;
  oldParent->_impl->noteTreeChange(*this, false);
  parent._impl->noteTreeChange(*this);
  onParentChanged();
  setScene(parent.scene());
  parent.syncDriven(*this);
  if (oldParent != &parent && oldParent->_impl->choosesChildren())
    oldParent->refreshChildren();
  if (parent._impl->choosesChildren())
    parent.refreshChildren();
  else
    refreshActivity();

  notifyPropertyChanged("parent");
  if (oldParent != &parent)
    oldParent->notifyPropertyChanged("children");
  parent.notifyPropertyChanged("children");
}

std::unique_ptr<PhSceneNode> PhSceneNode::takeChildNode(PhSceneNode *child) {
  if (!child || child->_impl->parent != this)
    return nullptr;
  releaseLifecycleFor(*child, nullptr);
  auto it = std::ranges::find(_impl->children, child,
                              &std::unique_ptr<PhSceneNode>::get);
  std::unique_ptr<PhSceneNode> taken = std::move(*it);
  _impl->children.erase(it);
  _impl->noteTreeChange(*child, false);
  child->_impl->parent = nullptr;
  child->onParentChanged();
  child->setScene(nullptr);
  if (_impl->choosesChildren())
    refreshChildren();
  child->refreshActivity();

  child->notifyPropertyChanged("parent");
  notifyPropertyChanged("children");
  return taken;
}

PhSceneNode *PhSceneNode::childNode(size_t index) const {
  return index < _impl->children.size() ? _impl->children[index].get()
                                        : nullptr;
}

size_t PhSceneNode::childCount() const { return _impl->children.size(); }

std::vector<PhSceneNode *> PhSceneNode::childNodes() const {
  std::vector<PhSceneNode *> children;
  children.reserve(_impl->children.size());
  for (const auto &child : _impl->children)
    children.push_back(child.get());
  return children;
}

PhSceneNode *PhSceneNode::findChildNode(const std::string &name,
                                        bool recursive) const {
  for (const auto &child : _impl->children)
    if (child && child->name() == name)
      return child.get();
  if (recursive)
    for (const auto &child : _impl->children)
      if (auto *found = child->findChildNode(name, true))
        return found;
  return nullptr;
}

PhSceneNode *PhSceneNode::findNodeByPath(const std::string &fullPath) const {
  std::string_view path = fullPath;
  const PhSceneNode *node = this;
  while (!path.empty() && node) {
    const size_t slash = path.find('/');
    const std::string_view name = path.substr(0, slash);
    path = slash == std::string_view::npos ? std::string_view{}
                                           : path.substr(slash + 1);
    const PhSceneNode *next = nullptr;
    for (const auto &child : node->_impl->children)
      if (child->name() == name) {
        next = child.get();
        break;
      }
    node = next;
  }
  return const_cast<PhSceneNode *>(node);
}

void PhSceneNode::invalidateTreeRefs() {
  invalidateRefs();
  for (const auto &component : _impl->components)
    component->invalidateRefs();
  for (const auto &child : _impl->children)
    child->invalidateTreeRefs();
}

// --- Components -------------------------------------------------------------

std::string PhSceneNode::componentConflict(const std::string &typeName) const {
  std::vector<const PhTypeInfo *> present;
  for (const auto &c : _impl->components)
    if (c)
      present.push_back(c->typeInfo());
  return phComponentConflict(PhTypeRegistry::findType(typeName), present);
}

std::string PhSceneNode::componentConflict(const PhComponent &component) const {
  std::vector<const PhTypeInfo *> present;
  for (const auto &c : _impl->components)
    if (c)
      present.push_back(c->typeInfo());
  return phComponentConflict(component.typeInfo(), present);
}

void PhSceneNode::insertNodeComponent(std::shared_ptr<PhComponent> component,
                                      size_t index) {
  if (!component)
    return;
  if (!acceptsComponent(*component)) {
    PH_LOG_WARN("'{}' takes no {}", name(), component->typeName());
    return;
  }
  if (const std::string conflict = componentConflict(*component);
      !conflict.empty()) {
    PH_LOG_WARN("'{}' already has {}; not adding {}", name(), conflict,
                component->typeName());
    return;
  }
  // One node's at a time: the one that had it lets go of it, or it would take
  // it along when it goes.
  if (auto *before = component->ownerNode())
    before->removeComponent(component.get());
  component->setOwnerNode(this);
  index = std::min(index, _impl->components.size());
  _impl->components.insert(_impl->components.begin() +
                               static_cast<std::ptrdiff_t>(index),
                           component);
  _impl->noteTreeChange(*this);
  _impl->componentPropertyChangeConnections[component.get()] =
      component->propertyChanged().connect(
          [this](const PhPropertyChangeEvent &event) {
            notifyPropertyChanged(std::string("component.") +
                                  event.propertyPath);
          });
  onComponentAdded(*component);
  syncDriven(*component);
  component->noteActivity(_impl->activeInHierarchy);
  if (component->choosesChildren())
    refreshChildren();
  notifyPropertyChanged("components");
}

PhComponent *PhSceneNode::createNodeComponent(const std::string &typeName) {
  // One of a plugin running that the project does not use: what a scene has of
  // it loads, and none is made.
  if (const PhTypeInfo *type = PhTypeRegistry::findType(typeName);
      type && !PhTypeRegistry::isOffered(type)) {
    PH_LOG_WARN("{} is {}'s, which this project does not use -- turn it on "
                "in Settings > Plugins",
                typeName, type->owner());
    return nullptr;
  }
  auto component = makeComponent(typeName);
  if (!component)
    return nullptr;
  auto *raw = component.get();
  insertNodeComponent(std::move(component), SIZE_MAX);
  if (raw->ownerNode() != this)
    return nullptr;
  createCompanions(*raw);
  return raw;
}

std::vector<std::shared_ptr<PhComponent>>
PhSceneNode::createCompanions(const PhComponent &component) {
  const auto before = _impl->components;
  // Pull in companion components declared via
  // PhMeta::CompanionComponents, skipping any already
  // present. Recursion is bounded because companions we add are then present
  // for their own companions' existence check (breaks cycles).
  if (const PhTypeInfo *type = component.typeInfo()) {
    const std::string list = type->meta(PhMeta::CompanionComponents);
    size_t i = 0;
    while (i < list.size()) {
      size_t j = i;
      while (j < list.size() && list[j] != ',' && list[j] != ' ')
        ++j;
      const std::string name = list.substr(i, j - i);
      i = j + 1;
      if (name.empty())
        continue;
      auto *companionType = PhTypeRegistry::findType(name);
      if (!companionType)
        continue;
      const bool present = std::ranges::any_of(
          _impl->components, [companionType](const auto &c) {
            return c->typeInfo() == companionType;
          });
      if (!present)
        createNodeComponent(name);
    }
  }
  std::vector<std::shared_ptr<PhComponent>> made;
  for (const auto &each : _impl->components)
    if (std::ranges::find(before, each) == before.end())
      made.push_back(each);
  return made;
}

PhComponent *PhSceneNode::createNodeComponentWithProperties(
    const std::string &typeName,
    const std::map<std::string, PhVariant> &properties) {
  auto *component = createNodeComponent(typeName);
  if (!component)
    return nullptr;
  if (!applyReflectedProperties(*component, properties)) {
    removeComponent(component);
    return nullptr;
  }
  return component;
}

void PhSceneNode::removeComponent(PhComponent *component) {
  (void)detachNodeComponent(component);
}

std::shared_ptr<PhComponent>
PhSceneNode::detachNodeComponent(PhComponent *component) {
  if (!component)
    return nullptr;
  auto it = std::ranges::find(_impl->components, component,
                              &std::shared_ptr<PhComponent>::get);
  if (it == _impl->components.end())
    return nullptr;
  std::shared_ptr<PhComponent> found = *it;

  if (auto connection =
          _impl->componentPropertyChangeConnections.find(component);
      connection != _impl->componentPropertyChangeConnections.end()) {
    component->propertyChanged().disconnect(connection->second);
    _impl->componentPropertyChangeConnections.erase(connection);
  }
  if (component->isStarted())
    component->stopNode();
  if (component->isLoaded())
    component->unloadNode();
  _impl->components.erase(it);
  _impl->noteTreeChange(*this);
  const bool choseChildren = component->choosesChildren();
  component->setOwnerNode(nullptr);
  if (choseChildren)
    refreshChildren();
  notifyPropertyChanged("components");
  return found;
}

bool PhSceneNode::moveComponent(PhComponent *component, size_t index) {
  auto &components = _impl->components;
  auto it = std::ranges::find(components, component,
                              &std::shared_ptr<PhComponent>::get);
  if (it == components.end())
    return false;
  const auto from = static_cast<size_t>(it - components.begin());
  index = std::min(index, components.size() - 1);
  if (from == index)
    return true;
  auto keep = std::move(*it);
  components.erase(it);
  components.insert(components.begin() + static_cast<std::ptrdiff_t>(index),
                    std::move(keep));
  _impl->noteTreeChange(*this);
  notifyPropertyChanged("components");
  return true;
}

size_t PhSceneNode::getComponentIndex(const PhComponent *component) const {
  const auto &components = _impl->components;
  for (size_t i = 0; i < components.size(); ++i)
    if (components[i].get() == component)
      return i;
  return SIZE_MAX;
}

std::shared_ptr<PhComponent>
PhSceneNode::nodeComponentShared(size_t index) const {
  return index < _impl->components.size() ? _impl->components[index] : nullptr;
}

PhComponent *PhSceneNode::nodeComponentAt(size_t index) const {
  return index < _impl->components.size() ? _impl->components[index].get()
                                          : nullptr;
}

size_t PhSceneNode::componentCount() const { return _impl->components.size(); }

std::vector<PhComponent *> PhSceneNode::nodeComponents() const {
  std::vector<PhComponent *> result;
  result.reserve(_impl->components.size());
  for (const auto &c : _impl->components)
    result.push_back(c.get());
  return result;
}

PhComponent *PhSceneNode::findNodeComponent(const std::string &typeName) const {
  for (const auto &component : _impl->components)
    if (component && componentTypeMatches(*component, typeName))
      return component.get();
  return nullptr;
}

std::vector<PhComponent *>
PhSceneNode::findNodeComponents(const std::string &typeName) const {
  std::vector<PhComponent *> result;
  for (const auto &component : _impl->components)
    if (component && componentTypeMatches(*component, typeName))
      result.push_back(component.get());
  return result;
}

PhComponent *
PhSceneNode::findNodeComponentInChildren(const std::string &typeName) const {
  if (auto *component = findNodeComponent(typeName))
    return component;
  for (const auto &child : _impl->children)
    if (auto *component = child->findNodeComponentInChildren(typeName))
      return component;
  return nullptr;
}

PhComponent *
PhSceneNode::findNodeComponentInParent(const std::string &typeName) const {
  for (PhSceneNode *current = _impl->parent; current;
       current = current->_impl->parent)
    if (auto *component = current->findNodeComponent(typeName))
      return component;
  return nullptr;
}

const std::vector<PhAbsentComponent> &PhSceneNode::absentComponents() const {
  return _impl->absent;
}

void PhSceneNode::setAbsentComponents(std::vector<PhAbsentComponent> absent) {
  std::ranges::stable_sort(absent, {}, &PhAbsentComponent::index);
  _impl->absent = std::move(absent);
  noteChange();
}

void PhSceneNode::onStateChanged() {
  if (_impl->scene)
    _impl->scene->stateChanges().add(*this);
}

// Another than it was, for whoever keeps a list of some of them.
void PhSceneNode::onScriptGiven() { _impl->noteTreeChange(*this); }

// --- Lifecycle --------------------------------------------------------------

size_t PhSceneNode::drivenCount() const {
  return _impl->components.size() + _impl->children.size();
}

PhNode *PhSceneNode::drivenAt(size_t index) const {
  const size_t components = _impl->components.size();
  if (index < components)
    return _impl->components[index].get();
  index -= components;
  return index < _impl->children.size() ? _impl->children[index].get()
                                        : nullptr;
}

bool PhSceneNode::onEvent(const PhEvent &event) {
  if (!isEnabled() || !isActiveInHierarchy())
    return false;
  for (auto &c : _impl->components)
    if (c->isEnabled() && c->onEvent(event))
      return true;
  for (const auto &child : _impl->children)
    if (child->onEvent(event))
      return true;
  return false;
}

// --- Activity ---------------------------------------------------------------

void PhSceneNode::setActive(bool active) {
  if (_impl->active == active)
    return;
  _impl->active = active;
  refreshActivity();
  notifyPropertyChanged("active");
}

bool PhSceneNode::isActive() const { return _impl->active; }

bool PhSceneNode::isShown() const {
  if (!_impl->active)
    return false;
  if (auto *parent = _impl->parent)
    for (const auto &c : parent->_impl->components)
      if (c && c->choosesChildren() && c->isEnabled() && !c->showsChild(*this))
        return false;
  return true;
}

// One above it may have been switched off by what was updated before it, which
// it was told of.
bool PhSceneNode::isTakingPartHere() const {
  return _impl->activeInHierarchy && isShown();
}

bool PhSceneNode::isActiveInHierarchy() const {
  for (const PhSceneNode *node = this; node; node = node->_impl->parent)
    if (!node->isShown())
      return false;
  return true;
}

void PhSceneNode::refreshActivity() {
  const bool active = isActiveInHierarchy();
  if (active != _impl->activeInHierarchy) {
    _impl->activeInHierarchy = active;
    onStateChanged();
    for (auto &c : _impl->components)
      c->noteActivity(active);
    if (active)
      drivenRuns();
  }
  refreshChildren();
}

// --- Locks, tag, flags ------------------------------------------------------

bool PhSceneNode::isLockedInHierarchy() const {
  for (const PhSceneNode *node = this; node; node = node->_impl->parent)
    if (node->isLocked())
      return true;
  return false;
}

bool PhSceneNode::isTransformLocked() const { return _impl->transformLocked; }

void PhSceneNode::setTransformLocked(bool locked) {
  if (_impl->transformLocked == locked)
    return;
  _impl->transformLocked = locked;
  notifyPropertyChanged("transformLocked");
}

bool PhSceneNode::isTransformLockedInHierarchy() const {
  return isTransformLocked() || isLockedInHierarchy();
}

bool PhSceneNode::isPropertyLocked(std::string_view name) const {
  return PhNode::isPropertyLocked(name) ||
         (name == "name" && hasFlag(PhNodeFlag::OfModel)) ||
         (isTransformLocked() &&
          coversTransformProperty(name.substr(0, name.find('.'))));
}

void PhSceneNode::setTag(const std::string &tag) {
  if (_impl->tag == tag)
    return;
  _impl->tag = tag;
  notifyPropertyChanged("tag");
}

const std::string &PhSceneNode::tag() const { return _impl->tag; }

void PhSceneNode::setFlags(uint32_t flags) {
  if (_impl->flags == flags)
    return;
  _impl->flags = flags;
  onStateChanged();
  notifyPropertyChanged("flags");
}

uint32_t PhSceneNode::flags() const { return _impl->flags; }

void PhSceneNode::setFlag(PhNodeFlag flag, bool enabled) {
  const auto mask = static_cast<uint32_t>(flag);
  setFlags(enabled ? (_impl->flags | mask) : (_impl->flags & ~mask));
}

bool PhSceneNode::hasFlag(PhNodeFlag flag) const {
  return (_impl->flags & static_cast<uint32_t>(flag)) != 0;
}

PhScene *PhSceneNode::scene() const { return _impl->scene; }

void PhSceneNode::setScene(PhScene *scene) {
  // Kept when it leaves: taken out, it is still touched on the thread that
  // took it, until it joins another scene.
  if (scene) {
    setAffinity(scene);
    for (const auto &component : _impl->components)
      component->setAffinity(scene);
  }
  _impl->scene = scene;
  for (const auto &child : _impl->children)
    child->setScene(scene);
}

PH_REGISTRATION {
  PhType<PhSceneNode>("SceneNode")
      .module("Scene")
      .base<PhNode>()
      .property("active", &PhSceneNode::isActive, &PhSceneNode::setActive)
      .readOnlyProperty("activeInHierarchy", &PhSceneNode::isActiveInHierarchy)
      .property("transformLocked", &PhSceneNode::isTransformLocked,
                &PhSceneNode::setTransformLocked)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The transform takes no edits from the editor; the components "
            "still do")
      .property("tag", &PhSceneNode::tag, &PhSceneNode::setTag)
      .property(
          "flags",
          [](const PhSceneNode &n) { return static_cast<int32_t>(n.flags()); },
          [](PhSceneNode &n, int32_t v) {
            n.setFlags(static_cast<uint32_t>(v));
          })
      .readOnlyProperty("childCount",
                        [](const PhSceneNode &n) {
                          return static_cast<int32_t>(n.childCount());
                        })
      .readOnlyProperty("componentCount",
                        [](const PhSceneNode &n) {
                          return static_cast<int32_t>(n.componentCount());
                        })
      .method("moveComponent", &PhSceneNode::moveComponent)
      .params({"component", "index"})
      .method("getComponentIndex", &PhSceneNode::getComponentIndex)
      .params({"component"});
}

PH_REGISTRATION {
  PhEnum<PhNodeFlag>("NodeFlag")
      .module("Scene")
      .flags()
      .value("EditorOnly", PhNodeFlag::EditorOnly)
      .value("HiddenInHierarchy", PhNodeFlag::HiddenInHierarchy)
      .value("NotSerializable", PhNodeFlag::NotSerializable)
      .value("NotSelectable", PhNodeFlag::NotSelectable)
      .value("OfPrefab", PhNodeFlag::OfPrefab)
      .value("OfModel", PhNodeFlag::OfModel);
}
