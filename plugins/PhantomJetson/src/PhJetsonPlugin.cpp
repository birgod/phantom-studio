#include "PhJetsonPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhJetsonHeaderResource.hpp"

struct PhJetsonPlugin::Impl {
  bool initialized = false;
};

PhJetsonPlugin::PhJetsonPlugin() : _impl(std::make_unique<Impl>()) {}

PhJetsonPlugin::~PhJetsonPlugin() = default;

bool PhJetsonPlugin::initialize() {
  if (_impl->initialized)
    return false;
  // Nothing to register: the header is a device asset (JetsonHeaderResource),
  // which reflection already offers.
  _impl->initialized = true;
  return true;
}

void PhJetsonPlugin::finalize() {
  if (!_impl->initialized)
    return;
  // The open lines are this module's objects, and it is unmapped right after.
  PhPinHeaderResource::closeAll([](PhPinHeaderResource &header) {
    return dynamic_cast<PhJetsonHeaderResource *>(&header) != nullptr;
  });
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhJetsonPlugin>("JetsonPlugin")
      .module("Jetson")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhJetsonPlugin::initialize)
      .method("finalize", &PhJetsonPlugin::finalize);
}
