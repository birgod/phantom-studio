#include "PhDeckLinkPlugin.hpp"
#include "PhDeckLinkApi.hpp"
#include "PhDeckLinkOutputTarget.hpp"
#include <PhEngine.hpp>
#include <PhLog.hpp>
#include <PhOutputServer.hpp>
#include <PhReflection.hpp>

bool PhDeckLinkPlugin::initialize() {
  auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>();
  if (!outputs)
    return false;

  // No driver or no card means no target to offer. Both are ordinary states of
  // a machine, so this is a log line and not a failure.
  const auto devices = phDeckLinkDevices();
  if (devices.empty()) {
    PH_LOG_WARN("PhantomDeckLink: no output device found (is the Desktop Video "
                "driver installed?)");
    return true;
  }
  for (const auto &device : devices)
    PH_LOG_INFO("PhantomDeckLink: found '{}'", device.name);

  // usesDisplay is false: a card is chosen by name in the machine-local
  // binding, not by screen. Outputs sharing one target name share the card.
  outputs->registerTargetType(
      // 1080p: the mode the card is actually opened in is chosen from what
      // it offers, but a surface has to start somewhere and this is the one
      // that needs no changing on most cards.
      {"decklink", "DeckLink Output", false, 1920, 1080},
      [](const PhOutputTargetParams &params) {
        return std::make_unique<PhDeckLinkOutputTarget>(params);
      });
  return true;
}

void PhDeckLinkPlugin::finalize() {
  // The factory and any live target are this module's code, so they go before
  // it is unmapped.
  if (auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    outputs->unregisterTargetType("decklink");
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
