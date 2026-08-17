#include "PhNdiPlugin.hpp"
#include "PhNdiOutputTarget.hpp"
#include "PhNdiRuntime.hpp"
#include <PhEngine.hpp>
#include <PhLog.hpp>
#include <PhOutputServer.hpp>
#include <PhReflection.hpp>

bool PhNdiPlugin::initialize() {
  auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>();
  if (!outputs)
    return false;

  // Registering while the runtime cannot run would offer the user a target that
  // can never open. The plugin answers the environment question here, once,
  // rather than failing later.
  if (!PhNdiOutputTarget::available()) {
    PH_LOG_WARN("PhantomNDI: not offering NDI output -- {}",
                PhNdiRuntime::error());
    return true;
  }

  // usesDisplay is false: an NDI sender is named, not placed on a screen, so
  // outputs group by that name -- two of them naming one stream means one
  // stream with two layers in it.
  outputs->registerTargetType(
      // 1080p: what a stream is unless someone says otherwise.
      {"ndi", "NDI Sender", false, 1920, 1080},
      [](const PhOutputTargetParams &params) {
        return std::make_unique<PhNdiOutputTarget>(params);
      });
  return true;
}

void PhNdiPlugin::finalize() {
  // The factory and every live target are this module's code, so they must go
  // before it is unmapped -- the same reason codecs are refreshed on unload.
  if (auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    outputs->unregisterTargetType("ndi");
}

PH_REGISTRATION {
  PhType<PhNdiPlugin>("NdiPlugin")
      .module("NDI")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhNdiPlugin::initialize)
      .method("finalize", &PhNdiPlugin::finalize);
}

PH_REGISTER_PLUGIN(PhNdiPlugin)
