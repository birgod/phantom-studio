#include "scene/graph/nodes/ai/PhVoiceNode.hpp"

#include "reflection/PhReflection.hpp"

PhVoiceNode::PhVoiceNode() {
  setName("Voice");
  // Nothing to run: it is read when something is to be said.
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addOutput("voice", "voice");
}

PhVoiceNode *phWiredVoice(const PhGraphNode &node, const std::string &input) {
  return dynamic_cast<PhVoiceNode *>(node.wiredInto(input));
}

PH_REGISTRATION {
  PhType<PhVoiceNode>("VoiceNode")
      .module("SceneGraph")
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "A voice to speak in, for a Text to Speech node's `voice`.");
}
