#include "command/graph/PhAddGroupSlotCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"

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
