#include "PhRemoveGraphNodeCommand.hpp"

#include "PhGraphNode.hpp"
#include "PhGraphScene.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhRemoveGraphNodeCommand>("RemoveGraphNodeCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, PhGraphNode *, std::string>()
      .params({"graph", "node", "groupId"})
      .defaults({std::string()});
}
