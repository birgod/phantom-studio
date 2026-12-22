#include "graph/nodes/signal/PhSignalOutputNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <functional>

PhSignalOutputNode::PhSignalOutputNode() {
  setName("Audio Output");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
}

void PhSignalOutputNode::setBus(const std::string &bus) {
  if (_bus == bus)
    return;
  _bus = bus;
  notifyPropertyChanged("bus");
}

uint64_t PhSignalOutputNode::processorSignature() const {
  return std::hash<std::string>{}(_bus);
}

PH_REGISTRATION {
  PhType<PhSignalOutputNode>("SignalOutputNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Plays what reaches it. A patch that has an Audio Mix Input "
                "too is an effect on the bus instead: the bus gives way to "
                "what comes out here.")
      .property("bus", &PhSignalOutputNode::bus, &PhSignalOutputNode::setBus)
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix this is heard on. Empty is the master mix.");
}
