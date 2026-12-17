#include "command/graph/PhAddGroupSlotCommand.hpp"

#include "graph/PhGraph.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhAddGroupSlotCommand>("AddGroupSlotCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraph *, std::string, PhGraphPortDirection, std::string,
                   std::string, PhGraphPortKind>()
      .params({"graph", "groupId", "direction", "name", "dataType", "kind"})
      .defaults({std::string("any"), static_cast<int>(PhGraphPortKind::Data)});
}
