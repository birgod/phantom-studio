#include "PhRemoveGraphNodeCommand.hpp"

#include "PhGraphNode.hpp"
#include "PhGraphScene.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhRemoveGraphNodeCommand>("RemoveGraphNodeCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, PhGraphNode *, std::string>()
      .params({"graph", "node", "groupId"})
      .defaults({std::string()});
}
