#include "command/graph/PhEditGroupSlotCommand.hpp"

#include "graph/PhGraph.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhEditGroupSlotCommand>("EditGroupSlotCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraph *, std::string, std::string, std::string,
                   std::string, PhGraphPortKind>()
      .params({"graph", "groupId", "slotId", "name", "dataType", "kind"});
}
