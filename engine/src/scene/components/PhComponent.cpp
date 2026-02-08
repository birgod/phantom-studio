#include "PhComponent.hpp"
#include "PhNode.hpp"
#include <iostream>

struct PhComponent::Impl {
  PhNode *node = nullptr;
  bool started = false;
};

PhComponent::PhComponent() : _impl(std::make_unique<Impl>()) {}

PhComponent::~PhComponent() {
  if (_impl->node) {
    _impl->node->removeComponent(this);
  }
}

PhNode *PhComponent::getNode() const { return _impl->node; }

void PhComponent::setNode(PhNode *node) { _impl->node = node; }

PhTransformf &PhComponent::transform() {
  if (!_impl->node) {
    static PhTransformf dummy;
    std::cerr << "Component has no node, returning dummy transform."
              << std::endl;
    return dummy;
  }
  return _impl->node->transform();
}

const PhTransformf &PhComponent::transform() const {
  if (!_impl->node) {
    static PhTransformf dummy;
    std::cerr << "Component has no node, returning dummy transform."
              << std::endl;
    return dummy;
  }
  return _impl->node->transform();
}

void PhComponent::onStart() {
  // Default implementation (empty)
}

void PhComponent::onStop() {
  // Default implementation (empty)
}

void PhComponent::onEnable() {
  // Default implementation (empty)
}

void PhComponent::onDisable() {
  // Default implementation (empty)
}

void PhComponent::onUpdate(double deltaTime) {
  // Default implementation (empty)
}

void PhComponent::onLateUpdate(double deltaTime) {
  // Default implementation (empty)
}

void PhComponent::start() {
  if (_impl->started) {
    return;
  }

  _impl->started = true;

  onStart();

  if (isEnabled()) {
    onEnable();
  }
}

void PhComponent::stop() {
  if (!_impl->started) {
    return;
  }

  if (isEnabled()) {
    onDisable();
  }

  onStop();

  _impl->started = false;
}

void PhComponent::update(double deltaTime) {
  if (!_impl->started || !isEnabled()) {
    return;
  }

  onUpdate(deltaTime);
}

void PhComponent::lateUpdate(double deltaTime) {
  if (!_impl->started || !isEnabled()) {
    return;
  }

  onLateUpdate(deltaTime);
}

bool PhComponent::isStarted() const { return _impl->started; }

void PhComponent::setStarted(bool started) { _impl->started = started; }
