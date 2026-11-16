#include "PhSpoutPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <output/PhOutputServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhSpoutBridge.hpp"

bool PhSpoutPlugin::initialize() {
  // Nothing to register: both asset types are reflected, so they exist the
  // moment this module is loaded. A project that uses them still opens where
  // Spout cannot work -- they simply do not come up -- and that is said once
  // here rather than by every asset that tries.
  if (!PhSpoutD3D11::available())
    PH_LOG_WARN("PhantomSpout: Spout will not work here -- {}",
                PhSpoutD3D11::unavailableReason());
  return true;
}

void PhSpoutPlugin::finalize() {
  // Every live target is an object of this module's classes, so it must be
  // destroyed before the module is unmapped.
  if (auto *outputs = PhEngine::getInstance().findSubsystem<PhOutputServer>())
    outputs->removeOutputsOfTargetType("SpoutOutputResource");
}

PH_REGISTRATION {
  PhType<PhSpoutPlugin>("SpoutPlugin")
      .module("Spout")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhSpoutPlugin::initialize)
      .method("finalize", &PhSpoutPlugin::finalize);
}

PH_REGISTER_PLUGIN(PhSpoutPlugin)
