#include "PhComponent2d.hpp"
#include "PhReflection.hpp"

struct PhComponent2d::Impl {
  PhNode2d *node = nullptr;
  bool started = false;
};

PhComponent2d::PhComponent2d() : _impl(std::make_unique<Impl>()) {}
PhComponent2d::~PhComponent2d() = default;

PhNode2d *PhComponent2d::getNode() const { return _impl->node; }
void PhComponent2d::setNode(PhNode2d *node) { _impl->node = node; }

void PhComponent2d::onStart() {}
void PhComponent2d::onStop() {}
void PhComponent2d::onEnable() {}
void PhComponent2d::onDisable() {}
void PhComponent2d::onUpdate(double) {}
void PhComponent2d::onLateUpdate(double) {}

void PhComponent2d::start() {
  if (_impl->started)
    return;
  _impl->started = true;
  onStart();
}

void PhComponent2d::stop() {
  if (!_impl->started)
    return;
  _impl->started = false;
  onStop();
}

void PhComponent2d::update(double dt) {
  if (!_impl->started)
    return;
  onUpdate(dt);
}

void PhComponent2d::lateUpdate(double dt) {
  if (!_impl->started)
    return;
  onLateUpdate(dt);
}

bool PhComponent2d::isStarted() const { return _impl->started; }
void PhComponent2d::setStarted(bool s) { _impl->started = s; }

PH_REGISTRATION {
  PhType<PhComponent2d>("PhComponent2d").base_class<PhObject>();
}
