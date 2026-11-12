#include "PhAddGroupSlotCommand.hpp"

#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhAddGroupSlotCommand>("AddGroupSlotCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphScene *, std::string, PhGraphPortDirection,
                   std::string, std::string, PhGraphPortKind>()
      .params({"graph", "groupId", "direction", "name", "dataType", "kind"})
      .defaults({std::string("any"), static_cast<int>(PhGraphPortKind::Data)});
}
