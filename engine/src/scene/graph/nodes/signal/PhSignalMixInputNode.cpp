#include "PhSignalMixInputNode.hpp"
#include "PhReflection.hpp"

PhSignalMixInputNode::PhSignalMixInputNode() {
  setName("Audio Mix Input");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalOutput("out");
}

PH_REGISTRATION {
  PhType<PhSignalMixInputNode>("SignalMixInputNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Signal");
}
