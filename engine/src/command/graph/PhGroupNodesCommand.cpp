#include "command/graph/PhGroupNodesCommand.hpp"

#include "graph/PhGraph.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhGroupNodesCommand>("GroupNodesCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Graph")
      .base<PhCommand>()
      .constructor<PhGraph *, std::string, std::vector<std::string>,
                   std::string>()
      .params({"graph", "groupId", "nodeIds", "groupName"})
      .defaults({std::string("Group")});
}
