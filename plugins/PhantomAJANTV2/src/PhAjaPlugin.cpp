#include "PhAjaPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <output/PhOutputServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhAjaApi.hpp"

bool PhAjaPlugin::initialize() {
  // No card is not a problem to report: a machine without one simply offers no
  // device to bind to.
  for (const auto &device : phAjaDevices())
    PH_LOG_INFO("PhantomAJANTV2: found '{}' ({}, {} input(s), {} output(s))",
                device.reference,
                device.displayName.empty() ? device.modelName
                                           : device.displayName,
                device.inputCount, device.outputCount);
  return true;
}

void PhAjaPlugin::finalize() {
  if (auto *outputs = PhEngine::getInstance().findSubsystem<PhOutputServer>())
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
