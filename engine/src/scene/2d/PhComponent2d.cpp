#include "PhComponent2d.hpp"
#include "PhReflection.hpp"

struct PhComponent2d::Impl {
  PhNode2d *node = nullptr;
};

PhComponent2d::PhComponent2d() : _impl(std::make_unique<Impl>()) {}
PhComponent2d::~PhComponent2d() = default;

PhNode2d *PhComponent2d::getNode() const { return _impl->node; }
void PhComponent2d::setNode(PhNode2d *node) { _impl->node = node; }

PH_REGISTRATION {
  PhType<PhComponent2d>("PhComponent2d").base_class<PhSceneObject>();
}
