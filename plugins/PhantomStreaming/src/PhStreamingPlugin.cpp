#include "PhStreamingPlugin.hpp"

#include <PhEngine.hpp>
#include <output/PhOutputServer.hpp>
#include <reflection/PhReflection.hpp>

bool PhStreamingPlugin::initialize() { return true; }

void PhStreamingPlugin::finalize() {
  // Live targets are objects of this module's classes: they go before it does.
  if (auto *outputs = PhEngine::getInstance().findSubsystem<PhOutputServer>()) {
    outputs->removeOutputsOfTargetType("HlsOutputResource");
    outputs->removeOutputsOfTargetType("RtmpOutputResource");
    outputs->removeOutputsOfTargetType("RtspOutputResource");
  }
}

PH_REGISTRATION {
  PhType<PhStreamingPlugin>("StreamingPlugin")
      .module("Streaming")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhStreamingPlugin::initialize)
      .method("finalize", &PhStreamingPlugin::finalize);
}

PH_REGISTER_PLUGIN(PhStreamingPlugin)
