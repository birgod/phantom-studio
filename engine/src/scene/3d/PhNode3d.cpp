#include "PhNode3d.hpp"
#include "PhComponent3d.hpp"
#include "PhComponentRules.hpp"
#include "PhLog.hpp"
#include "PhObject.hpp"
#include "PhObjectPreset.hpp"
#include "PhReflection.hpp"
#include "PhScene.hpp"
#include <algorithm>
#include <cstddef>
#include <optional>
#include <string_view>
#include <typeindex>
#include <unordered_map>

struct PhNode3d::Impl {
  PhNode3d *self = nullptr;
  PhScene *scene = nullptr;
  PhNode3d *parent = nullptr;
  std::vector<std::unique_ptr<PhNode3d>> children;

  PhTransformf transform;
  std::optional<PhTransformf> savedPose;
  int savedPoseHolds = 0;
  bool savedPoseHeld = false; // taken by the first hold
  PhVector3f eulerHint = PhVector3f::Zero();

  std::vector<std::shared_ptr<PhComponent3d>> components;
  std::unordered_map<std::type_index, std::vector<PhComponent3d *>>
      componentsByType;
  std::unordered_map<PhComponent3d *, PhObject::PropertyChangeConnectionId>
      componentPropertyChangeConnections;

  // The by-type index lists components in node order, as getComponents()
  // promises; rebuilt for one type whenever its members move.
  void reindex(std::type_index type) {
    std::vector<PhComponent3d *> ofType;
    for (const auto &c : components)
      if (std::type_index(typeid(*c)) == type)
        ofType.push_back(c.get());
    if (ofType.empty())
      componentsByType.erase(type);
    else
      componentsByType[type] = std::move(ofType);
  }

  bool active = true;
  bool transformLocked = false;
  bool destroyPending = false;

  std::string tag;
  uint32_t layer = 0;
  uint32_t flags = 0;
};

