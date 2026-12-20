#include "graph/nodes/audio/PhVoiceDetectorNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

PhVoiceDetectorNode::PhVoiceDetectorNode() {
  setName("Voice Detector");
  // Nothing to run: a Voice Activity node asks it for a detector.
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addOutput("detector", "voiceDetector");
}

void PhVoiceDetectorNode::setThreshold(float threshold) {
  threshold = std::clamp(threshold, 0.0f, 1.0f);
  if (_threshold == threshold)
    return;
  _threshold = threshold;
  notifyPropertyChanged("threshold");
}

PhVoiceDetectorNode *phWiredVoiceDetector(const PhGraphNode &node,
                                          const std::string &input) {
  return dynamic_cast<PhVoiceDetectorNode *>(node.wiredInto(input));
}

PH_REGISTRATION {
  PhType<PhVoiceDetectorNode>("VoiceDetectorNode")
      .module("Graph")
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Audio")
      .type_meta(PhMeta::LiveOnly)
      .type_meta(PhMeta::Description,
                 "What tells speech from the rest, for a Voice Activity "
                 "node's `detector`.")
      .property("threshold", &PhVoiceDetectorNode::threshold,
                &PhVoiceDetectorNode::setThreshold)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How sure the detector must be that it is speech (0..1).");
}
