#include "PhRfidChipPlugin.hpp"
#include "PhRfidChipProvider.hpp"
#include <PhEngine.hpp>
#include <PhReflection.hpp>
#include <PhRfidServer.hpp>

bool PhRfidChipPlugin::initialize() {
  if (_initialized)
    return false;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhRfidServer>()) {
    server->registerProvider(std::make_shared<PhPort100Provider>());
    server->registerProvider(std::make_shared<PhMfrc522Provider>());
    server->registerProvider(std::make_shared<PhRdm6300Provider>());
    server->registerProvider(std::make_shared<PhPn532Provider>());
    server->registerProvider(std::make_shared<PhWedgeProvider>());
  }
  _initialized = true;
  return true;
}

void PhRfidChipPlugin::finalize() {
  if (!_initialized)
    return;
  // Closes every reader this backend opened and joins their threads before the
  // module is unmapped.
  if (auto *server = PhEngine::getInstance().getSubsystem<PhRfidServer>()) {
    server->unregisterProvider(PhPort100Provider::kName);
    server->unregisterProvider(PhMfrc522Provider::kName);
    server->unregisterProvider(PhRdm6300Provider::kName);
    server->unregisterProvider(PhPn532Provider::kName);
    server->unregisterProvider(PhWedgeProvider::kName);
  }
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
