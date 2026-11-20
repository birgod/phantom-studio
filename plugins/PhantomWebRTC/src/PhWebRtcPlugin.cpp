#include "PhWebRtcPlugin.hpp"

#include "PhWebRtcPeer.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <output/PhOutputServer.hpp>
#include <reflection/PhReflection.hpp>

#include <chrono>

PhWebRtcPlugin::~PhWebRtcPlugin() {
  // Bounded: a connection somebody still holds would make this wait forever,
  // and a hang at exit is worse than the warning.
  auto done = rtc::Cleanup();
  if (done.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
    PH_LOG_WARN("PhantomWebRTC: libdatachannel did not shut down in time");
}

bool PhWebRtcPlugin::initialize() {
  phWebRtcInitLogging();
  return true;
}

void PhWebRtcPlugin::finalize() {
  // Live targets are objects of this module's classes: they go before it does.
  if (auto *outputs = PhEngine::getInstance().findSubsystem<PhOutputServer>())
    outputs->removeOutputsOfTargetType("WebRtcOutputResource");
}

PH_REGISTRATION {
  PhType<PhWebRtcPlugin>("WebRtcPlugin")
      .module("WebRTC")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhWebRtcPlugin::initialize)
      .method("finalize", &PhWebRtcPlugin::finalize);
}

PH_REGISTER_PLUGIN(PhWebRtcPlugin)
