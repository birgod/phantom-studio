#include "PhAjaPlugin.hpp"
#include "PhAjaApi.hpp"

#include <PhEngine.hpp>
#include <PhLog.hpp>
#include <PhOutputServer.hpp>
#include <PhReflection.hpp>

bool PhAjaPlugin::initialize() {
  const auto devices = phAjaDevices();
  if (devices.empty()) {
    PH_LOG_WARN("PhantomAJANTV2: no AJA device found (is the AJA retail driver "
                "installed?)");
    return true;
  }
  for (const auto &device : devices)
    PH_LOG_INFO("PhantomAJANTV2: found '{}' ({}, {} input(s), {} output(s))",
                device.reference,
                device.displayName.empty() ? device.modelName
                                           : device.displayName,
                device.inputCount, device.outputCount);
  return true;
}

void PhAjaPlugin::finalize() {
  if (auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    outputs->removeOutputsOfTargetType("AjaOutputResource");
}

PH_REGISTRATION {
  PhType<PhAjaPlugin>("AjaPlugin")
      .module("AJANTV2")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhAjaPlugin::initialize)
      .method("finalize", &PhAjaPlugin::finalize);
}

PH_REGISTER_PLUGIN(PhAjaPlugin)
