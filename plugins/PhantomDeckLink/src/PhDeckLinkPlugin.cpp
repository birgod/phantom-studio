#include "PhDeckLinkPlugin.hpp"
#include "PhDeckLinkApi.hpp"
#include "PhDeckLinkOutputResource.hpp"
#include "PhDeckLinkOutputTarget.hpp"
#include <PhEngine.hpp>
#include <PhLog.hpp>
#include <PhOutputServer.hpp>
#include <PhReflection.hpp>

bool PhDeckLinkPlugin::initialize() {
  // Nothing to register: PhDeckLinkOutputResource is a reflected type, so it is
  // an asset as soon as this module is loaded. Whether a card is present is a
  // fact about this machine and does not decide whether the project may hold a
  // DeckLink output -- which card fills the role is the binding's answer.
  const auto devices = phDeckLinkDevices();
  if (devices.empty()) {
    PH_LOG_WARN("PhantomDeckLink: no output device found (is the Desktop Video "
                "driver installed?)");
    return true;
  }
  for (const auto &device : devices)
    PH_LOG_INFO("PhantomDeckLink: found '{}'", device.name);
  return true;
}

void PhDeckLinkPlugin::finalize() {
  // Any live target is this module's code, so it goes before it is unmapped.
  if (auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    outputs->removeOutputsOfTargetType("DeckLinkOutputResource");
}

PH_REGISTRATION {
  PhType<PhDeckLinkPlugin>("DeckLinkPlugin")
      .module("DeckLink")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhDeckLinkPlugin::initialize)
      .method("finalize", &PhDeckLinkPlugin::finalize);
}

PH_REGISTER_PLUGIN(PhDeckLinkPlugin)
