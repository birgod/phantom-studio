#include "command/graph/PhGroupNodesCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphScene.hpp"

PH_REGISTRATION {
  PhType<PhGroupNodesCommand>("GroupNodesCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, std::string, std::vector<std::string>,
                   std::string>()
      .params({"graph", "groupId", "nodeIds", "groupName"})
      .defaults({std::string("Group")});
}
