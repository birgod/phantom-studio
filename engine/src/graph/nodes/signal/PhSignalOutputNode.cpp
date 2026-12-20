#include "graph/nodes/signal/PhSignalOutputNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

PhSignalOutputNode::PhSignalOutputNode() {
  setName("Audio Output");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
}

PH_REGISTRATION {
  PhType<PhSignalOutputNode>("SignalOutputNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly);
}
