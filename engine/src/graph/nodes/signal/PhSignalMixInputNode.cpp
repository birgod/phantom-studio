#include "graph/nodes/signal/PhSignalMixInputNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

PhSignalMixInputNode::PhSignalMixInputNode() {
  setName("Audio Mix Input");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalOutput("out");
}

PH_REGISTRATION {
  PhType<PhSignalMixInputNode>("SignalMixInputNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Signal")
      .type_meta(PhMeta::LiveOnly);
}
