#include "PhPCLPlugin.hpp"
#include "PhPclPointCloudCodec.hpp"
#include <PhPointCloudCodecRegistry.hpp>
#include <PhReflection.hpp>

struct PhPCLPlugin::Impl {
  bool initialized = false;
};

PhPCLPlugin::PhPCLPlugin() : _impl(std::make_unique<Impl>()) {}

PhPCLPlugin::~PhPCLPlugin() = default;

bool PhPCLPlugin::initialize() {
  if (_impl->initialized) {
    return false;
  }
  PhPointCloudCodecRegistry::getInstance().registerCodec(
      std::make_shared<PhPclPointCloudCodec>());
  _impl->initialized = true;
  return true;
}

void PhPCLPlugin::finalize() {
  if (!_impl->initialized) {
    return;
  }
  PhPointCloudCodecRegistry::getInstance().unregisterCodec(
      PhPclPointCloudCodec::CodecName);
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhPCLPlugin>("PhPCLPlugin")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhPCLPlugin::initialize)
      .method("finalize", &PhPCLPlugin::finalize);
}