namespace {
uint32_t nodeFlagMask(PhNodeFlag flag) { return static_cast<uint32_t>(flag); }

bool componentTypeMatches(const PhComponent3d &component,
                          const std::string &typeName) {
  PhTypeInfo *targetType = PhTypeRegistry::getTypeByName(typeName);
  if (!targetType)
    return false;
  PhTypeInfo *componentType = component.getTypeInfo();
  return componentType && componentType->isDerivedFrom(targetType);
}

void releaseChildLifecycleForParent(PhNode3d &child, const PhNode3d *parent) {
  const bool sceneChanges = parent && child.getScene() != parent->getScene();
  if (child.isStarted() && (sceneChanges || !parent || !parent->isStarted()))
    child.stop();
  if (child.isLoaded() && (sceneChanges || !parent || !parent->isLoaded()))
    child.unload();
}

void syncChildLifecycleToParent(PhNode3d &child, const PhNode3d *parent) {
  if (!parent || !parent->isLoaded())
    return;

  if (!child.isLoaded())
    child.load();

  if (parent->isStarted()) {
    if (!child.isStarted())
      child.start();
  }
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

PhNode3d::PhNode3d() : PhNode3d("Node") {}

PhNode3d::PhNode3d(const std::string &name) : _impl(std::make_unique<Impl>()) {
  _impl->self = this;
  _impl->transform.setOnChangedCallback(
      [this]() { notifyPropertyChanged("transform"); });
  setName(name);
}

PhNode3d::~PhNode3d() {
  _impl->transform.setOnChangedCallback(nullptr);

  // Destroyed while still a child, by something other than the parent that
  // owns it: let go of the ownership without destroying it again.
  if (_impl->parent) {
    auto &siblings = _impl->parent->_impl->children;
    if (auto it =
            std::ranges::find(siblings, this, &std::unique_ptr<PhNode3d>::get);
        it != siblings.end()) {
      (void)it->release();
      siblings.erase(it);
    }
    _impl->parent = nullptr;
  }

  // The children go with this node. Cut each one's way back first, so none
  // looks for itself among siblings that are being destroyed.
  for (const auto &child : _impl->children)
    child->_impl->parent = nullptr;
  _impl->children.clear();

  // Disconnect components from this node before releasing shared_ptrs.
  // PhComponent3d::~PhComponent3d calls node->removeComponent(this), so
  // nulling the node pointer first breaks the infinite recursion that would
  // otherwise occur when clear() drops the last shared_ptr reference.
  for (auto &c : _impl->components) {
    if (c) {
      if (auto it = _impl->componentPropertyChangeConnections.find(c.get());
          it != _impl->componentPropertyChangeConnections.end()) {
        c->disconnectPropertyChanged(it->second);
      }
      c->setNode(nullptr);
    }
  }
  _impl->components.clear();
  _impl->componentsByType.clear();
  _impl->componentPropertyChangeConnections.clear();
}

PhTransformf &PhNode3d::transform() { return _impl->transform; }

const PhTransformf &PhNode3d::transform() const { return _impl->transform; }

const PhTransformf *PhNode3d::savedPose() const {
  return _impl->savedPose ? &*_impl->savedPose : nullptr;
}

void PhNode3d::setSavedPose(const PhTransformf &pose) {
  _impl->savedPose = pose;
}

void PhNode3d::clearSavedPose() { _impl->savedPose.reset(); }

void PhNode3d::holdSavedPose() {
  if (_impl->savedPoseHolds++ == 0 && !_impl->savedPose) {
    _impl->savedPose = _impl->transform;
    _impl->savedPoseHeld = true;
  }
}

void PhNode3d::dropSavedPose() {
  if (_impl->savedPoseHolds > 0 && --_impl->savedPoseHolds == 0 &&
      _impl->savedPoseHeld) {
    _impl->savedPose.reset();
    _impl->savedPoseHeld = false;
  }
}

PhNode3d *PhNode3d::getParent() const { return _impl->parent; }

void PhNode3d::adoptChild(std::unique_ptr<PhNode3d> child, size_t index) {
  if (!child)
    return;
  PhNode3d *raw = child.get();
  for (const PhNode3d *above = this; above; above = above->_impl->parent)
    if (above == raw) {
      PH_LOG_ERROR("Node '{}' cannot be put under its own descendant '{}'",
                   raw->getName(), getName());
      // Destroying it would destroy this node too.
      (void)child.release();
      return;
    }
  releaseChildLifecycleForParent(*raw, this);
  index = std::min(index, _impl->children.size());
  _impl->children.insert(_impl->children.begin() +
                             static_cast<std::ptrdiff_t>(index),
                         std::move(child));
  raw->_impl->parent = this;
  raw->_impl->transform.setParent(&_impl->transform);
  raw->setScene(getScene());
  syncChildLifecycleToParent(*raw, this);

  raw->notifyPropertyChanged("parent");
  notifyPropertyChanged("children");
}

PhNode3d *PhNode3d::createChild(const std::string &name) {
  return addChild(std::make_unique<PhNode3d>(name));
}

void PhNode3d::moveTo(PhNode3d &parent, size_t index) {
  PhNode3d *oldParent = _impl->parent;
  if (!oldParent)
    return;
  for (const PhNode3d *above = &parent; above; above = above->_impl->parent)
    if (above == this)
      return;

  releaseChildLifecycleForParent(*this, &parent);
  auto &siblings = oldParent->_impl->children;
  auto it = std::ranges::find(siblings, this, &std::unique_ptr<PhNode3d>::get);
  if (oldParent == &parent &&
      static_cast<size_t>(it - siblings.begin()) < index)
    --index;
  std::unique_ptr<PhNode3d> self = std::move(*it);
  siblings.erase(it);

  auto &children = parent._impl->children;
  index = std::min(index, children.size());
  children.insert(children.begin() + static_cast<std::ptrdiff_t>(index),
                  std::move(self));
  _impl->parent = &parent;
  _impl->transform.setParent(&parent._impl->transform);
  setScene(parent.getScene());
  syncChildLifecycleToParent(*this, &parent);

  notifyPropertyChanged("parent");
  if (oldParent != &parent)
    oldParent->notifyPropertyChanged("children");
  parent.notifyPropertyChanged("children");
}

std::unique_ptr<PhNode3d> PhNode3d::takeChild(PhNode3d *child) {
  if (!child || child->_impl->parent != this)
    return nullptr;
  releaseChildLifecycleForParent(*child, nullptr);
  auto it = std::ranges::find(_impl->children, child,
                              &std::unique_ptr<PhNode3d>::get);
  std::unique_ptr<PhNode3d> taken = std::move(*it);
  _impl->children.erase(it);
  child->_impl->parent = nullptr;
  child->_impl->transform.setParent(nullptr);
  child->setScene(nullptr);

  child->notifyPropertyChanged("parent");
  notifyPropertyChanged("children");
  return taken;
}

PhNode3d *PhNode3d::getChild(size_t index) const {
  if (index < _impl->children.size()) {
    return _impl->children[index].get();
  }
  return nullptr;
}

size_t PhNode3d::getChildCount() const { return _impl->children.size(); }

std::vector<PhNode3d *> PhNode3d::getChildren() const {
  std::vector<PhNode3d *> children;
  children.reserve(_impl->children.size());
  for (const auto &child : _impl->children)
    children.push_back(child.get());
  return children;
}

PhNode3d *PhNode3d::findByPath(const std::string &fullPath) const {
  std::string_view path = fullPath;
  const PhNode3d *node = this;
  while (!path.empty() && node) {
    const size_t slash = path.find('/');
    const std::string_view name = path.substr(0, slash);
    path = slash == std::string_view::npos ? std::string_view{}
                                           : path.substr(slash + 1);
    const PhNode3d *next = nullptr;
    for (size_t i = 0; i < node->getChildCount() && !next; ++i)
      if (PhNode3d *child = node->getChild(i);
          child && child->getName() == name)
        next = child;
    node = next;
  }
  return const_cast<PhNode3d *>(node);
}

std::string PhNode3d::componentConflict(const std::string &typeName) const {
  return phComponentConflictOn(*this, PhTypeRegistry::getTypeByName(typeName));
}

std::string PhNode3d::componentConflict(const PhComponent3d &component) const {
  return phComponentConflictOn(*this, component.getTypeInfo());
}

void PhNode3d::addComponent(std::shared_ptr<PhComponent3d> component) {
  insertComponent(std::move(component), SIZE_MAX);
}

void PhNode3d::insertComponent(std::shared_ptr<PhComponent3d> component,
                               size_t index) {
  if (!component) {
    return;
  }
  if (const std::string conflict = componentConflict(*component);
      !conflict.empty()) {
    PH_LOG_WARN("PhNode3d '{}' already has {}; not adding {}", getName(),
                conflict, component->getTypeName());
    return;
  }

  component->setNode(this);
  index = std::min(index, _impl->components.size());
  _impl->components.insert(_impl->components.begin() +
                               static_cast<std::ptrdiff_t>(index),
                           component);
  _impl->componentPropertyChangeConnections[component.get()] =
      component->onPropertyChanged([this](const PhPropertyChangeEvent &event) {
        notifyPropertyChanged(std::string("component.") + event.propertyPath);
      });

  _impl->reindex(typeid(*component));

  if (isLoaded())
    component->load();

  if (isStarted() && isEnabled() && isActiveInHierarchy())
    component->start();

  notifyPropertyChanged("components");
}

PhComponent3d *PhNode3d::createComponent(const std::string &typeName) {
  auto component = phCreateComponentInstance<PhComponent3d>(typeName);
  if (!component)
    return nullptr;
  auto *raw = component.get();
  addComponent(std::move(component));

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
      bool present = false;
      for (const auto &c : _impl->components) {
        if (c->getTypeInfo() == companionType) {
          present = true;
          break;
        }
      }
      if (!present)
        createComponent(name);
    }
  }
  return raw;
}

