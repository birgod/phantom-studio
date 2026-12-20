#include "command/graph/PhAddGroupSlotCommand.hpp"

#include "graph/PhGraph.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhAddGroupSlotCommand>("AddGroupSlotCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Graph")
      .base<PhCommand>()
      .constructor<PhGraph *, std::string, PhGraphPortDirection, std::string,
                   std::string, PhGraphPortKind>()
      .params({"graph", "groupId", "direction", "name", "dataType", "kind"})
      .defaults({std::string("any"), static_cast<int>(PhGraphPortKind::Data)});
}
