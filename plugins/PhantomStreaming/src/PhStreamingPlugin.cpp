#include "PhStreamingPlugin.hpp"

#include <PhEngine.hpp>
#include <output/PhOutputServer.hpp>

bool PhStreamingPlugin::initialize() { return true; }

void PhStreamingPlugin::finalize() {
  // Live targets are objects of this module's classes: they go before it does.
  if (auto *outputs = PhEngine::instance().findSubsystem<PhOutputServer>()) {
    outputs->removeOutputsOfTargetType("HlsOutputResource");
    outputs->removeOutputsOfTargetType("MovieFileOutputResource");
    outputs->removeOutputsOfTargetType("RtmpOutputResource");
    outputs->removeOutputsOfTargetType("RtspOutputResource");
  }
}

PH_REGISTER_PLUGIN(PhStreamingPlugin)