PhComponent3d *PhNode3d::createComponentWithProperties(
    const std::string &typeName,
    const std::map<std::string, PhVariant> &properties) {
  auto *component = createComponent(typeName);
  if (!component)
    return nullptr;
  if (!applyReflectedProperties(*component, properties)) {
    removeComponent(component);
    return nullptr;
  }
  return component;
}

void PhNode3d::removeComponent(PhComponent3d *component) {
  if (!component) {
    return;
  }

  std::shared_ptr<PhComponent3d> keepAlive;
  for (auto &c : _impl->components) {
    if (c.get() == component) {
      keepAlive = c;
      break;
    }
  }
  if (!keepAlive)
    return;

  if (auto it = _impl->componentPropertyChangeConnections.find(component);
      it != _impl->componentPropertyChangeConnections.end()) {
    component->disconnectPropertyChanged(it->second);
    _impl->componentPropertyChangeConnections.erase(it);
  }

  if (isStarted()) {
    component->stop();
  }
  if (component->isLoaded()) {
    component->unload();
  }

  _impl->components.erase(
      std::remove_if(_impl->components.begin(), _impl->components.end(),
                     [component](const std::shared_ptr<PhComponent3d> &c) {
                       return c.get() == component;
                     }),
      _impl->components.end());

  std::type_index typeIdx(typeid(*component));
  auto it = _impl->componentsByType.find(typeIdx);
  if (it != _impl->componentsByType.end()) {
    auto &vec = it->second;
    vec.erase(std::remove(vec.begin(), vec.end(), component), vec.end());
    if (vec.empty()) {
      _impl->componentsByType.erase(it);
    }
  }

  component->setNode(nullptr);
  notifyPropertyChanged("components");
}

