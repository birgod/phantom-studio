#include "PhPCLPlugin.hpp"


struct PhPCLPlugin::Impl {
  bool initialized = false;
};

PhPCLPlugin::PhPCLPlugin() : _impl(std::make_unique<Impl>()) {}

PhPCLPlugin::~PhPCLPlugin() = default;

bool PhPCLPlugin::initialize() {
  if (_impl->initialized) {
    return false;
  }
  _impl->initialized = true;
  return true;
}

void PhPCLPlugin::finalize() {
  if (!_impl->initialized) {
    return;
  }
  _impl->initialized = false;
}
