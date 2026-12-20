#include "command/graph/PhRemoveGraphNodeCommand.hpp"

#include "graph/PhGraph.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhRemoveGraphNodeCommand>("RemoveGraphNodeCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Graph")
      .base<PhCommand>()
      .constructor<PhGraph *, PhGraphNode *, std::string>()
      .params({"graph", "node", "groupId"})
      .defaults({std::string()});
}
