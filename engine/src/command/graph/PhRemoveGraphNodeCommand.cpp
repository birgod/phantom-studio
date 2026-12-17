#include "command/graph/PhRemoveGraphNodeCommand.hpp"

#include "graph/PhGraph.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhRemoveGraphNodeCommand>("RemoveGraphNodeCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraph *, PhGraphNode *, std::string>()
      .params({"graph", "node", "groupId"})
      .defaults({std::string()});
}
