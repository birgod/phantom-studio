#include "graph/nodes/audio/PhEnergyDetectorNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

PhEnergyDetectorNode::PhEnergyDetectorNode() { setName("Energy Detector"); }

std::unique_ptr<PhVoiceDetector>
PhEnergyDetectorNode::createDetector(std::string &) const {
  return phCreateEnergyVoiceDetector();
}

PH_REGISTRATION {
  PhType<PhEnergyDetectorNode>("EnergyDetectorNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhVoiceDetectorNode>()
      .type_meta(PhMeta::Category, "Audio")
      .type_meta(PhMeta::LiveOnly)
      .type_meta(PhMeta::Description,
                 "Speech as loudness above the room, for a Voice Activity "
                 "node's `detector`. Needs no model; a door slam is speech to "
                 "it (Silero, in Whisper, is not fooled).");
}
