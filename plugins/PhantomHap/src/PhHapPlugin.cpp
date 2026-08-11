#include "PhHapPlugin.hpp"
#include "PhHapDecoder.hpp"
#include <PhLog.hpp>
#include <PhMediaDecoder.hpp>
#include <PhReflection.hpp>

struct PhHapPlugin::Impl {
  bool registered = false;
};

PhHapPlugin::PhHapPlugin() : _impl(std::make_unique<Impl>()) {}

PhHapPlugin::~PhHapPlugin() = default;

bool PhHapPlugin::initialize() {
  if (_impl->registered)
    return false;
  if (!PhMediaDecoder::registerVideoDecoderCodec(phHapDecoderCodec())) {
    PH_LOG_ERROR("PhantomHap: failed to register the HAP video decoder");
    return false;
  }
  _impl->registered = true;
  return true;
}

void PhHapPlugin::finalize() {
  if (!_impl->registered)
    return;
  // Unregistering while a decoder is still open would pull the callbacks out
  // from under it, so this must run after scenes are torn down -- which is what
  // PhPluginServer guarantees by finalizing before subsystems go down.
  PhMediaDecoder::unregisterVideoDecoderCodec(phHapDecoderCodec());
  _impl->registered = false;
}

PH_REGISTRATION {
  PhType<PhHapPlugin>("HapPlugin")
      .module("Hap")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhHapPlugin::initialize)
      .method("finalize", &PhHapPlugin::finalize);
}

PH_REGISTER_PLUGIN(PhHapPlugin)
