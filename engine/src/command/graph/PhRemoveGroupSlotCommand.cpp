#include "command/graph/PhRemoveGroupSlotCommand.hpp"

#include "graph/PhGraph.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhRemoveGroupSlotCommand>("RemoveGroupSlotCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Graph")
      .base<PhCommand>()
      .constructor<PhGraph *, std::string, std::string>()
      .params({"graph", "groupId", "slotId"});
}
