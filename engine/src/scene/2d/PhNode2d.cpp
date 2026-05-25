#include "PhNode2d.hpp"
#include "PhComponent2d.hpp"
#include "PhReflection.hpp"
#include "PhScene.hpp"
#include <Eigen/Geometry>
#include <algorithm>
#include <cmath>

struct PhNode2d::Impl {
  PhScene *scene = nullptr;
  PhNode2d *parent = nullptr;
  std::vector<PhNode2d *> children;

  PhVector2f position{0.0f, 0.0f};
  float rotation = 0.0f; // degrees
  PhVector2f scale{1.0f, 1.0f};
  PhVector2f size{100.0f, 100.0f};
  PhVector2f pivot{0.5f, 0.5f};
  float opacity = 1.0f;
  int zOrder = 0;

  std::vector<std::shared_ptr<PhComponent2d>> components;
  bool active = true;
  bool started = false;
  bool destroyPending = false;
  std::string tag;
  uint32_t flags = 0;
};

PhNode2d::PhNode2d() : PhNode2d("Node2d") {}

PhNode2d::PhNode2d(const std::string &name) : _impl(std::make_unique<Impl>()) {
  setName(name);
}

PhNode2d::~PhNode2d() {
  if (_impl->parent) {
    auto &siblings = _impl->parent->_impl->children;
    siblings.erase(std::remove(siblings.begin(), siblings.end(), this),
                   siblings.end());
    _impl->parent = nullptr;
  }
  for (auto *child : _impl->children) {
    child->_impl->parent = nullptr;
    delete child;
  }
  _impl->children.clear();
  for (auto &c : _impl->components)
    if (c)
      c->setNode(nullptr);
  _impl->components.clear();
}

const PhVector2f &PhNode2d::position() const { return _impl->position; }
void PhNode2d::setPosition(const PhVector2f &pos) { _impl->position = pos; }
float PhNode2d::rotation() const { return _impl->rotation; }
void PhNode2d::setRotation(float deg) { _impl->rotation = deg; }
const PhVector2f &PhNode2d::scale() const { return _impl->scale; }
void PhNode2d::setScale(const PhVector2f &s) { _impl->scale = s; }
const PhVector2f &PhNode2d::size() const { return _impl->size; }
void PhNode2d::setSize(const PhVector2f &sz) { _impl->size = sz; }
const PhVector2f &PhNode2d::pivot() const { return _impl->pivot; }
void PhNode2d::setPivot(const PhVector2f &p) { _impl->pivot = p; }
float PhNode2d::opacity() const { return _impl->opacity; }
void PhNode2d::setOpacity(float v) {
  _impl->opacity = std::clamp(v, 0.0f, 1.0f);
}
int PhNode2d::zOrder() const { return _impl->zOrder; }
void PhNode2d::setZOrder(int z) { _impl->zOrder = z; }

PhMatrix4f PhNode2d::getWorldMatrix() const {
  float rad = _impl->rotation * static_cast<float>(M_PI) / 180.0f;
  Eigen::Affine3f t =
      Eigen::Translation3f(_impl->position.x(), _impl->position.y(), 0.0f) *
      Eigen::AngleAxisf(rad, Eigen::Vector3f::UnitZ()) *
      Eigen::Scaling(_impl->scale.x() * _impl->size.x(),
                     _impl->scale.y() * _impl->size.y(), 1.0f) *
      Eigen::Translation3f(-_impl->pivot.x(), -_impl->pivot.y(), 0.0f);
  return PhMatrix4f(t.matrix());
}

void PhNode2d::setParent(PhNode2d *parent) {
  if (_impl->parent == parent)
    return;
  if (_impl->parent) {
    auto &siblings = _impl->parent->_impl->children;
    siblings.erase(std::remove(siblings.begin(), siblings.end(), this),
                   siblings.end());
  }
  _impl->parent = parent;
  if (parent)
    parent->_impl->children.push_back(this);
}

PhNode2d *PhNode2d::getParent() const { return _impl->parent; }

void PhNode2d::addChild(PhNode2d *child) {
  if (child)
    child->setParent(this);
}

void PhNode2d::removeChild(PhNode2d *child) {
  if (child && child->_impl->parent == this)
    child->setParent(nullptr);
}

PhNode2d *PhNode2d::getChild(size_t index) const {
  if (index >= _impl->children.size())
    return nullptr;
  return _impl->children[index];
}

size_t PhNode2d::getChildCount() const { return _impl->children.size(); }

std::vector<PhNode2d *> PhNode2d::getChildren() const {
  return _impl->children;
}

void PhNode2d::addComponent(std::shared_ptr<PhComponent2d> component) {
  if (!component)
    return;
  component->setNode(this);
  if (_impl->started)
    component->start();
  _impl->components.push_back(std::move(component));
}

void PhNode2d::removeComponent(PhComponent2d *component) {
  _impl->components.erase(
      std::remove_if(_impl->components.begin(), _impl->components.end(),
                     [component](const auto &c) { return c.get() == component; }),
      _impl->components.end());
}

std::shared_ptr<PhComponent2d> PhNode2d::getComponentShared(size_t index) const {
  if (index >= _impl->components.size())
    return nullptr;
  return _impl->components[index];
}

std::vector<PhComponent2d *> PhNode2d::getAllComponents() const {
  std::vector<PhComponent2d *> result;
  result.reserve(_impl->components.size());
  for (const auto &c : _impl->components)
    result.push_back(c.get());
  return result;
}

void PhNode2d::start() {
  if (_impl->started)
    return;
  _impl->started = true;
  for (auto &c : _impl->components)
    c->start();
  for (auto *child : _impl->children)
    child->start();
}

void PhNode2d::stop() {
  if (!_impl->started)
    return;
  _impl->started = false;
  for (auto &c : _impl->components)
    c->stop();
  for (auto *child : _impl->children)
    child->stop();
}

void PhNode2d::update(double deltaTime) {
  if (!isActiveInHierarchy())
    return;
  for (auto &c : _impl->components)
    c->update(deltaTime);
  for (auto *child : _impl->children)
    child->update(deltaTime);
}

void PhNode2d::setActive(bool active) { _impl->active = active; }
bool PhNode2d::isActive() const { return _impl->active; }

bool PhNode2d::isActiveInHierarchy() const {
  if (!_impl->active)
    return false;
  if (_impl->parent)
    return _impl->parent->isActiveInHierarchy();
  return true;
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
  for (auto *child : _impl->children)
    child->setScene(scene);
}

void PhNode2d::destroyLater() { _impl->destroyPending = true; }
bool PhNode2d::isDestroyPending() const { return _impl->destroyPending; }

PH_REGISTRATION {
  PhType<PhNode2d>("PhNode2d").constructor<>().base_class<PhObject>();
}
