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
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Signal")
      .type_meta(PhMeta::LiveOnly);
}
