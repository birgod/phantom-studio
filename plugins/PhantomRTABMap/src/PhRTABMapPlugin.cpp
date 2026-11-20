#include "PhRTABMapPlugin.hpp"

#include "PhRtabmapSlam.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include <reflection/PhReflection.hpp>

bool PhRTABMapPlugin::initialize() {
  // The provider server takes it out again with this plugin, and destroys
  // the sessions it handed out first.
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhRtabmapSlamProvider>());
  return true;
}

void PhRTABMapPlugin::finalize() {}

PH_REGISTRATION {
  PhType<PhRTABMapPlugin>("RTABMapPlugin")
      .module("RTABMap")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhRTABMapPlugin::initialize)
      .method("finalize", &PhRTABMapPlugin::finalize);
}
