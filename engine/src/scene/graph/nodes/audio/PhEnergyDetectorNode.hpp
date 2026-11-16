#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/audio/PhVoiceDetectorNode.hpp"

// Speech as loudness above the room (phCreateEnergyVoiceDetector): needs no
// model, but a door slam is speech to it.
class PH_API PhEnergyDetectorNode : public PhVoiceDetectorNode {
public:
  PhEnergyDetectorNode();

  std::unique_ptr<PhVoiceDetector>
  createDetector(std::string &error) const override;
};
