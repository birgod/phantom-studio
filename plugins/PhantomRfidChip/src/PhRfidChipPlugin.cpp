#include "PhRfidChipPlugin.hpp"
#include "PhRfidChipProvider.hpp"
#include <PhEngine.hpp>
#include <PhReflection.hpp>
#include <PhRfidServer.hpp>

bool PhRfidChipPlugin::initialize() {
  if (_initialized)
    return false;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhRfidServer>())
    server->registerProvider(std::make_shared<PhPort100Provider>());
  _initialized = true;
  return true;
}

void PhRfidChipPlugin::finalize() {
  if (!_initialized)
    return;
  // Closes every reader this backend opened and joins their threads before the
  // module is unmapped.
  if (auto *server = PhEngine::getInstance().getSubsystem<PhRfidServer>())
    server->unregisterProvider(PhPort100Provider::kName);
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhRfidChipPlugin>("RfidChipPlugin")
      .module("RfidChip")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhRfidChipPlugin::initialize)
      .method("finalize", &PhRfidChipPlugin::finalize);
}
