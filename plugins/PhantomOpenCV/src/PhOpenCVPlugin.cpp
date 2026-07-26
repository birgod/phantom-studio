#include "PhOpenCVPlugin.hpp"
#include "PhReflection.hpp"

struct PhOpenCVPlugin::Impl {
  bool initialized = false;
};

PhOpenCVPlugin::PhOpenCVPlugin() : _impl(std::make_unique<Impl>()) {}

PhOpenCVPlugin::~PhOpenCVPlugin() = default;

bool PhOpenCVPlugin::initialize() {
  if (_impl->initialized)
    return false;
  _impl->initialized = true;
  return true;
}

void PhOpenCVPlugin::finalize() {
  if (!_impl->initialized)
    return;
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhOpenCVPlugin>("PhOpenCVPlugin").module("OpenCV")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhOpenCVPlugin::initialize)
      .method("finalize", &PhOpenCVPlugin::finalize);
}
