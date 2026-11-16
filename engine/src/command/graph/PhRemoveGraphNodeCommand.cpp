#include "command/graph/PhRemoveGraphNodeCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphScene.hpp"

PH_REGISTRATION {
  PhType<PhRemoveGraphNodeCommand>("RemoveGraphNodeCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, PhGraphNode *, std::string>()
      .params({"graph", "node", "groupId"})
      .defaults({std::string()});
}
