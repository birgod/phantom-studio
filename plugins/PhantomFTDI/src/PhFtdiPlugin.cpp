#include "PhFtdiPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhFtdiHeaderResource.hpp"

struct PhFtdiPlugin::Impl {
  bool initialized = false;
};

PhFtdiPlugin::PhFtdiPlugin() : _impl(std::make_unique<Impl>()) {}

PhFtdiPlugin::~PhFtdiPlugin() { finalize(); }

bool PhFtdiPlugin::initialize() {
  if (_impl->initialized)
    return false;
  // Nothing to register: the cables are device assets (FtdiHeaderResource),
  // which reflection already offers under New Asset.
  _impl->initialized = true;
  return true;
}

void PhFtdiPlugin::finalize() {
  if (!_impl->initialized)
    return;
  // ⚠️ Last chance to hand back what belongs to this module. Closing the
  // handles closes the channels, and closing the last ftdi context is what
  // joins libusb's udev hotplug thread -- it lives in a shared object loaded
  // on this plugin's behalf, and a thread left running here would be executing
  // unmapped code a few milliseconds later, with a stack no one can read.
  PhPinHeaderResource::closeAll([](PhPinHeaderResource &header) {
    return dynamic_cast<PhFtdiHeaderResource *>(&header) != nullptr;
  });
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhFtdiPlugin>("FtdiPlugin")
      .module("FTDI")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhFtdiPlugin::initialize)
      .method("finalize", &PhFtdiPlugin::finalize);
}
