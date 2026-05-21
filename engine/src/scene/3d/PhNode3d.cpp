#include "PhNode3d.hpp"
#include "PhComponent3d.hpp"
#include "PhObject.hpp"
#include "PhReflection.hpp"
#include "PhScene.hpp"
#include <algorithm>
#include <cstddef>
#include <iostream>
#include <typeindex>
#include <unordered_map>

struct PhNode3d::Impl {
  PhNode3d *self = nullptr;
  PhScene *scene = nullptr;
  PhNode3d *parent = nullptr;
  std::vector<PhNode3d *> children;

  PhTransformf transform;

  // Component storage
  std::vector<std::shared_ptr<PhComponent3d>> components;

  // Component type index for fast lookup
  std::unordered_map<std::type_index, std::vector<PhComponent3d *>>
      componentsByType;
  std::unordered_map<PhComponent3d *, PhObject::ChangeListenerId>
      componentListeners;

  bool active = true;
  bool started = false;
  bool destroyPending = false;

  std::string tag;
  uint32_t layer = 0;
  uint32_t flags = 0;
};

static uint32_t nodeFlagMask(PhNodeFlag flag) {
  return static_cast<uint32_t>(flag);
}

PhNode3d::PhNode3d() : PhNode3d("Node") {}

PhNode3d::PhNode3d(const std::string &name) : _impl(std::make_unique<Impl>()) {
  _impl->self = this;
  _impl->transform.setOnChangedCallback(
      [this]() { notifyChanged("transform"); });
  setName(name);
}

PhNode3d::~PhNode3d() {
  _impl->transform.setOnChangedCallback(nullptr);

  // Detach from parent without going through setParent (avoids modification
  // of a parent that may itself be mid-destruction)
  if (_impl->parent) {
    auto &siblings = _impl->parent->_impl->children;
    siblings.erase(std::remove(siblings.begin(), siblings.end(), this),
                   siblings.end());
    _impl->parent = nullptr;
  }

  // Delete children recursively. Null out each child's parent pointer first
  // so the child destructor does not try to remove itself from our (already
  // being destroyed) children list.
  for (auto *child : _impl->children) {
    child->_impl->parent = nullptr;
    delete child;
  }
  _impl->children.clear();

  // Disconnect components from this node before releasing shared_ptrs.
  // PhComponent3d::~PhComponent3d calls node->removeComponent(this), so
  // nulling the node pointer first breaks the infinite recursion that would
  // otherwise occur when clear() drops the last shared_ptr reference.
  for (auto &c : _impl->components) {
    if (c) {
      if (auto it = _impl->componentListeners.find(c.get());
          it != _impl->componentListeners.end()) {
        c->removeChangeListener(it->second);
      }
      c->setNode(nullptr);
    }
  }
  _impl->components.clear();
  _impl->componentsByType.clear();
  _impl->componentListeners.clear();
}

PhTransformf &PhNode3d::transform() { return _impl->transform; }

const PhTransformf &PhNode3d::transform() const { return _impl->transform; }

void PhNode3d::setParent(PhNode3d *parent) {
  if (_impl->parent == parent) {
    return;
  }

  auto *oldParent = _impl->parent;

  // Remove from old parent's children
  if (oldParent) {
    auto &siblings = oldParent->_impl->children;
    siblings.erase(std::remove(siblings.begin(), siblings.end(), this),
                   siblings.end());
  }

  _impl->parent = parent;

  // Add to new parent's children
  if (_impl->parent) {
    _impl->parent->_impl->children.push_back(this);
  }

  // Update PhTransform hierarchy
  _impl->transform.setParent(parent ? &parent->_impl->transform : nullptr);

  // Propagate scene reference
  setScene(parent ? parent->getScene() : nullptr);

  notifyChanged("parent");
  if (oldParent) {
    oldParent->notifyChanged("children");
  }
  if (parent) {
    parent->notifyChanged("children");
  }
}

