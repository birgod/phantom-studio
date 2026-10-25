#include "PhVoicevoxPlugin.hpp"
#include "PhVoicevoxApiProvider.hpp"
#include "PhVoicevoxCore.hpp"
#include "PhVoicevoxCoreProvider.hpp"
#include <PhAiServer.hpp>
#include <PhEngine.hpp>
#include <PhReflection.hpp>

struct PhVoicevoxPlugin::Impl {
  bool initialized = false;
};

PhVoicevoxPlugin::PhVoicevoxPlugin() : _impl(std::make_unique<Impl>()) {}

PhVoicevoxPlugin::~PhVoicevoxPlugin() = default;

bool PhVoicevoxPlugin::initialize() {
  if (_impl->initialized)
    return false;
  // The core is a Rust library: it must outlive this module (see the header).
  phVoicevoxPinLibrary();
  if (auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>()) {
    server->registerProvider(std::make_shared<PhVoicevoxCoreProvider>());
    server->registerProvider(std::make_shared<PhVoicevoxApiProvider>());
  }
  _impl->initialized = true;
  return true;
}

void PhVoicevoxPlugin::finalize() {
  if (!_impl->initialized)
    return;
  // The synthesizer and its models go with the provider, before the unmap.
  if (auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>()) {
    server->unregisterProvider("voicevox-core");
    server->unregisterProvider("voicevox-api");
  }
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
