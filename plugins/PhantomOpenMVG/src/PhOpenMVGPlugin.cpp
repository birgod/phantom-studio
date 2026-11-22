#include "PhOpenMVGPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhOpenMvgSfm.hpp"

bool PhOpenMVGPlugin::initialize() {
  // The provider server takes it out again with this plugin, after the
  // reconstruction under way (told to stop) has returned.
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhOpenMvgSfmProvider>());
  return true;
}

void PhOpenMVGPlugin::finalize() {}

PH_REGISTRATION {
  PhType<PhOpenMVGPlugin>("OpenMVGPlugin")
      .module("OpenMVG")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhOpenMVGPlugin::initialize)
      .method("finalize", &PhOpenMVGPlugin::finalize);
}
