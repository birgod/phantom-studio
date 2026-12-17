#include "command/graph/PhRemoveGroupSlotCommand.hpp"

#include "graph/PhGraph.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhRemoveGroupSlotCommand>("RemoveGroupSlotCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraph *, std::string, std::string>()
      .params({"graph", "groupId", "slotId"});
}
