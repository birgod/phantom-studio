#include "PhComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

struct PhComponent3d::Impl {
  PhNode3d *node = nullptr;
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
  notifyPropertyChanged("node");
}

PhTransformf &PhComponent3d::transform() {
  static thread_local PhTransformf dummy;
  if (!_impl->node) {
    return dummy;
  }
  return _impl->node->transform();
}

const PhTransformf &PhComponent3d::transform() const {
  static thread_local PhTransformf dummy;
  if (!_impl->node) {
    return dummy;
  }
  return _impl->node->transform();
}

PH_REGISTRATION {
  PhType<PhComponent3d>("PhComponent3d").base_class<PhSceneObject>();
}
