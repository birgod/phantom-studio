#include "scene/PhSceneNode.hpp"

#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhObjectPreset.hpp"
#include "scene/PhScene.hpp"

#include <algorithm>
#include <unordered_map>

struct PhSceneNode::Impl {
  PhScene *scene = nullptr;
  PhSceneNode *parent = nullptr;
  std::vector<std::unique_ptr<PhSceneNode>> children;

  std::vector<std::shared_ptr<PhNodeComponent>> components;
  std::unordered_map<std::type_index, std::vector<PhNodeComponent *>>
      componentsByType;
  std::unordered_map<PhNodeComponent *, PhObject::PropertyChangeConnectionId>
      componentPropertyChangeConnections;

  bool active = true;
  bool transformLocked = false;
  // What the components were last told (refreshActivity). They start out
  // assuming they are active.
  bool activeInHierarchy = true;
  std::string tag;
  uint32_t flags = 0;

  // The by-type index lists components in node order, as getComponents()
  // promises; rebuilt for one type whenever its members move.
  void reindex(std::type_index type) {
    std::vector<PhNodeComponent *> ofType;
    for (const auto &c : components)
      if (const PhNodeComponent &each = *c;
          std::type_index(typeid(each)) == type)
        ofType.push_back(c.get());
    if (ofType.empty())
      componentsByType.erase(type);
    else
      componentsByType[type] = std::move(ofType);
  }

  // Whether a component here decides which children take part.
  bool choosesChildren() const {
    return std::ranges::any_of(
        components, [](const auto &c) { return c && c->choosesChildren(); });
  }
};

namespace {
bool componentTypeMatches(const PhNodeComponent &component,
                          const std::string &typeName) {
  PhTypeInfo *targetType = PhTypeRegistry::getTypeByName(typeName);
  if (!targetType)
    return false;
  PhTypeInfo *componentType = component.getTypeInfo();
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

std::shared_ptr<PhNodeComponent>
phMakeNodeComponent(const std::string &typeName) {
  return phCreateComponentInstance<PhNodeComponent>(typeName);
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
      c->disconnectPropertyChanged(it->second);
    c->setOwnerNode(nullptr);
  }
  _impl->components.clear();
  _impl->componentsByType.clear();
  _impl->componentPropertyChangeConnections.clear();
}

// --- Tree -------------------------------------------------------------------

void PhSceneNode::releaseLifecycleFor(PhSceneNode &child,
                                      const PhSceneNode *parent) {
  const bool sceneChanges = parent && child.getScene() != parent->getScene();
  if (child.isStarted() && (sceneChanges || !parent || !parent->isStarted()))
    child.sceneStop();
  if (child.isLoaded() && (sceneChanges || !parent || !parent->isLoaded()))
    child.sceneUnload();
}

void PhSceneNode::syncLifecycleTo(PhSceneNode &child,
                                  const PhSceneNode *parent) {
  if (!parent || !parent->isLoaded())
    return;
  if (!child.isLoaded())
    child.sceneLoad();
  if (parent->isStarted() && !child.isStarted())
    child.sceneStart();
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
    PH_LOG_WARN("'{}' takes no {} as a child", getName(), child->getTypeName());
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
                   raw->getName(), getName());
      // Destroying it would destroy this node too.
      (void)child.release();
      return;
    }
  releaseLifecycleFor(*raw, this);
  index = std::min(index, _impl->children.size());
  _impl->children.insert(_impl->children.begin() +
                             static_cast<std::ptrdiff_t>(index),
                         std::move(child));
  raw->_impl->parent = this;
  raw->onParentChanged();
  raw->setScene(getScene());
  syncLifecycleTo(*raw, this);
  if (_impl->choosesChildren())
    refreshChildren();
  else
    raw->refreshActivity();

  raw->notifyPropertyChanged("parent");
  notifyPropertyChanged("children");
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
  index = std::min(index, children.size());
  children.insert(children.begin() + static_cast<std::ptrdiff_t>(index),
                  std::move(self));
  _impl->parent = &parent;
  onParentChanged();
  setScene(parent.getScene());
  syncLifecycleTo(*this, &parent);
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