PhNode3d *PhNode3d::getParent() const { return _impl->parent; }

void PhNode3d::addChild(PhNode3d *child) {
  if (!child) {
    std::cerr << "Cannot add null child." << std::endl;
    return;
  }

  if (child == this) {
    std::cerr << "Cannot add self as child." << std::endl;
    return;
  }

  // Set parent (which handles adding to children list)
  child->setParent(this);
}

void PhNode3d::insertChild(PhNode3d *child, size_t index) {
  if (!child) {
    std::cerr << "Cannot insert null child." << std::endl;
    return;
  }

  if (child == this) {
    std::cerr << "Cannot insert self as child." << std::endl;
    return;
  }

  auto *oldParent = child->_impl->parent;
  if (oldParent) {
    auto &siblings = oldParent->_impl->children;
    auto it = std::find(siblings.begin(), siblings.end(), child);
    if (it != siblings.end()) {
      if (oldParent == this) {
        const auto oldIndex = static_cast<size_t>(it - siblings.begin());
        if (oldIndex < index)
          --index;
      }
      siblings.erase(it);
    }
  }

  index = std::min(index, _impl->children.size());
  _impl->children.insert(
      _impl->children.begin() + static_cast<std::ptrdiff_t>(index), child);
  child->_impl->parent = this;

  child->_impl->transform.setParent(&_impl->transform);
  child->setScene(getScene());

  child->notifyChanged("parent");
  if (oldParent)
    oldParent->notifyChanged("children");
  notifyChanged("children");
}

void PhNode3d::removeChild(PhNode3d *child) {
  if (!child) {
    return;
  }

  // Remove parent (which handles removing from children list)
  if (child->getParent() == this) {
    child->setParent(nullptr);
  }
}

PhNode3d *PhNode3d::getChild(size_t index) const {
  if (index < _impl->children.size()) {
    return _impl->children[index];
  }
  return nullptr;
}

size_t PhNode3d::getChildCount() const { return _impl->children.size(); }

std::vector<PhNode3d *> PhNode3d::getChildren() const {
  return _impl->children;
}

void PhNode3d::addComponent(std::shared_ptr<PhComponent3d> component) {
  if (!component) {
    std::cerr << "Cannot add null component." << std::endl;
    return;
  }

  component->setNode(this);
  _impl->components.push_back(component);
  _impl->componentListeners[component.get()] =
      component->addChangeListener([this](const PhObject::ChangeEvent &event) {
        notifyChanged(std::string("component.") + event.property);
      });

  // Index by type for fast getComponent<T>()
  std::type_index typeIdx(typeid(*component));
  _impl->componentsByType[typeIdx].push_back(component.get());

  // If node is already started, start the component
  if (_impl->started && isActiveInHierarchy()) {
    component->start();
  }

  notifyChanged("components");
}

void PhNode3d::removeComponent(PhComponent3d *component) {
  if (!component) {
    return;
  }

  // Keep a local reference so the component is not destroyed mid-function
  std::shared_ptr<PhComponent3d> keepAlive;
  for (auto &c : _impl->components) {
    if (c.get() == component) {
      keepAlive = c;
      break;
    }
  }
  if (!keepAlive)
    return;

  if (auto it = _impl->componentListeners.find(component);
      it != _impl->componentListeners.end()) {
    component->removeChangeListener(it->second);
    _impl->componentListeners.erase(it);
  }

  // Stop component if started
  if (_impl->started) {
    component->stop();
  }

  // Remove from components list
  _impl->components.erase(
      std::remove_if(_impl->components.begin(), _impl->components.end(),
                     [component](const std::shared_ptr<PhComponent3d> &c) {
                       return c.get() == component;
                     }),
      _impl->components.end());

  // Remove from type index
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
  notifyChanged("components");
}

std::vector<PhComponent3d *> PhNode3d::getAllComponents() const {
  std::vector<PhComponent3d *> result;
  result.reserve(_impl->components.size());

  for (auto &component : _impl->components) {
    result.push_back(component.get());
  }

  return result;
}

