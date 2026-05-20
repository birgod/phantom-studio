#include "PhComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include <iostream>

struct PhComponent3d::Impl {
  PhNode3d *node = nullptr;
  bool started = false;
};

PhComponent3d::PhComponent3d() : _impl(std::make_unique<Impl>()) {}

PhComponent3d::~PhComponent3d() {
  if (_impl->node) {
    _impl->node->removeComponent(this);
  }
}

PhNode3d *PhComponent3d::getNode() const { return _impl->node; }

void PhComponent3d::setNode(PhNode3d *node) {
  if (_impl->node == node) {
    return;
  }
  _impl->node = node;
  notifyChanged("node");
}

PhTransformf &PhComponent3d::transform() {
  if (!_impl->node) {
    static PhTransformf dummy;
    std::cerr << "Component has no node, returning dummy transform."
              << std::endl;
    return dummy;
  }
  return _impl->node->transform();
}

const PhTransformf &PhComponent3d::transform() const {
  if (!_impl->node) {
    static PhTransformf dummy;
    std::cerr << "Component has no node, returning dummy transform."
              << std::endl;
    return dummy;
  }
  return _impl->node->transform();
}

void PhComponent3d::onStart() {
  // Default implementation (empty)
}

void PhComponent3d::onStop() {
  // Default implementation (empty)
}

void PhComponent3d::onEnable() {
  // Default implementation (empty)
}

void PhComponent3d::onDisable() {
  // Default implementation (empty)
}

void PhComponent3d::onUpdate(double deltaTime) {
  // Default implementation (empty)
}

void PhComponent3d::onLateUpdate(double deltaTime) {
  // Default implementation (empty)
}

void PhComponent3d::start() {
  if (_impl->started) {
    return;
  }

  _impl->started = true;

  onStart();

  if (isEnabled()) {
    onEnable();
  }
}

void PhComponent3d::stop() {
  if (!_impl->started) {
    return;
  }

  if (isEnabled()) {
    onDisable();
  }

  onStop();

  _impl->started = false;
}

void PhComponent3d::update(double deltaTime) {
  if (!_impl->started || !isEnabled()) {
    return;
  }

  onUpdate(deltaTime);
}

void PhComponent3d::lateUpdate(double deltaTime) {
  if (!_impl->started || !isEnabled()) {
    return;
  }

  onLateUpdate(deltaTime);
}

bool PhComponent3d::isStarted() const { return _impl->started; }

void PhComponent3d::setStarted(bool started) { _impl->started = started; }

PH_REGISTRATION {
  PhType<PhComponent3d>("PhComponent3d")
      .property("enabled",
                [](const PhComponent3d &c) { return c.isEnabled(); },
                [](PhComponent3d &c, bool v) { c.setEnabled(v); });
}
