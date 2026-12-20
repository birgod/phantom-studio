#include "command/graph/PhUngroupNodesCommand.hpp"

#include "graph/PhGraph.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhUngroupNodesCommand>("UngroupNodesCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Graph")
      .base<PhCommand>()
      .constructor<PhGraph *, std::string, std::string>()
      .params({"graph", "containerId", "targetId"});
}
