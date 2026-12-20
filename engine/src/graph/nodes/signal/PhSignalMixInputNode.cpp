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
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly);
}
