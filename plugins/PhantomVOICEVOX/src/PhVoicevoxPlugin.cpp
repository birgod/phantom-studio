#include "PhVoicevoxPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhVoicevoxCore.hpp"
#include "PhVoicevoxCoreRuntime.hpp"
#include "PhVoicevoxSpeakers.hpp"

struct PhVoicevoxPlugin::Impl {
  bool initialized = false;
};

PhVoicevoxPlugin::PhVoicevoxPlugin() : _impl(std::make_unique<Impl>()) {}

PhVoicevoxPlugin::~PhVoicevoxPlugin() {
  // The last of this module's objects, before the unmap: the engines being
  // asked for their voices (threads), and the core's synthesizer.
  PhVoicevoxSpeakers::release();
  PhVoicevoxCoreRuntime::release();
}

bool PhVoicevoxPlugin::initialize() {
  if (_impl->initialized)
    return false;
  // The core is a Rust library: it must outlive this module (see the header).
  phVoicevoxPinLibrary();
  _impl->initialized = true;
  return true;
}

void PhVoicevoxPlugin::finalize() {
  if (!_impl->initialized)
    return;
  // The synthesizer and the models it loaded, before the unmap.
  PhVoicevoxSpeakers::release();
  PhVoicevoxCoreRuntime::release();
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhVoicevoxPlugin>("VoicevoxPlugin")
      .module("VOICEVOX")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhVoicevoxPlugin::initialize)
      .method("finalize", &PhVoicevoxPlugin::finalize);
}
