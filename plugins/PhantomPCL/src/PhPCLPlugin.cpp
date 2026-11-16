#include "PhPCLPlugin.hpp"

#include <reflection/PhReflection.hpp>

struct PhPCLPlugin::Impl {
  bool initialized = false;
};

PhPCLPlugin::PhPCLPlugin() : _impl(std::make_unique<Impl>()) {}

PhPCLPlugin::~PhPCLPlugin() = default;

bool PhPCLPlugin::initialize() {
  if (_impl->initialized) {
    return false;
  }
  // The codec is a reflected type; PhCodecRegistry discovers it from this
  // shared library with no registration call.
  _impl->initialized = true;
  return true;
}

void PhPCLPlugin::finalize() {
  if (!_impl->initialized) {
    return;
  }
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhPCLPlugin>("PCLPlugin")
      .module("PCL")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhPCLPlugin::initialize)
      .method("finalize", &PhPCLPlugin::finalize);
}