size_t PhSceneNode::getChildCount() const { return _impl->children.size(); }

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
    if (child && child->getName() == name)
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
      if (child->getName() == name) {
        next = child.get();
        break;
      }
    node = next;
  }
  return const_cast<PhSceneNode *>(node);
}

// --- Components -------------------------------------------------------------

std::string PhSceneNode::componentConflict(const std::string &typeName) const {
  std::vector<const PhTypeInfo *> present;
  for (const auto &c : _impl->components)
    if (c)
      present.push_back(c->getTypeInfo());
  return phComponentConflict(PhTypeRegistry::getTypeByName(typeName), present);
}

std::string
PhSceneNode::componentConflict(const PhNodeComponent &component) const {
  std::vector<const PhTypeInfo *> present;
  for (const auto &c : _impl->components)
    if (c)
      present.push_back(c->getTypeInfo());
  return phComponentConflict(component.getTypeInfo(), present);
}

void PhSceneNode::insertNodeComponent(
    std::shared_ptr<PhNodeComponent> component, size_t index) {
  if (!component)
    return;
  if (!acceptsComponent(*component)) {
    PH_LOG_WARN("'{}' takes no {}", getName(), component->getTypeName());
    return;
  }
  if (const std::string conflict = componentConflict(*component);
      !conflict.empty()) {
    PH_LOG_WARN("'{}' already has {}; not adding {}", getName(), conflict,
                component->getTypeName());
    return;
  }
  component->setOwnerNode(this);
  index = std::min(index, _impl->components.size());
  _impl->components.insert(_impl->components.begin() +
                               static_cast<std::ptrdiff_t>(index),
                           component);
  const PhNodeComponent &added = *component;
  _impl->reindex(typeid(added));
  _impl->componentPropertyChangeConnections[component.get()] =
      component->onPropertyChanged([this](const PhPropertyChangeEvent &event) {
        notifyPropertyChanged(std::string("component.") + event.propertyPath);
      });
  onComponentAdded(*component);
  if (isLoaded())
    component->sceneLoad();
  if (isStarted() && isEnabled() && isActiveInHierarchy())
    component->sceneStart();
  component->noteActivity(_impl->activeInHierarchy);
  if (component->choosesChildren())
    refreshChildren();
  notifyPropertyChanged("components");
}

PhNodeComponent *PhSceneNode::createNodeComponent(const std::string &typeName) {
  auto component = makeComponent(typeName);
  if (!component)
    return nullptr;
  auto *raw = component.get();
  insertNodeComponent(std::move(component), SIZE_MAX);
  if (raw->ownerNode() != this)
    return nullptr;

  // Pull in companion components declared via
  // type_meta("companionComponents", "TypeA,TypeB"), skipping any already
  // present. Recursion is bounded because companions we add are then present
  // for their own companions' existence check (breaks cycles).
  if (auto *type = PhTypeRegistry::getTypeByName(typeName);
      type && type->hasMetadata("companionComponents")) {
    const std::string list =
        type->getMetadata("companionComponents").toString();
    size_t i = 0;
    while (i < list.size()) {
      size_t j = i;
      while (j < list.size() && list[j] != ',' && list[j] != ' ')
        ++j;
      const std::string name = list.substr(i, j - i);
      i = j + 1;
      if (name.empty())
        continue;
      auto *companionType = PhTypeRegistry::getTypeByName(name);
      if (!companionType)
        continue;
      const bool present = std::ranges::any_of(
          _impl->components, [companionType](const auto &c) {
            return c->getTypeInfo() == companionType;
          });
      if (!present)
        createNodeComponent(name);
    }
  }
  return raw;
}

