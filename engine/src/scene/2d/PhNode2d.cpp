#include "PhNode2d.hpp"
#include "PhComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhLog.hpp"
#include "PhMath.hpp"
#include "PhObject.hpp"
#include "PhObjectPreset.hpp"
#include "PhReflection.hpp"
#include "PhScene.hpp"
#include <Eigen/Geometry>
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace {
bool componentTypeMatches(const PhComponent2d &component,
                          const std::string &typeName) {
  PhTypeInfo *targetType = PhTypeRegistry::getTypeByName(typeName);
  if (!targetType)
    return false;
  PhTypeInfo *componentType = component.getTypeInfo();
  return componentType && componentType->isDerivedFrom(targetType);
}

void releaseChildLifecycleForParent(PhNode2d &child, const PhNode2d *parent) {
  const bool sceneChanges = parent && child.getScene() != parent->getScene();
  if (child.isStarted() && (sceneChanges || !parent || !parent->isStarted()))
    child.stop();
  if (child.isLoaded() && (sceneChanges || !parent || !parent->isLoaded()))
    child.unload();
}

void syncChildLifecycleToParent(PhNode2d &child, const PhNode2d *parent) {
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

struct PhNode2d::Impl {
  PhScene *scene = nullptr;
  PhNode2d *parent = nullptr;
  std::vector<std::unique_ptr<PhNode2d>> children;

  PhVector2f position{0.0f, 0.0f};
  float rotation = 0.0f; // degrees
  PhVector2f scale{1.0f, 1.0f};
  PhVector2f size{100.0f, 100.0f};
  bool sizeAuthored = false;
  PhVector2f pivot{0.5f, 0.5f};
  float opacity = 1.0f;

  std::vector<std::shared_ptr<PhComponent2d>> components;
  std::unordered_map<PhComponent2d *, PhObject::PropertyChangeConnectionId>
      componentPropertyChangeConnections;
  bool active = true;
  bool transformLocked = false;
  // What the components were last told (refreshActivity). They start out
  // assuming they are active.
  bool activeInHierarchy = true;
  std::string tag;
  uint32_t flags = 0;
};

PhNode2d::PhNode2d() : PhNode2d("Node2d") {}

PhNode2d::PhNode2d(const std::string &name) : _impl(std::make_unique<Impl>()) {
  setName(name);
}

PhNode2d::~PhNode2d() {
  // Destroyed while still a child, by something other than the parent that
  // owns it: let go of the ownership without destroying it again.
  if (auto *parent = _impl->parent) {
    auto &siblings = parent->_impl->children;
    if (auto it =
            std::ranges::find(siblings, this, &std::unique_ptr<PhNode2d>::get);
        it != siblings.end()) {
      (void)it->release();
      siblings.erase(it);
    }
    _impl->parent = nullptr;
    // The siblings moved up one: whichever of them a switcher shows by position
    // may have changed.
    parent->refreshActivity();
  }
  // The children go with this node. Cut each one's way back first, so none
  // looks for itself among siblings that are being destroyed.
  for (const auto &child : _impl->children)
    child->_impl->parent = nullptr;
  _impl->children.clear();
  for (auto &c : _impl->components) {
    if (c) {
      if (auto it = _impl->componentPropertyChangeConnections.find(c.get());
          it != _impl->componentPropertyChangeConnections.end())
        c->disconnectPropertyChanged(it->second);
      c->setNode(nullptr);
    }
  }
  _impl->components.clear();
  _impl->componentPropertyChangeConnections.clear();
}

const PhVector2f &PhNode2d::position() const { return _impl->position; }
void PhNode2d::setPosition(const PhVector2f &pos) {
  if (fuzzyEqual(_impl->position.x(), pos.x()) &&
      fuzzyEqual(_impl->position.y(), pos.y()))
    return;
  _impl->position = pos;
  notifyPropertyChanged("position");
}
float PhNode2d::rotation() const { return _impl->rotation; }
void PhNode2d::setRotation(float deg) {
  if (fuzzyEqual(_impl->rotation, deg))
    return;
  _impl->rotation = deg;
  notifyPropertyChanged("rotation");
}
const PhVector2f &PhNode2d::scale() const { return _impl->scale; }
void PhNode2d::setScale(const PhVector2f &s) {
  if (fuzzyEqual(_impl->scale.x(), s.x()) &&
      fuzzyEqual(_impl->scale.y(), s.y()))
    return;
  _impl->scale = s;
  notifyPropertyChanged("scale");
}
const PhVector2f &PhNode2d::size() const { return _impl->size; }
bool PhNode2d::hasAuthoredSize() const { return _impl->sizeAuthored; }

void PhNode2d::setSizeIfUnauthored(const PhVector2f &sz) {
  if (_impl->sizeAuthored || (fuzzyEqual(_impl->size.x(), sz.x()) &&
                              fuzzyEqual(_impl->size.y(), sz.y())))
    return;
  _impl->size = sz;
  notifyPropertyChanged("size");
}

void PhNode2d::applyPreferredSize() {
  // A component may know what its node should be: a canvas is 1920x1080, an
  // output is whatever its device runs at, a layer fits its parent. It only
  // ever fills in a size nobody has chosen, so restoring a scene -- which sets
  // the size either side of this -- is unaffected.
  //
  // Asked again when the node is parented, because that is when a preference
  // that depends on the parent can first be answered: the editor builds a node
  // and fills it before putting it anywhere, so a layer added that way would
  // otherwise never learn what it was joining.
  if (_impl->sizeAuthored)
    return;
  for (const auto &component : _impl->components) {
    if (!component)
      continue;
    const PhVector2f preferred = component->preferredNodeSize();
    if (preferred.x() > 0.0f && preferred.y() > 0.0f) {
      setSizeIfUnauthored(preferred);
      return;
    }
  }
}
void PhNode2d::setSize(const PhVector2f &sz) {
  // Marked before the early-out: asking for the size it already has is still
  // choosing it, and a node saved at exactly the default would otherwise look
  // unchosen when it came back.
  _impl->sizeAuthored = true;
  if (fuzzyEqual(_impl->size.x(), sz.x()) &&
      fuzzyEqual(_impl->size.y(), sz.y()))
    return;
  _impl->size = sz;
  notifyPropertyChanged("size");
}
const PhVector2f &PhNode2d::pivot() const { return _impl->pivot; }
void PhNode2d::setPivot(const PhVector2f &p) {
  if (fuzzyEqual(_impl->pivot.x(), p.x()) &&
      fuzzyEqual(_impl->pivot.y(), p.y()))
    return;
  _impl->pivot = p;
  notifyPropertyChanged("pivot");
}
float PhNode2d::opacity() const { return _impl->opacity; }
void PhNode2d::setOpacity(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (fuzzyEqual(_impl->opacity, v))
    return;
  _impl->opacity = v;
  notifyPropertyChanged("opacity");
}
PhMatrix4f PhNode2d::getWorldMatrix() const {
  float rad = deg2rad(_impl->rotation);
  Eigen::Affine3f local =
      Eigen::Translation3f(_impl->position.x(), _impl->position.y(), 0.0f) *
      Eigen::AngleAxisf(rad, Eigen::Vector3f::UnitZ()) *
      Eigen::Scaling(_impl->scale.x(), _impl->scale.y(), 1.0f);
  PhMatrix4f localMat(local.matrix());
  if (_impl->parent)
    return _impl->parent->getWorldMatrix() * localMat;
  return localMat;
}

PhMatrix4f PhNode2d::getRenderMatrix() const {
  Eigen::Affine3f geom =
      Eigen::Scaling(_impl->size.x(), _impl->size.y(), 1.0f) *
      Eigen::Translation3f(-_impl->pivot.x(), -_impl->pivot.y(), 0.0f);
  return getWorldMatrix() * PhMatrix4f(geom.matrix());
}

PhRectf PhNode2d::localBounds() const {
  const auto &sz = _impl->size;
  const auto &piv = _impl->pivot;
  return PhRectf(-piv.x() * sz.x(), -piv.y() * sz.y(), sz.x(), sz.y());
}

PhRectf PhNode2d::worldBounds() const {
  const PhRectf local = localBounds();
  const PhMatrix4f w = getWorldMatrix();
  auto xf = [&](float x, float y) -> PhVector2f {
    return {w(0, 0) * x + w(0, 1) * y + w(0, 3),
            w(1, 0) * x + w(1, 1) * y + w(1, 3)};
  };
  const PhVector2f tl = local.min(), br = local.max();
  PhRectf bounds(xf(tl.x(), tl.y()), PhVector2f(0.0f, 0.0f));
  bounds.expand(xf(br.x(), tl.y()));
  bounds.expand(xf(br.x(), br.y()));
  bounds.expand(xf(tl.x(), br.y()));
  return bounds;
}

bool PhNode2d::containsPoint(const PhVector2f &canvasPos) const {
  PhMatrix4f inv = getWorldMatrix().inverse();
  PhVector2f local(
      inv(0, 0) * canvasPos.x() + inv(0, 1) * canvasPos.y() + inv(0, 3),
      inv(1, 0) * canvasPos.x() + inv(1, 1) * canvasPos.y() + inv(1, 3));
  return localBounds().contains(local);
}

PhNode2d *PhNode2d::getParent() const { return _impl->parent; }

void PhNode2d::adoptChild(std::unique_ptr<PhNode2d> child, size_t index) {
  if (!child)
    return;
  PhNode2d *raw = child.get();
  for (const PhNode2d *above = this; above; above = above->_impl->parent)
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
  raw->setScene(getScene());
  syncChildLifecycleToParent(*raw, this);
  raw->applyPreferredSize();
  refreshActivity();
}

PhNode2d *PhNode2d::createChild(const std::string &name) {
  return addChild(std::make_unique<PhNode2d>(name));
}

void PhNode2d::moveTo(PhNode2d &parent, size_t index) {
  PhNode2d *oldParent = _impl->parent;
  if (!oldParent)
    return;
  for (const PhNode2d *above = &parent; above; above = above->_impl->parent)
    if (above == this)
      return;

  releaseChildLifecycleForParent(*this, &parent);
  auto &siblings = oldParent->_impl->children;
  auto it = std::ranges::find(siblings, this, &std::unique_ptr<PhNode2d>::get);
  if (oldParent == &parent &&
      static_cast<size_t>(it - siblings.begin()) < index)
    --index;
  std::unique_ptr<PhNode2d> self = std::move(*it);
  siblings.erase(it);

  auto &children = parent._impl->children;
  index = std::min(index, children.size());
  children.insert(children.begin() + static_cast<std::ptrdiff_t>(index),
                  std::move(self));
  _impl->parent = &parent;
  setScene(parent.getScene());
  syncChildLifecycleToParent(*this, &parent);
  applyPreferredSize();
  if (oldParent != &parent)
    oldParent->refreshActivity();
  parent.refreshActivity();
}

std::unique_ptr<PhNode2d> PhNode2d::takeChild(PhNode2d *child) {
  if (!child || child->_impl->parent != this)
    return nullptr;
  releaseChildLifecycleForParent(*child, nullptr);
  auto it = std::ranges::find(_impl->children, child,
                              &std::unique_ptr<PhNode2d>::get);
  std::unique_ptr<PhNode2d> taken = std::move(*it);
  _impl->children.erase(it);
  child->_impl->parent = nullptr;
  child->setScene(nullptr);
  refreshActivity();
  child->refreshActivity();
  return taken;
}

PhNode2d *PhNode2d::getChild(size_t index) const {
  if (index >= _impl->children.size())
    return nullptr;
  return _impl->children[index].get();
}

size_t PhNode2d::getChildCount() const { return _impl->children.size(); }

std::vector<PhNode2d *> PhNode2d::getChildren() const {
  std::vector<PhNode2d *> children;
  children.reserve(_impl->children.size());
  for (const auto &child : _impl->children)
    children.push_back(child.get());
  return children;
}

PhNode2d *PhNode2d::findChild(const std::string &name, bool recursive) const {
  for (const auto &child : _impl->children) {
    if (child && child->getName() == name)
      return child.get();
  }

  if (recursive) {
    for (const auto &child : _impl->children) {
      if (auto *found = child->findChild(name, true))
        return found;
    }
  }

  return nullptr;
}

std::string PhNode2d::componentConflict(const std::string &typeName) const {
  return phComponentConflictOn(*this, PhTypeRegistry::getTypeByName(typeName));
}

std::string PhNode2d::componentConflict(const PhComponent2d &component) const {
  return phComponentConflictOn(*this, component.getTypeInfo());
}

void PhNode2d::addComponent(std::shared_ptr<PhComponent2d> component) {
  insertComponent(std::move(component), SIZE_MAX);
}

void PhNode2d::insertComponent(std::shared_ptr<PhComponent2d> component,
                               size_t index) {
  if (!component)
    return;
  if (const std::string conflict = componentConflict(*component);
      !conflict.empty()) {
    PH_LOG_WARN("PhNode2d '{}' already has {}; not adding {}", getName(),
                conflict, component->getTypeName());
    return;
  }
  component->setNode(this);
  index = std::min(index, _impl->components.size());
  _impl->components.insert(_impl->components.begin() +
                               static_cast<std::ptrdiff_t>(index),
                           component);
  applyPreferredSize();
  _impl->componentPropertyChangeConnections[component.get()] =
      component->onPropertyChanged([this](const PhPropertyChangeEvent &event) {
        notifyPropertyChanged(std::string("component.") + event.propertyPath);
      });
  if (isLoaded())
    component->load();
  if (isStarted() && isEnabled() && isActiveInHierarchy())
    component->start();
  component->noteActivity(_impl->activeInHierarchy);
  // It may be one that decides which children are shown.
  for (const auto &child : _impl->children)
    child->refreshActivity();
  notifyPropertyChanged("components");
}

PhComponent2d *PhNode2d::createComponent(const std::string &typeName) {
  auto component = phCreateComponentInstance<PhComponent2d>(typeName);
  if (!component)
    return nullptr;
  auto *raw = component.get();
  addComponent(std::move(component));
  return raw;
}

PhComponent2d *PhNode2d::createComponentWithProperties(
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

void PhNode2d::removeComponent(PhComponent2d *component) {
  auto it =
      std::find_if(_impl->components.begin(), _impl->components.end(),
                   [component](const auto &c) { return c.get() == component; });
  if (it == _impl->components.end())
    return;

  if (auto connection =
          _impl->componentPropertyChangeConnections.find(component);
      connection != _impl->componentPropertyChangeConnections.end()) {
    component->disconnectPropertyChanged(connection->second);
    _impl->componentPropertyChangeConnections.erase(connection);
  }
  if (component->isStarted())
    component->stop();
  if (component->isLoaded())
    component->unload();
  (*it)->setNode(nullptr);
  _impl->components.erase(it);
  for (const auto &child : _impl->children)
    child->refreshActivity();
  notifyPropertyChanged("components");
}

bool phComponentEnabled(const PhComponent2d *component) {
  return component && component->isEnabled();
}

bool PhNode2d::moveComponent(PhComponent2d *component, size_t index) {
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
  notifyPropertyChanged("components");
  return true;
}

size_t PhNode2d::getComponentIndex(const PhComponent2d *component) const {
  const auto &components = _impl->components;
  for (size_t i = 0; i < components.size(); ++i)
    if (components[i].get() == component)
      return i;
  return SIZE_MAX;
}

std::shared_ptr<PhComponent2d>
PhNode2d::getComponentShared(size_t index) const {
  if (index >= _impl->components.size())
    return nullptr;
  return _impl->components[index];
}

size_t PhNode2d::getComponentCount() const { return _impl->components.size(); }

PhComponent2d *PhNode2d::findComponent(const std::string &typeName) const {
  for (const auto &component : _impl->components) {
    if (component && componentTypeMatches(*component, typeName))
      return component.get();
  }
  return nullptr;
}

std::vector<PhComponent2d *>
PhNode2d::findComponents(const std::string &typeName) const {
  std::vector<PhComponent2d *> result;
  for (const auto &component : _impl->components) {
    if (component && componentTypeMatches(*component, typeName))
      result.push_back(component.get());
  }
  return result;
}

PhComponent2d *
PhNode2d::findComponentInChildren(const std::string &typeName) const {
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

PhComponent2d *
PhNode2d::findComponentInParent(const std::string &typeName) const {
  PhNode2d *current = getParent();
  while (current) {
    if (auto *component = current->findComponent(typeName))
      return component;
    current = current->getParent();
  }
  return nullptr;
}

std::vector<PhComponent2d *> PhNode2d::getAllComponents() const {
  std::vector<PhComponent2d *> result;
  result.reserve(_impl->components.size());
  for (const auto &c : _impl->components)
    result.push_back(c.get());
  return result;
}

void PhNode2d::load() {
  if (isLoaded())
    return;
  PhSceneObject::load();
  for (auto &c : _impl->components)
    c->load();
  for (const auto &child : _impl->children)
    child->load();
}

void PhNode2d::unload() {
  if (!isLoaded())
    return;
  for (const auto &child : _impl->children)
    child->unload();
  for (auto &c : _impl->components)
    c->unload();
  PhSceneObject::unload();
}

void PhNode2d::start() {
  if (isStarted())
    return;
  PhSceneObject::start();
  if (isEnabled() && isActiveInHierarchy()) {
    for (auto &c : _impl->components)
      c->start();
  }
  for (const auto &child : _impl->children)
    child->start();
}

void PhNode2d::stop() {
  if (!isStarted())
    return;
  for (auto &c : _impl->components)
    c->stop();
  for (const auto &child : _impl->children)
    child->stop();
  PhSceneObject::stop();
}

void PhNode2d::update(double deltaTime) {
  if (!isStarted() || !isEnabled() || !isActiveInHierarchy())
    return;
  // The node's own turn, before the components it owns. This override does not
  // call the base, so without this line a script on the node never ticks.
  onUpdate(deltaTime);
  for (auto &c : _impl->components)
    if (c->isEnabled())
      c->update(deltaTime);
  for (const auto &child : _impl->children)
    child->update(deltaTime);
}

void PhNode2d::setActive(bool active) {
  if (_impl->active == active)
    return;
  _impl->active = active;
  refreshActivity();
  notifyPropertyChanged("active");
}
bool PhNode2d::isActive() const { return _impl->active; }

bool PhNode2d::isShown() const {
  if (!_impl->active)
    return false;
  if (auto *parent = _impl->parent)
    for (const auto &c : parent->_impl->components)
      if (c && c->isEnabled() && !c->showsChild(*this))
        return false;
  return true;
}

bool PhNode2d::isActiveInHierarchy() const {
  if (!isShown())
    return false;
  if (_impl->parent)
    return _impl->parent->isActiveInHierarchy();
  return true;
}

void PhNode2d::refreshActivity() {
  const bool active = isActiveInHierarchy();
  if (active != _impl->activeInHierarchy) {
    _impl->activeInHierarchy = active;
    for (auto &c : _impl->components)
      c->noteActivity(active);
  }
  for (const auto &child : _impl->children)
    child->refreshActivity();
}

void PhNode2d::rewind() {
  for (auto &c : _impl->components)
    c->onRewind();
  for (const auto &child : _impl->children)
    child->rewind();
}

bool PhNode2d::isTransformLocked() const { return _impl->transformLocked; }

void PhNode2d::setTransformLocked(bool locked) {
  if (_impl->transformLocked == locked)
    return;
  _impl->transformLocked = locked;
  notifyPropertyChanged("transformLocked");
}

bool PhNode2d::isTransformLockedInHierarchy() const {
  return isTransformLocked() || isLockedInHierarchy();
}

bool PhNode2d::isTransformProperty(std::string_view name) {
  // "position.x" is the position.
  name = name.substr(0, name.find('.'));
  for (std::string_view transform :
       {"position", "rotation", "scale", "size", "pivot", "opacity"})
    if (name == transform)
      return true;
  return false;
}

bool PhNode2d::isPropertyLocked(std::string_view name) const {
  return PhSceneObject::isPropertyLocked(name) ||
         (isTransformLocked() && isTransformProperty(name));
}

bool PhNode2d::isLockedInHierarchy() const {
  if (isLocked())
    return true;
  if (_impl->parent)
    return _impl->parent->isLockedInHierarchy();
  return false;
}

void PhNode2d::setTag(const std::string &tag) { _impl->tag = tag; }
const std::string &PhNode2d::getTag() const { return _impl->tag; }
void PhNode2d::setFlags(uint32_t flags) { _impl->flags = flags; }
uint32_t PhNode2d::getFlags() const { return _impl->flags; }

void PhNode2d::setFlag(PhNode2dFlag flag, bool enabled) {
  if (enabled)
    _impl->flags |= static_cast<uint32_t>(flag);
  else
    _impl->flags &= ~static_cast<uint32_t>(flag);
}

bool PhNode2d::hasFlag(PhNode2dFlag flag) const {
  return (_impl->flags & static_cast<uint32_t>(flag)) != 0;
}

PhScene *PhNode2d::getScene() const { return _impl->scene; }

void PhNode2d::setScene(PhScene *scene) {
  _impl->scene = scene;
  // Kept when it leaves (see PhNode3d::setScene).
  if (scene) {
    setAffinity(scene);
    for (const auto &component : _impl->components)
      component->setAffinity(scene);
  }
  for (const auto &child : _impl->children)
    child->setScene(scene);
}

bool PhNode2d::onEvent(const PhEvent &event) {
  if (!isEnabled() || !isActiveInHierarchy())
    return false;

  for (auto &c : _impl->components) {
    if (c->isEnabled() && c->onEvent(event))
      return true;
  }

  for (const auto &child : _impl->children) {
    if (child->onEvent(event))
      return true;
  }

  return false;
}

PH_REGISTRATION {
  PhType<PhNode2d>("Node2d")
      .module("Scene2d")
      .constructor<>()
      .constructor<const std::string &>()
      .base_class<PhSceneObject>()
      .scriptable()
      .property(
          "active", [](const PhNode2d &n) { return n.isActive(); },
          [](PhNode2d &n, bool v) { n.setActive(v); })
      .property(
          "transformLocked",
          [](const PhNode2d &n) { return n.isTransformLocked(); },
          [](PhNode2d &n, bool v) { n.setTransformLocked(v); })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The transform takes no edits from the editor; the components "
            "still do")
      .property(
          "tag", [](const PhNode2d &n) { return n.getTag(); },
          [](PhNode2d &n, const std::string &v) { n.setTag(v); })
      .property(
          "flags",
          [](const PhNode2d &n) { return static_cast<int32_t>(n.getFlags()); },
          [](PhNode2d &n, int32_t v) { n.setFlags(static_cast<uint32_t>(v)); })
      .property(
          "position", [](const PhNode2d &n) { return n.position(); },
          [](PhNode2d &n, const PhVector2f &v) { n.setPosition(v); })
      .property(
          "rotation", [](const PhNode2d &n) { return n.rotation(); },
          [](PhNode2d &n, float v) { n.setRotation(v); })
      .property(
          "scale", [](const PhNode2d &n) { return n.scale(); },
          [](PhNode2d &n, const PhVector2f &v) { n.setScale(v); })
      .property(
          "size", [](const PhNode2d &n) { return n.size(); },
          [](PhNode2d &n, const PhVector2f &v) { n.setSize(v); })
      .property(
          "pivot", [](const PhNode2d &n) { return n.pivot(); },
          [](PhNode2d &n, const PhVector2f &v) { n.setPivot(v); })
      .property(
          "opacity", [](const PhNode2d &n) { return n.opacity(); },
          [](PhNode2d &n, float v) { n.setOpacity(v); })
      .readonly_property("childCount",
                         [](const PhNode2d &n) {
                           return static_cast<int32_t>(n.getChildCount());
                         })
      .readonly_property("componentCount",
                         [](const PhNode2d &n) {
                           return static_cast<int32_t>(n.getComponentCount());
                         })
      .readonly_property("parent", &PhNode2d::getParent)
      .readonly_property("children", &PhNode2d::getChildren)
      .readonly_property("components", &PhNode2d::getAllComponents)
      .method("createChild", &PhNode2d::createChild)
      .params({"name"})
      .defaults({"Node2d"})
      .method("getParent", &PhNode2d::getParent)
      .method("getChildren", &PhNode2d::getChildren)
      .method("getChild", &PhNode2d::getChild)
      .params({"index"})
      .method("getChildCount", &PhNode2d::getChildCount)
      .method("findChild", &PhNode2d::findChild)
      .params({"name", "recursive"})
      .defaults({false})
      .method("getComponentShared", &PhNode2d::getComponentShared)
      .params({"index"})
      .method("createComponent", &PhNode2d::createComponent)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component2d")
      .method("createComponentWithProperties",
              &PhNode2d::createComponentWithProperties)
      .params({"typeName", "properties"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component2d")
      .method("getComponentCount", &PhNode2d::getComponentCount)
      .method("moveComponent", &PhNode2d::moveComponent)
      .params({"component", "index"})
      .method("getComponentIndex", &PhNode2d::getComponentIndex)
      .params({"component"})
      .method("findComponent", &PhNode2d::findComponent)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component2d")
      .method("findComponents", &PhNode2d::findComponents)
      .params({"typeName"})
      .method("findComponentInChildren", &PhNode2d::findComponentInChildren)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component2d")
      .method("findComponentInParent", &PhNode2d::findComponentInParent)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component2d")
      .method("getAllComponents", &PhNode2d::getAllComponents);
}
