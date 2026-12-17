#include "command/graph/PhUngroupNodesCommand.hpp"

#include "graph/PhGraph.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhUngroupNodesCommand>("UngroupNodesCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraph *, std::string, std::string>()
      .params({"graph", "containerId", "targetId"});
}