PhNodeComponent *PhSceneNode::createNodeComponentWithProperties(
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

void PhSceneNode::removeComponent(PhNodeComponent *component) {
  (void)detachNodeComponent(component);
}

std::shared_ptr<PhNodeComponent>
PhSceneNode::detachNodeComponent(PhNodeComponent *component) {
  if (!component)
    return nullptr;
  auto it = std::ranges::find(_impl->components, component,
                              &std::shared_ptr<PhNodeComponent>::get);
  if (it == _impl->components.end())
    return nullptr;
  std::shared_ptr<PhNodeComponent> found = *it;

  if (auto connection =
          _impl->componentPropertyChangeConnections.find(component);
      connection != _impl->componentPropertyChangeConnections.end()) {
    component->disconnectPropertyChanged(connection->second);
    _impl->componentPropertyChangeConnections.erase(connection);
  }
  if (component->isStarted())
    component->sceneStop();
  if (component->isLoaded())
    component->sceneUnload();
  _impl->components.erase(it);
  _impl->reindex(typeid(*component));
  const bool choseChildren = component->choosesChildren();
  component->setOwnerNode(nullptr);
  if (choseChildren)
    refreshChildren();
  notifyPropertyChanged("components");
  return found;
}

bool PhSceneNode::moveComponent(PhNodeComponent *component, size_t index) {
  auto &components = _impl->components;
  auto it = std::ranges::find(components, component,
                              &std::shared_ptr<PhNodeComponent>::get);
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
  _impl->reindex(typeid(*component));
  notifyPropertyChanged("components");
  return true;
}

size_t PhSceneNode::getComponentIndex(const PhNodeComponent *component) const {
  const auto &components = _impl->components;
  for (size_t i = 0; i < components.size(); ++i)
    if (components[i].get() == component)
      return i;
  return SIZE_MAX;
}

std::shared_ptr<PhNodeComponent>
PhSceneNode::nodeComponentShared(size_t index) const {
  return index < _impl->components.size() ? _impl->components[index] : nullptr;
}

size_t PhSceneNode::getComponentCount() const {
  return _impl->components.size();
}

std::vector<PhNodeComponent *> PhSceneNode::nodeComponents() const {
  std::vector<PhNodeComponent *> result;
  result.reserve(_impl->components.size());
  for (const auto &c : _impl->components)
    result.push_back(c.get());
  return result;
}

const std::vector<PhNodeComponent *> *
PhSceneNode::componentsOfExactType(std::type_index type) const {
  const auto it = _impl->componentsByType.find(type);
  return it == _impl->componentsByType.end() ? nullptr : &it->second;
}

PhNodeComponent *
PhSceneNode::findNodeComponent(const std::string &typeName) const {
  for (const auto &component : _impl->components)
    if (component && componentTypeMatches(*component, typeName))
      return component.get();
  return nullptr;
}

std::vector<PhNodeComponent *>
PhSceneNode::findNodeComponents(const std::string &typeName) const {
  std::vector<PhNodeComponent *> result;
  for (const auto &component : _impl->components)
    if (component && componentTypeMatches(*component, typeName))
      result.push_back(component.get());
  return result;
}

PhNodeComponent *
PhSceneNode::findNodeComponentInChildren(const std::string &typeName) const {
  if (auto *component = findNodeComponent(typeName))
    return component;
  for (const auto &child : _impl->children)
    if (auto *component = child->findNodeComponentInChildren(typeName))
      return component;
  return nullptr;
}

PhNodeComponent *
PhSceneNode::findNodeComponentInParent(const std::string &typeName) const {
  for (PhSceneNode *current = _impl->parent; current;
       current = current->_impl->parent)
    if (auto *component = current->findNodeComponent(typeName))
      return component;
  return nullptr;
}

// --- Lifecycle --------------------------------------------------------------

void PhSceneNode::sceneLoad() {
  if (isLoaded())
    return;
  PhSceneObject::sceneLoad();
  for (auto &c : _impl->components)
    c->sceneLoad();
  for (const auto &child : _impl->children)
    child->sceneLoad();
}

void PhSceneNode::sceneUnload() {
  if (!isLoaded())
    return;
  for (const auto &child : _impl->children)
    child->sceneUnload();
  for (auto &c : _impl->components)
    c->sceneUnload();
  PhSceneObject::sceneUnload();
}

void PhSceneNode::sceneStart() {
  if (isStarted())
    return;
  PhSceneObject::sceneStart();
  if (isEnabled() && isActiveInHierarchy())
    for (auto &c : _impl->components)
      c->sceneStart();
  for (const auto &child : _impl->children)
    child->sceneStart();
}

void PhSceneNode::sceneStop() {
  if (!isStarted())
    return;
  for (const auto &child : _impl->children)
    child->sceneStop();
  for (auto &c : _impl->components)
    c->sceneStop();
  PhSceneObject::sceneStop();
}

void PhSceneNode::sceneUpdate(double deltaTime) {
  if (!isStarted() || !isEnabled() || !isActiveInHierarchy())
    return;
  // The node's own turn, which the base would have taken had this override
  // called it. It does not -- it drives components and children instead -- so
  // a script on the node itself would never tick without this line.
  //
  // First, before the components it owns: a node script setting up state its
  // components read should have run by the time they do.
  onUpdate(deltaTime);
  for (auto &c : _impl->components)
    if (c->isEnabled())
      c->sceneUpdate(deltaTime);
  for (const auto &child : _impl->children)
    child->sceneUpdate(deltaTime);
  for (auto &c : _impl->components)
    if (c->isEnabled())
      c->sceneLateUpdate(deltaTime);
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
    for (auto &c : _impl->components)
      c->noteActivity(active);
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
  return PhSceneObject::isPropertyLocked(name) ||
         (isTransformLocked() &&
          coversTransformProperty(name.substr(0, name.find('.'))));
}

void PhSceneNode::setTag(const std::string &tag) {
  if (_impl->tag == tag)
    return;
  _impl->tag = tag;
  notifyPropertyChanged("tag");
}

const std::string &PhSceneNode::getTag() const { return _impl->tag; }

void PhSceneNode::setFlags(uint32_t flags) {
  if (_impl->flags == flags)
    return;
  _impl->flags = flags;
  notifyPropertyChanged("flags");
}

uint32_t PhSceneNode::getFlags() const { return _impl->flags; }

void PhSceneNode::setFlag(PhNodeFlag flag, bool enabled) {
  const auto mask = static_cast<uint32_t>(flag);
  setFlags(enabled ? (_impl->flags | mask) : (_impl->flags & ~mask));
}

bool PhSceneNode::hasFlag(PhNodeFlag flag) const {
  return (_impl->flags & static_cast<uint32_t>(flag)) != 0;
}

PhScene *PhSceneNode::getScene() const { return _impl->scene; }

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
      .base_class<PhSceneObject>()
      .property(
          "active", [](const PhSceneNode &n) { return n.isActive(); },
          [](PhSceneNode &n, bool v) { n.setActive(v); })
      .readonly_property(
          "activeInHierarchy",
          [](const PhSceneNode &n) { return n.isActiveInHierarchy(); })
      .property(
          "transformLocked",
          [](const PhSceneNode &n) { return n.isTransformLocked(); },
          [](PhSceneNode &n, bool v) { n.setTransformLocked(v); })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The transform takes no edits from the editor; the components "
            "still do")
      .property(
          "tag", [](const PhSceneNode &n) { return n.getTag(); },
          [](PhSceneNode &n, const std::string &v) { n.setTag(v); })
      .property(
          "flags",
          [](const PhSceneNode &n) {
            return static_cast<int32_t>(n.getFlags());
          },
          [](PhSceneNode &n, int32_t v) {
            n.setFlags(static_cast<uint32_t>(v));
          })
      .readonly_property("childCount",
                         [](const PhSceneNode &n) {
                           return static_cast<int32_t>(n.getChildCount());
                         })
      .readonly_property("componentCount",
                         [](const PhSceneNode &n) {
                           return static_cast<int32_t>(n.getComponentCount());
                         })
      .method("getChildCount", &PhSceneNode::getChildCount)
      .method("getComponentCount", &PhSceneNode::getComponentCount)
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
      .value("NotSelectable", PhNodeFlag::NotSelectable);
}