bool PhNode3d::moveComponent(PhComponent3d *component, size_t index) {
  auto &components = _impl->components;
  auto it =
      std::find_if(components.begin(), components.end(),
                   [component](const auto &c) { return c.get() == component; });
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

size_t PhNode3d::getComponentIndex(const PhComponent3d *component) const {
  const auto &components = _impl->components;
  for (size_t i = 0; i < components.size(); ++i)
    if (components[i].get() == component)
      return i;
  return SIZE_MAX;
}

std::shared_ptr<PhComponent3d>
PhNode3d::detachComponent(PhComponent3d *component) {
  if (!component)
    return nullptr;

  std::shared_ptr<PhComponent3d> found;
  for (auto &c : _impl->components) {
    if (c.get() == component) {
      found = c;
      break;
    }
  }
  if (!found)
    return nullptr;

  if (auto it = _impl->componentPropertyChangeConnections.find(component);
      it != _impl->componentPropertyChangeConnections.end()) {
    component->disconnectPropertyChanged(it->second);
    _impl->componentPropertyChangeConnections.erase(it);
  }

  if (isStarted())
    component->stop();
  if (component->isLoaded())
    component->unload();

  _impl->components.erase(
      std::remove_if(_impl->components.begin(), _impl->components.end(),
                     [component](const std::shared_ptr<PhComponent3d> &c) {
                       return c.get() == component;
                     }),
      _impl->components.end());

  std::type_index typeIdx(typeid(*component));
  auto it = _impl->componentsByType.find(typeIdx);
  if (it != _impl->componentsByType.end()) {
    auto &vec = it->second;
    vec.erase(std::remove(vec.begin(), vec.end(), component), vec.end());
    if (vec.empty())
      _impl->componentsByType.erase(it);
  }

  component->setNode(nullptr);
  notifyPropertyChanged("components");
  return found;
}

std::shared_ptr<PhComponent3d>
PhNode3d::getComponentShared(size_t index) const {
  if (index < _impl->components.size())
    return _impl->components[index];
  return nullptr;
}

size_t PhNode3d::getComponentCount() const { return _impl->components.size(); }

const std::vector<PhComponent3d *> *
PhNode3d::componentsOfExactType(std::type_index type) const {
  const auto it = _impl->componentsByType.find(type);
  return it == _impl->componentsByType.end() ? nullptr : &it->second;
}

PhComponent3d *PhNode3d::findComponent(const std::string &typeName) const {
  for (const auto &component : _impl->components) {
    if (component && componentTypeMatches(*component, typeName))
      return component.get();
  }
  return nullptr;
}

std::vector<PhComponent3d *>
PhNode3d::findComponents(const std::string &typeName) const {
  std::vector<PhComponent3d *> result;
  for (const auto &component : _impl->components) {
    if (component && componentTypeMatches(*component, typeName))
      result.push_back(component.get());
  }
  return result;
}

PhComponent3d *
PhNode3d::findComponentInChildren(const std::string &typeName) const {
  if (auto *component = findComponent(typeName))
    return component;
  for (const auto &child : _impl->children) {
    if (child) {
      if (auto *component = child->findComponentInChildren(typeName))
        return component;
    }
  }
  return nullptr;
}

PhComponent3d *
PhNode3d::findComponentInParent(const std::string &typeName) const {
  PhNode3d *current = getParent();
  while (current) {
    if (auto *component = current->findComponent(typeName))
      return component;
    current = current->getParent();
  }
  return nullptr;
}

std::vector<PhComponent3d *> PhNode3d::getAllComponents() const {
  std::vector<PhComponent3d *> result;
  result.reserve(_impl->components.size());

  for (auto &component : _impl->components) {
    result.push_back(component.get());
  }

  return result;
}

void PhNode3d::load() {
  if (isLoaded())
    return;
  PhSceneObject::load();
  for (auto &component : _impl->components)
    component->load();
  for (const auto &child : _impl->children)
    child->load();
}

void PhNode3d::unload() {
  if (!isLoaded())
    return;
  for (const auto &child : _impl->children)
    child->unload();
  for (auto &component : _impl->components)
    component->unload();
  PhSceneObject::unload();
}

void PhNode3d::start() {
  if (isStarted())
    return;
  PhSceneObject::start();
  if (isEnabled() && isActiveInHierarchy()) {
    for (auto &component : _impl->components)
      component->start();
  }
  for (const auto &child : _impl->children)
    child->start();
}

void PhNode3d::stop() {
  if (!isStarted())
    return;
  for (const auto &child : _impl->children)
    child->stop();
  for (auto &component : _impl->components)
    component->stop();
  PhSceneObject::stop();
}

void PhNode3d::update(double deltaTime) {
  if (!isStarted() || !isEnabled() || !isActiveInHierarchy()) {
    return;
  }

  // The node's own turn, which the base would have taken had this override
  // called it. It does not -- it drives components and children instead -- so a
  // script on the node itself would never tick without this line.
  //
  // First, before the components it owns: a node script setting up state its
  // components read should have run by the time they do.
  onUpdate(deltaTime);

  for (auto &component : _impl->components) {
    if (component->isEnabled()) {
      component->update(deltaTime);
    }
  }

  for (const auto &child : _impl->children) {
    child->update(deltaTime);
  }

  for (auto &component : _impl->components) {
    if (component->isEnabled()) {
      component->lateUpdate(deltaTime);
    }
  }
}

void PhNode3d::setActive(bool active) {
  if (_impl->active == active) {
    return;
  }
  _impl->active = active;
  notifyPropertyChanged("active");
}

bool PhNode3d::isActive() const { return _impl->active; }

bool PhNode3d::isActiveInHierarchy() const {
  if (!_impl->active) {
    return false;
  }

  PhNode3d *current = _impl->parent;
  while (current) {
    if (!current->isActive()) {
      return false;
    }
    current = current->getParent();
  }

  return true;
}

bool PhNode3d::isTransformLocked() const { return _impl->transformLocked; }

void PhNode3d::setTransformLocked(bool locked) {
  if (_impl->transformLocked == locked)
    return;
  _impl->transformLocked = locked;
  notifyPropertyChanged("transformLocked");
}

bool PhNode3d::isTransformLockedInHierarchy() const {
  return isTransformLocked() || isLockedInHierarchy();
}

const PhVector3f &PhNode3d::eulerHint() const { return _impl->eulerHint; }

void PhNode3d::setEulerHint(const PhVector3f &degrees) {
  if (_impl->eulerHint == degrees)
    return;
  _impl->eulerHint = degrees;
  notifyPropertyChanged("eulerHint");
}

bool PhNode3d::isTransformProperty(std::string_view name) {
  // "position.x" is the position.
  name = name.substr(0, name.find('.'));
  for (std::string_view transform :
       {"position", "rotation", "scale", "eulerHint"})
    if (name == transform)
      return true;
  return false;
}

bool PhNode3d::isPropertyLocked(std::string_view name) const {
  return PhSceneObject::isPropertyLocked(name) ||
         (isTransformLocked() && isTransformProperty(name));
}

bool PhNode3d::isLockedInHierarchy() const {
  for (const PhNode3d *current = this; current;
       current = current->getParent()) {
    if (current->isLocked()) {
      return true;
    }
  }
  return false;
}

void PhNode3d::setTag(const std::string &tag) {
  if (_impl->tag == tag) {
    return;
  }
  _impl->tag = tag;
  notifyPropertyChanged("tag");
}

const std::string &PhNode3d::getTag() const { return _impl->tag; }

void PhNode3d::setLayer(uint32_t layer) {
  if (_impl->layer == layer) {
    return;
  }
  _impl->layer = layer;
  notifyPropertyChanged("layer");
}

uint32_t PhNode3d::getLayer() const { return _impl->layer; }

void PhNode3d::setFlags(uint32_t flags) {
  if (_impl->flags == flags) {
    return;
  }
  _impl->flags = flags;
  notifyPropertyChanged("flags");
}

uint32_t PhNode3d::getFlags() const { return _impl->flags; }

void PhNode3d::setFlag(PhNodeFlag flag, bool enabled) {
  const uint32_t mask = nodeFlagMask(flag);
  const uint32_t flags =
      enabled ? (_impl->flags | mask) : (_impl->flags & ~mask);
  setFlags(flags);
}

bool PhNode3d::hasFlag(PhNodeFlag flag) const {
  return (_impl->flags & nodeFlagMask(flag)) != 0;
}

PhScene *PhNode3d::getScene() const { return _impl->scene; }

void PhNode3d::setScene(PhScene *scene) {
  // Kept when it leaves: taken out, it is still touched on the thread that
  // took it, until it joins another scene.
  if (scene) {
    setAffinity(scene);
    for (const auto &component : _impl->components)
      component->setAffinity(scene);
  }
  _impl->scene = scene;

  for (const auto &child : _impl->children) {
    child->setScene(scene);
  }
}

PhNode3d *PhNode3d::findChild(const std::string &name, bool recursive) const {
  for (const auto &child : _impl->children) {
    if (child && child->getName() == name) {
      return child.get();
    }
  }

  if (recursive) {
    for (const auto &child : _impl->children) {
      if (auto *found = child->findChild(name, true)) {
        return found;
      }
    }
  }

  return nullptr;
}

PhMatrix4f PhNode3d::getWorldMatrix() const {
  return _impl->transform.worldMatrix();
}

PhVector3f
PhNode3d::worldDirectionToParent(const PhVector3f &worldDirection) const {
  if (!_impl->parent)
    return worldDirection;

  const PhTransformf parent(_impl->parent->getWorldMatrix());
  const PhVector3f rotated = parent.rotation().inverse() * worldDirection;
  const PhVector3f &scale = parent.scale();
  return {rotated.x() / (scale.x() != 0.0f ? scale.x() : 1.0f),
          rotated.y() / (scale.y() != 0.0f ? scale.y() : 1.0f),
          rotated.z() / (scale.z() != 0.0f ? scale.z() : 1.0f)};
}

void PhNode3d::destroyLater() {
  if (_impl->destroyPending) {
    return;
  }
  _impl->destroyPending = true;
  notifyPropertyChanged("destroyPending");
}

bool PhNode3d::isDestroyPending() const { return _impl->destroyPending; }

bool PhNode3d::onEvent(const PhEvent &event) {
  if (!isEnabled() || !isActiveInHierarchy())
    return false;

  for (auto &component : _impl->components) {
    if (component->isEnabled() && component->onEvent(event))
      return true;
  }

  for (const auto &child : _impl->children) {
    if (child->onEvent(event))
      return true;
  }

  return false;
}

PH_REGISTRATION {
  PhType<PhNode3d>("Node3d")
      .module("Scene3d")
      .constructor<>()
      .constructor<const std::string &>()
      .base_class<PhSceneObject>()
      .scriptable()
      .property(
          "position",
          [](const PhNode3d &n) { return n.transform().position(); },
          [](PhNode3d &n, const PhVector3f &v) {
            n.transform().setPosition(v);
          })
      .property(
          "rotation",
          [](const PhNode3d &n) { return n.transform().rotation(); },
          [](PhNode3d &n, const PhQuaternionf &v) {
            n.transform().setRotation(v);
          })
      .property(
          "scale", [](const PhNode3d &n) { return n.transform().scale(); },
          [](PhNode3d &n, const PhVector3f &v) { n.transform().setScale(v); })
      .property(
          "eulerHint", [](const PhNode3d &n) { return n.eulerHint(); },
          [](PhNode3d &n, const PhVector3f &v) { n.setEulerHint(v); })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The Euler angles the rotation was last typed as, in degrees; "
            "which of its equivalent triples the editor shows")
      .property(
          "active", [](const PhNode3d &n) { return n.isActive(); },
          [](PhNode3d &n, bool v) { n.setActive(v); })
      .readonly_property(
          "activeInHierarchy",
          [](const PhNode3d &n) { return n.isActiveInHierarchy(); })
      .property(
          "transformLocked",
          [](const PhNode3d &n) { return n.isTransformLocked(); },
          [](PhNode3d &n, bool v) { n.setTransformLocked(v); })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The transform takes no edits from the editor; the components "
            "still do")
      .property(
          "tag", [](const PhNode3d &n) { return n.getTag(); },
          [](PhNode3d &n, const std::string &v) { n.setTag(v); })
      .property(
          "layer",
          [](const PhNode3d &n) { return static_cast<int32_t>(n.getLayer()); },
          [](PhNode3d &n, int32_t v) { n.setLayer(static_cast<uint32_t>(v)); })
      .property(
          "flags",
          [](const PhNode3d &n) { return static_cast<int32_t>(n.getFlags()); },
          [](PhNode3d &n, int32_t v) { n.setFlags(static_cast<uint32_t>(v)); })
      .readonly_property("childCount",
                         [](const PhNode3d &n) {
                           return static_cast<int32_t>(n.getChildCount());
                         })
      .readonly_property("componentCount",
                         [](const PhNode3d &n) {
                           return static_cast<int32_t>(n.getComponentCount());
                         })
      .readonly_property("parent", &PhNode3d::getParent)
      .readonly_property("children", &PhNode3d::getChildren)
      .readonly_property("components", &PhNode3d::getAllComponents)
      .method("createChild", &PhNode3d::createChild)
      .params({"name"})
      .defaults({"Node"})
      .method("getParent", &PhNode3d::getParent)
      .method("getChildren", &PhNode3d::getChildren)
      .method("findByPath", &PhNode3d::findByPath)
      .params({"path"})
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The node below this one named by child names joined by '/' "
            "(\"Armature/Hips\"); empty is this node.")
      .method("getChild", &PhNode3d::getChild)
      .params({"index"})
      .method("getChildCount", &PhNode3d::getChildCount)
      .method("findChild", &PhNode3d::findChild)
      .params({"name", "recursive"})
      .defaults({false})
      .method("getComponentShared", &PhNode3d::getComponentShared)
      .params({"index"})
      .method("createComponent", &PhNode3d::createComponent)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component3d")
      .method("createComponentWithProperties",
              &PhNode3d::createComponentWithProperties)
      .params({"typeName", "properties"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component3d")
      .method("getComponentCount", &PhNode3d::getComponentCount)
      .method("moveComponent", &PhNode3d::moveComponent)
      .params({"component", "index"})
      .method("getComponentIndex", &PhNode3d::getComponentIndex)
      .params({"component"})
      .method("findComponent", &PhNode3d::findComponent)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component3d")
      .method("findComponents", &PhNode3d::findComponents)
      .params({"typeName"})
      .method("findComponentInChildren", &PhNode3d::findComponentInChildren)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component3d")
      .method("findComponentInParent", &PhNode3d::findComponentInParent)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component3d")
      .method("getAllComponents", &PhNode3d::getAllComponents);
}

PH_REGISTRATION {
  PhEnum<PhNodeFlag>("NodeFlag")
      .module("Scene3d")
      .flags()
      .value("EditorOnly", PhNodeFlag::EditorOnly)
      .value("HiddenInHierarchy", PhNodeFlag::HiddenInHierarchy)
      .value("NotSerializable", PhNodeFlag::NotSerializable)
      .value("NotSelectable", PhNodeFlag::NotSelectable);
}