void PhNode3d::start() {
  if (_impl->started) {
    return;
  }

  _impl->started = true;

  // Start all components
  if (isActiveInHierarchy()) {
    for (auto &component : _impl->components) {
      component->start();
    }
  }

  // Start all children
  for (auto *child : _impl->children) {
    child->start();
  }
}

void PhNode3d::stop() {
  if (!_impl->started) {
    return;
  }

  // Stop all children
  for (auto *child : _impl->children) {
    child->stop();
  }

  // Stop all components
  for (auto &component : _impl->components) {
    component->stop();
  }

  _impl->started = false;
}

void PhNode3d::update(double deltaTime) {
  if (!isActiveInHierarchy()) {
    return;
  }

  // Update all components (onUpdate)
  for (auto &component : _impl->components) {
    if (component->isEnabled()) {
      component->update(deltaTime);
    }
  }

  // Update all children recursively
  for (auto *child : _impl->children) {
    child->update(deltaTime);
  }

  // Late update all components (after hierarchy update)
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
  notifyChanged("active");

  // Propagate enable/disable to components
  if (_impl->started) {
    for (auto &component : _impl->components) {
      if (active && isActiveInHierarchy()) {
        // Only enable if active in hierarchy
        if (component->isEnabled()) {
          // Component is already enabled, trigger onEnable
          // (This happens when node is re-activated)
        }
      } else {
        // Disable component
        if (component->isEnabled()) {
          // Component is enabled, trigger onDisable
        }
      }
    }
  }
}

bool PhNode3d::isActive() const { return _impl->active; }

bool PhNode3d::isActiveInHierarchy() const {
  if (!_impl->active) {
    return false;
  }

  // Check parent chain
  PhNode3d *current = _impl->parent;
  while (current) {
    if (!current->isActive()) {
      return false;
    }
    current = current->getParent();
  }

  return true;
}

void PhNode3d::setTag(const std::string &tag) {
  if (_impl->tag == tag) {
    return;
  }
  _impl->tag = tag;
  notifyChanged("tag");
}

const std::string &PhNode3d::getTag() const { return _impl->tag; }

void PhNode3d::setLayer(uint32_t layer) {
  if (_impl->layer == layer) {
    return;
  }
  _impl->layer = layer;
  notifyChanged("layer");
}

uint32_t PhNode3d::getLayer() const { return _impl->layer; }

void PhNode3d::setFlags(uint32_t flags) {
  if (_impl->flags == flags) {
    return;
  }
  _impl->flags = flags;
  notifyChanged("flags");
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
  _impl->scene = scene;

  // Propagate to children
  for (auto *child : _impl->children) {
    child->setScene(scene);
  }
}

PhNode3d *PhNode3d::findChild(const std::string &name, bool recursive) const {
  // Search direct children
  for (auto *child : _impl->children) {
    if (child && child->getName() == name) {
      return child;
    }
  }

  // Search recursively if requested
  if (recursive) {
    for (auto *child : _impl->children) {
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

void PhNode3d::destroyLater() {
  if (_impl->destroyPending) {
    return;
  }
  _impl->destroyPending = true;
  notifyChanged("destroyPending");
}

bool PhNode3d::isDestroyPending() const { return _impl->destroyPending; }

PH_REGISTRATION {
  PhType<PhNode3d>("PhNode3d")
      .constructor<>()
      .constructor<const std::string &>()
      .base_class<PhObject>()
      .property(
          "active", [](const PhNode3d &n) { return n.isActive(); },
          [](PhNode3d &n, bool v) { n.setActive(v); })
      .readonly_property(
          "activeInHierarchy",
          [](const PhNode3d &n) { return n.isActiveInHierarchy(); })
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
      .readonly_property("childCount", [](const PhNode3d &n) {
        return static_cast<int32_t>(n.getChildCount());
      });
}
