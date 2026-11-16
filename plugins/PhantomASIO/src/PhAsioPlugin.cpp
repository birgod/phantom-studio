#include "PhAsioPlugin.hpp"

#include <PhEngine.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <core/PhLog.hpp>
#include <reflection/PhReflection.hpp>
#include "PhAsioBackend.hpp"
#include "PhAsioHost.hpp"

#include <chrono>
#include <thread>

bool PhAsioPlugin::initialize() {
  _backend = std::make_shared<PhAsioBackend>();
  // No driver installed is not a problem to report: the backend then lists no
  // device, and that is the answer.
  for (const std::string &driver : PhAsioHost::drivers())
    PH_LOG_INFO("PhantomASIO: found \"{}\"", driver);
  // If the settings already name one of this backend's devices, registering
  // is what moves the output onto it.
  if (auto *audio = PhEngine::getInstance().findSubsystem<PhAudioServer>())
    audio->registerBackend(_backend);
  return true;
}

void PhAsioPlugin::finalize() {
  // The server closes what it has open on this backend -- those devices are
  // this module's objects -- and falls back to the default device.
  if (auto *audio = PhEngine::getInstance().findSubsystem<PhAudioServer>())
    audio->unregisterBackend(PhAsioBackend::kName);
}

// The driver's thread is this module's code, so it has to be gone before the
// module is. It goes with the backend, and the backend goes here -- once
// nobody else is holding it: a panel that was listing devices a moment ago
// may still be inside it.
PhAsioPlugin::~PhAsioPlugin() {
  const auto patience =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (_backend && _backend.use_count() > 1 &&
         std::chrono::steady_clock::now() < patience)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  _backend.reset();
}

PH_REGISTRATION {
  PhType<PhAsioPlugin>("AsioPlugin")
      .module("ASIO")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhAsioPlugin::initialize)
      .method("finalize", &PhAsioPlugin::finalize);
}

PH_REGISTER_PLUGIN(PhAsioPlugin)
