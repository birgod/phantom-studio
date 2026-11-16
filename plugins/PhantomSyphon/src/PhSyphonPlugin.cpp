#include "PhSyphonPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <output/PhOutputServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhSyphonSurface.hpp"

bool PhSyphonPlugin::initialize() {
  // Nothing to register: both asset types are reflected, so they exist the
  // moment this module is loaded. A project that uses them still opens where
  // Syphon cannot work -- they simply do not come up -- and that is said once
  // here rather than by every asset that tries.
  if (!PhSyphonSurface::available())
    PH_LOG_WARN("PhantomSyphon: Syphon will not work here -- {}",
                PhSyphonSurface::unavailableReason());
  return true;
}

void PhSyphonPlugin::finalize() {
  // Every live target is an object of this module's classes, so it must be
  // destroyed before the module is unmapped.
  if (auto *outputs = PhEngine::getInstance().findSubsystem<PhOutputServer>())
    outputs->removeOutputsOfTargetType("SyphonOutputResource");
}

PH_REGISTRATION {
  PhType<PhSyphonPlugin>("SyphonPlugin")
      .module("Syphon")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhSyphonPlugin::initialize)
      .method("finalize", &PhSyphonPlugin::finalize);
}

PH_REGISTER_PLUGIN(PhSyphonPlugin)
