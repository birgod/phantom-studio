#include "scene/graph/nodes/ai/PhTranscriberNode.hpp"

#include "reflection/PhReflection.hpp"

PhTranscriberNode::PhTranscriberNode() {
  setName("Transcriber");
  // Nothing to run: it is read when a recording arrives.
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addOutput("transcriber", "transcriber");
}

PhTranscriberNode *phWiredTranscriber(const PhGraphNode &node,
                                      const std::string &input) {
  return dynamic_cast<PhTranscriberNode *>(node.wiredInto(input));
}

PH_REGISTRATION {
  PhType<PhTranscriberNode>("TranscriberNode")
      .module("SceneGraph")
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "What writes out speech, for a Speech to Text node's "
                 "`transcriber`.");
}
